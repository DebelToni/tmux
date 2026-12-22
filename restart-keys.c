/* $OpenBSD$ */

/*
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING
 * OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include <sys/types.h>

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "tmux.h"
#include "restart-codec-private.h"
#include "restart-keys.h"

#define RESTART_COMMAND_MAX_DEPTH 64U
#define RESTART_COMMAND_MAX_ARGS 65536U
#define RESTART_COMMAND_PARSE_FLAGS (CMD_PARSE_QUIET|CMD_PARSE_PARSEONLY|\
    CMD_PARSE_NOALIAS|CMD_PARSE_VERBOSE|CMD_PARSE_ONEGROUP)

#define RESTART_COMMAND 1

enum restart_command_record {
	RESTART_COMMAND_NAME = 1,
	RESTART_COMMAND_NEW_GROUP,
	RESTART_COMMAND_LINE,
	RESTART_COMMAND_FLAGS,
	RESTART_COMMAND_ARGS,
	RESTART_COMMAND_FILE
};

enum restart_argument_record {
	RESTART_ARGUMENT_STRING = 1,
	RESTART_ARGUMENT_COMMANDS
};

#define RESTART_KEY_TABLE 1

enum restart_key_table_record {
	RESTART_KEY_TABLE_NAME = 1,
	RESTART_KEY_TABLE_BINDINGS,
	RESTART_KEY_TABLE_DEFAULTS
};

#define RESTART_KEY_BINDING 1

enum restart_key_binding_record {
	RESTART_KEY_CODE = 1,
	RESTART_KEY_REPEAT,
	RESTART_KEY_COMMANDS,
	RESTART_KEY_NOTE,
	RESTART_KEY_DEFAULT_COMMANDS
};

static int restart_commands_write_list(struct restart_writer *,
    struct restart_write_scope *, uint16_t, struct cmd_list *, u_int,
    char **);
static int restart_commands_read_list(struct restart_record *,
    struct restart_budget *, struct cmd_list **, u_int, char **);

static int
restart_keys_expect(struct restart_reader *rr, struct restart_record *record,
    uint16_t type, char **cause)
{
	if (restart_reader_next(rr, record, cause) != 1 ||
	    record->type != type || record->flags != RESTART_RECORD_REQUIRED) {
		restart_set_cause(cause, "invalid restart key or command record");
		return (-1);
	}
	return (0);
}

static int
restart_commands_write_string(struct restart_writer *rw,
    struct restart_write_scope *scope, const char *s, char **cause)
{
	if (scope->count >= RESTART_COMMAND_MAX_ARGS) {
		restart_set_cause(cause, "too many restart command arguments");
		return (-1);
	}
	return (restart_write_string(rw, scope, RESTART_ARGUMENT_STRING, s,
	    "command argument", cause));
}

/* Recreate a flag's parsed count, values and initial optional-value bit. */
static int
restart_commands_write_flag(struct restart_writer *rw,
    struct restart_write_scope *scope, struct args *args, u_char flag,
    int first_omitted, char **cause)
{
	struct args_value	*value;
	u_int			 i, omitted = args_has(args, flag);
	const char		*s;
	char			 option[3] = { '-', flag, '\0' }, *attached;
	int			 error;

	for (value = args_first_value(args, flag); value != NULL;
	    value = args_next_value(value))
		omitted--;
	if (first_omitted) {
		if (restart_commands_write_string(rw, scope, option, cause) != 0)
			return (-1);
		omitted--;
	}
	for (value = args_first_value(args, flag); value != NULL;
	    value = args_next_value(value)) {
		/* Flag arguments in args_parse are always strings. */
		s = value->string;
		if (s[0] == '-' && (s[1] == '-' || isalpha((u_char)s[1]))) {
			xasprintf(&attached, "%s%s", option, s);
			error = restart_commands_write_string(rw, scope, attached,
			    cause);
			free(attached);
			if (error != 0)
				return (-1);
		} else if (restart_commands_write_string(rw, scope, option,
		    cause) != 0 || restart_commands_write_string(rw, scope, s,
		    cause) != 0)
			return (-1);
	}
	for (i = 0; i < omitted; i++) {
		if (restart_commands_write_string(rw, scope, option, cause) != 0)
			return (-1);
	}
	return (0);
}

/* Store typed argument vectors rather than trying to reparse cmd_list_print. */
static int
restart_commands_write_args(struct restart_writer *rw,
    struct restart_write_scope *parent, struct args *args, u_int depth,
    char **cause)
{
	struct restart_write_scope	 scope;
	struct args_entry		*entry;
	struct args_value		*value;
	u_char				 flag;
	u_int				 i;

	if (restart_write_container_begin(rw, parent, RESTART_COMMAND_ARGS,
	    RESTART_RECORD_REQUIRED, &scope, cause) != 0)
		return (-1);
	for (flag = args_first(args, &entry); flag != 0; flag = args_next(&entry)) {
		if (restart_commands_write_flag(rw, &scope, args, flag,
		    args_restart_optional(entry), cause) != 0)
			return (-1);
	}
	/* An omitted option or a positional that starts with '-' needs this. */
	if (restart_commands_write_string(rw, &scope, "--", cause) != 0)
		return (-1);
	for (i = 0; i < args_count(args); i++) {
		value = args_value(args, i);
		switch (value->type) {
		case ARGS_STRING:
			if (restart_commands_write_string(rw, &scope, value->string,
			    cause) != 0)
				return (-1);
			break;
		case ARGS_COMMANDS:
			if (scope.count >= RESTART_COMMAND_MAX_ARGS) {
				restart_set_cause(cause,
				    "too many restart command arguments");
				return (-1);
			}
			if (restart_commands_write_list(rw, &scope,
			    RESTART_ARGUMENT_COMMANDS, value->cmdlist, depth + 1,
			    cause) != 0)
				return (-1);
			break;
		default:
			restart_set_cause(cause, "invalid restart command argument");
			return (-1);
		}
	}
	return (restart_write_container_end(rw, &scope, cause));
}

static int
restart_commands_write_list(struct restart_writer *rw,
    struct restart_write_scope *parent, uint16_t type,
    struct cmd_list *cmdlist, u_int depth, char **cause)
{
	struct restart_write_scope	 scope, command;
	struct cmd			*cmd;
	const char			*file;
	u_int				 line, group = 0;
	int				 first = 1, new_group;

	if (depth > RESTART_COMMAND_MAX_DEPTH) {
		restart_set_cause(cause, "restart commands nested too deeply");
		return (-1);
	}
	if (restart_write_container_begin(rw, parent, type,
	    RESTART_RECORD_REQUIRED, &scope, cause) != 0)
		return (-1);
	for (cmd = cmd_list_first(cmdlist); cmd != NULL; cmd = cmd_list_next(cmd)) {
		new_group = first || cmd_get_group(cmd) != group;
		first = 0;
		group = cmd_get_group(cmd);
		cmd_get_source(cmd, &file, &line);
		if (restart_write_container_begin(rw, &scope, RESTART_COMMAND,
		    RESTART_RECORD_REQUIRED, &command, cause) != 0 ||
		    restart_write_string(rw, &command, RESTART_COMMAND_NAME,
		    cmd_get_entry(cmd)->name, "command name", cause) != 0 ||
		    restart_write_u8(rw, &command, RESTART_COMMAND_NEW_GROUP,
		    new_group, cause) != 0 ||
		    restart_write_u32(rw, &command, RESTART_COMMAND_LINE, line,
		    cause) != 0 ||
		    restart_write_u32(rw, &command, RESTART_COMMAND_FLAGS,
		    cmd_get_parse_flags(cmd), cause) != 0 ||
		    restart_commands_write_args(rw, &command, cmd_get_args(cmd),
		    depth, cause) != 0)
			return (-1);
		if (file != NULL && restart_write_string(rw, &command,
		    RESTART_COMMAND_FILE, file, "command source", cause) != 0)
			return (-1);
		if (restart_write_container_end(rw, &command, cause) != 0)
			return (-1);
	}
	return (restart_write_container_end(rw, &scope, cause));
}

int
restart_commands_write(struct restart_writer *rw,
    struct restart_write_scope *scope, uint16_t type,
    struct cmd_list *cmdlist, char **cause)
{
	return (restart_commands_write_list(rw, scope, type, cmdlist, 0, cause));
}

static int
restart_commands_read_args(struct restart_record *record,
    struct restart_budget *budget, struct args_value **out, u_int *count,
    u_int depth, char *name, char **cause)
{
	struct restart_reader	 rr;
	struct restart_record	 value;
	struct args_value	*args;
	u_int			 n;
	int			 found;

	if (restart_reader_open_container(record, &rr, budget, cause) != 0)
		return (-1);
	if (rr.records_left > RESTART_COMMAND_MAX_ARGS) {
		restart_set_cause(cause, "too many restart command arguments");
		return (-1);
	}
	args = restart_calloc(budget, rr.records_left + 1, sizeof *args, cause);
	if (args == NULL)
		return (-1);
	*out = args;
	args[0].type = ARGS_STRING;
	args[0].string = name;
	*count = 1;
	while ((found = restart_reader_next(&rr, &value, cause)) == 1) {
		n = (*count)++;
		if (value.flags != RESTART_RECORD_REQUIRED)
			break;
		switch (value.type) {
		case RESTART_ARGUMENT_STRING:
			args[n].type = ARGS_STRING;
			if (restart_read_string(&value, &args[n].string, budget,
			    cause) != 0 || restart_budget_charge(budget,
			    strlen(args[n].string) + 1, cause) != 0)
				return (-1);
			break;
		case RESTART_ARGUMENT_COMMANDS:
			if (restart_commands_read_list(&value, budget,
			    &args[n].cmdlist, depth + 1, cause) != 0)
				return (-1);
			args[n].type = ARGS_COMMANDS;
			break;
		default:
			goto invalid;
		}
	}
	if (found == -1)
		return (-1);
	if (found == 0)
		return (restart_reader_finish_container(&rr, cause));
invalid:
	restart_set_cause(cause, "invalid restart command argument record");
	return (-1);
}

static struct cmd *
restart_commands_read_command(struct restart_record *record,
    struct restart_budget *budget, u_int depth, uint8_t *new_group,
    char **cause)
{
	struct restart_reader	 rr;
	struct restart_record	 child;
	struct args_value	*args = NULL;
	struct cmd		*cmd = NULL;
	char			*name = NULL, *file = NULL, *error = NULL;
	u_int			 count = 0;
	uint32_t		 line, flags;
	int			 found;

	if (restart_reader_open_container(record, &rr, budget, cause) != 0 ||
	    restart_keys_expect(&rr, &child, RESTART_COMMAND_NAME, cause) != 0 ||
	    restart_read_string(&child, &name, budget, cause) != 0 ||
	    restart_keys_expect(&rr, &child, RESTART_COMMAND_NEW_GROUP, cause) != 0 ||
	    restart_read_u8(&child, new_group, cause) != 0 ||
	    restart_keys_expect(&rr, &child, RESTART_COMMAND_LINE, cause) != 0 ||
	    restart_read_u32(&child, &line, cause) != 0 ||
	    restart_keys_expect(&rr, &child, RESTART_COMMAND_FLAGS, cause) != 0 ||
	    restart_read_u32(&child, &flags, cause) != 0 ||
	    restart_keys_expect(&rr, &child, RESTART_COMMAND_ARGS, cause) != 0 ||
	    restart_commands_read_args(&child, budget, &args, &count, depth,
	    name, cause) != 0)
		goto out;
	found = restart_reader_next(&rr, &child, cause);
	if (found == 1 && (child.type != RESTART_COMMAND_FILE ||
	    child.flags != RESTART_RECORD_REQUIRED ||
	    restart_read_string(&child, &file, budget, cause) != 0))
		goto invalid;
	if (found == -1 || restart_reader_finish_container(&rr, cause) != 0)
		goto out;
	if (*new_group > 1 || (flags & ~RESTART_COMMAND_PARSE_FLAGS) != 0 ||
	    *name == '\0')
		goto invalid;
	if (restart_budget_charge(budget, 128 + count *
	    (sizeof *args + 32) + (file == NULL ? 0 : strlen(file) + 1), cause) != 0)
		goto out;

	/* cmd_parse accepts typed arguments directly and never expands aliases. */
	cmd = cmd_parse(args, count, file, line, flags, &error);
	if (cmd == NULL) {
		restart_set_cause(cause, "invalid restart command: %s", error);
		free(error);
	} else if (strcmp(cmd_get_entry(cmd)->name, name) != 0) {
		cmd_free(cmd);
		cmd = NULL;
		goto invalid;
	}
	goto out;

invalid:
	restart_set_cause(cause, "invalid restart command record");
out:
	if (args != NULL) {
		args_free_values(args, count);
		free(args);
	} else
		free(name);
	free(file);
	return (cmd);
}

static int
restart_commands_read_list(struct restart_record *record,
    struct restart_budget *budget, struct cmd_list **out, u_int depth,
    char **cause)
{
	struct restart_reader	 rr;
	struct restart_record	 child;
	struct cmd_list		*list, *group = NULL;
	struct cmd		*cmd;
	uint8_t			 new_group;
	int			 found;

	*out = NULL;
	if (depth > RESTART_COMMAND_MAX_DEPTH) {
		restart_set_cause(cause, "restart commands nested too deeply");
		return (-1);
	}
	if (restart_reader_open_container(record, &rr, budget, cause) != 0 ||
	    restart_budget_charge(budget, sizeof *list + 2 * sizeof (void *),
	    cause) != 0)
		return (-1);
	list = cmd_list_new();
	while ((found = restart_reader_next(&rr, &child, cause)) == 1) {
		if (child.type != RESTART_COMMAND ||
		    child.flags != RESTART_RECORD_REQUIRED) {
			restart_set_cause(cause, "invalid restart command list");
			goto fail;
		}
		cmd = restart_commands_read_command(&child, budget, depth,
		    &new_group, cause);
		if (cmd == NULL)
			goto fail;
		if (new_group) {
			if (group != NULL) {
				cmd_list_move(list, group);
				cmd_list_free(group);
			}
			group = cmd_list_new();
		} else if (group == NULL) {
			cmd_free(cmd);
			restart_set_cause(cause, "missing initial restart command group");
			goto fail;
		}
		cmd_list_append(group, cmd);
	}
	if (found == -1 || restart_reader_finish_container(&rr, cause) != 0)
		goto fail;
	if (group != NULL) {
		cmd_list_move(list, group);
		cmd_list_free(group);
	}
	*out = list;
	return (0);

fail:
	if (group != NULL)
		cmd_list_free(group);
	cmd_list_free(list);
	return (-1);
}

int
restart_commands_read(struct restart_record *record,
    struct restart_budget *budget, struct cmd_list **out, char **cause)
{
	return (restart_commands_read_list(record, budget, out, 0, cause));
}

static int
restart_keys_write_bindings(struct restart_writer *rw,
    struct restart_write_scope *parent, uint16_t type, struct key_table *table,
    int defaults, char **cause)
{
	struct restart_write_scope	 scope, binding;
	struct key_binding		*bd, *dd;

	if (restart_write_container_begin(rw, parent, type,
	    RESTART_RECORD_REQUIRED, &scope, cause) != 0)
		return (-1);
	for (bd = key_bindings_restart_first(table, defaults); bd != NULL;
	    bd = key_bindings_restart_next(bd)) {
		if (restart_write_container_begin(rw, &scope, RESTART_KEY_BINDING,
		    RESTART_RECORD_REQUIRED, &binding, cause) != 0 ||
		    restart_write_u64(rw, &binding, RESTART_KEY_CODE, bd->key,
		    cause) != 0 ||
		    restart_write_u8(rw, &binding, RESTART_KEY_REPEAT,
		    (bd->flags & KEY_BINDING_REPEAT) != 0, cause) != 0)
			return (-1);
		/* Customization distinguishes shared default command lists. */
		dd = defaults ? NULL : key_bindings_get_default(table, bd->key);
		if (dd != NULL && dd->cmdlist == bd->cmdlist) {
			if (restart_write_record(rw, &binding,
			    RESTART_KEY_DEFAULT_COMMANDS, RESTART_RECORD_REQUIRED,
			    NULL, 0, cause) != 0)
				return (-1);
		} else if (restart_commands_write(rw, &binding, RESTART_KEY_COMMANDS,
		    bd->cmdlist, cause) != 0)
			return (-1);
		if (bd->note != NULL && restart_write_string(rw, &binding,
		    RESTART_KEY_NOTE, bd->note, "key binding note", cause) != 0)
			return (-1);
		if (restart_write_container_end(rw, &binding, cause) != 0)
			return (-1);
	}
	return (restart_write_container_end(rw, &scope, cause));
}

int
restart_keys_write(struct restart_writer *rw,
    struct restart_write_scope *parent, uint16_t type, char **cause)
{
	struct restart_write_scope	 scope, table_scope;
	struct key_table		*table;

	if (restart_write_container_begin(rw, parent, type,
	    RESTART_RECORD_REQUIRED, &scope, cause) != 0)
		return (-1);
	for (table = key_bindings_first_table(); table != NULL;
	    table = key_bindings_next_table(table)) {
		if (restart_write_container_begin(rw, &scope, RESTART_KEY_TABLE,
		    RESTART_RECORD_REQUIRED, &table_scope, cause) != 0 ||
		    restart_write_string(rw, &table_scope, RESTART_KEY_TABLE_NAME,
		    table->name, "key table name", cause) != 0 ||
		    restart_keys_write_bindings(rw, &table_scope,
		    RESTART_KEY_TABLE_DEFAULTS, table, 1, cause) != 0 ||
		    restart_keys_write_bindings(rw, &table_scope,
		    RESTART_KEY_TABLE_BINDINGS, table, 0, cause) != 0 ||
		    restart_write_container_end(rw, &table_scope, cause) != 0)
			return (-1);
	}
	return (restart_write_container_end(rw, &scope, cause));
}

static int
restart_keys_read_binding(struct restart_record *record,
    struct restart_budget *budget, struct key_table *table, int defaults,
    char **cause)
{
	struct restart_reader	 rr;
	struct restart_record	 child;
	struct key_binding	*bd, *dd;
	uint64_t		 key;
	uint8_t			 repeat;
	char			*note = NULL;
	int			 found;

	bd = restart_calloc(budget, 1, sizeof *bd, cause);
	if (bd == NULL)
		return (-1);
	if (restart_reader_open_container(record, &rr, budget, cause) != 0 ||
	    restart_keys_expect(&rr, &child, RESTART_KEY_CODE, cause) != 0 ||
	    restart_read_u64(&child, &key, cause) != 0 ||
	    restart_keys_expect(&rr, &child, RESTART_KEY_REPEAT, cause) != 0 ||
	    restart_read_u8(&child, &repeat, cause) != 0)
		goto fail;
	if (repeat > 1 || key == KEYC_NONE || key == KEYC_UNKNOWN ||
	    (key & ~(KEYC_MASK_KEY|KEYC_MASK_MODIFIERS)) != 0)
		goto invalid;
	if (restart_reader_next(&rr, &child, cause) != 1 ||
	    child.flags != RESTART_RECORD_REQUIRED)
		goto invalid;
	if (child.type == RESTART_KEY_DEFAULT_COMMANDS) {
		dd = key_bindings_get_default(table, key);
		if (defaults || dd == NULL || ibuf_size(&child.payload) != 0)
			goto invalid;
		bd->cmdlist = dd->cmdlist;
		bd->cmdlist->references++;
	} else if (child.type != RESTART_KEY_COMMANDS)
		goto invalid;
	else if (restart_commands_read(&child, budget, &bd->cmdlist, cause) != 0)
		goto fail;
	found = restart_reader_next(&rr, &child, cause);
	if (found == 1 && (child.type != RESTART_KEY_NOTE ||
	    child.flags != RESTART_RECORD_REQUIRED ||
	    restart_read_string(&child, &note, budget, cause) != 0))
		goto invalid;
	if (found == -1 || restart_reader_finish_container(&rr, cause) != 0)
		goto fail;
	bd->key = key;
	bd->note = note;
	if (repeat)
		bd->flags = KEY_BINDING_REPEAT;
	if (key_bindings_restart_insert(table, bd, defaults) != 0) {
		restart_set_cause(cause, "duplicate restart binding in table %s",
		    table->name);
		goto fail;
	}
	return (0);

invalid:
	restart_set_cause(cause, "invalid restart key binding record");
fail:
	if (bd->cmdlist != NULL)
		cmd_list_free(bd->cmdlist);
	free(note);
	free(bd);
	return (-1);
}

static int
restart_keys_read_bindings(struct restart_record *record,
    struct restart_budget *budget, struct key_table *table, int defaults,
    char **cause)
{
	struct restart_reader	 rr;
	struct restart_record	 child;
	int			 found;

	if (restart_reader_open_container(record, &rr, budget, cause) != 0)
		return (-1);
	while ((found = restart_reader_next(&rr, &child, cause)) == 1) {
		if (child.type != RESTART_KEY_BINDING ||
		    child.flags != RESTART_RECORD_REQUIRED) {
			restart_set_cause(cause, "invalid restart key binding list");
			return (-1);
		}
		if (restart_keys_read_binding(&child, budget, table, defaults,
		    cause) != 0)
			return (-1);
	}
	if (found == -1)
		return (-1);
	return (restart_reader_finish_container(&rr, cause));
}

static int
restart_keys_read_table(struct restart_record *record,
    struct restart_budget *budget, struct key_tables *tables, char **cause)
{
	struct restart_reader	 rr;
	struct restart_record	 child;
	struct key_table	*table;
	char			*name = NULL;

	if (restart_reader_open_container(record, &rr, budget, cause) != 0 ||
	    restart_keys_expect(&rr, &child, RESTART_KEY_TABLE_NAME, cause) != 0 ||
	    restart_read_string(&child, &name, budget, cause) != 0)
		return (-1);
	table = restart_calloc(budget, 1, sizeof *table, cause);
	if (table == NULL) {
		free(name);
		return (-1);
	}
	table->name = name;
	table->references = 1;
	RB_INIT(&table->key_bindings);
	RB_INIT(&table->default_key_bindings);
	if (key_bindings_restart_insert_table(tables, table) != 0) {
		restart_set_cause(cause, "duplicate restart key table %s", name);
		key_bindings_unref_table(table);
		return (-1);
	}
	if (restart_keys_expect(&rr, &child, RESTART_KEY_TABLE_DEFAULTS, cause) != 0 ||
	    restart_keys_read_bindings(&child, budget, table, 1, cause) != 0 ||
	    restart_keys_expect(&rr, &child, RESTART_KEY_TABLE_BINDINGS, cause) != 0 ||
	    restart_keys_read_bindings(&child, budget, table, 0, cause) != 0)
		return (-1);
	return (restart_reader_finish_container(&rr, cause));
}

int
restart_keys_read(struct restart_record *record, struct restart_budget *budget,
    struct key_tables **out, char **cause)
{
	struct restart_reader	 rr;
	struct restart_record	 child;
	struct key_tables	*tables;
	int			 found;

	*out = NULL;
	if (restart_reader_open_container(record, &rr, budget, cause) != 0)
		return (-1);
	tables = restart_calloc(budget, 1, sizeof *tables, cause);
	if (tables == NULL)
		return (-1);
	RB_INIT(tables);
	while ((found = restart_reader_next(&rr, &child, cause)) == 1) {
		if (child.type != RESTART_KEY_TABLE ||
		    child.flags != RESTART_RECORD_REQUIRED) {
			restart_set_cause(cause, "invalid restart key table record");
			goto fail;
		}
		if (restart_keys_read_table(&child, budget, tables, cause) != 0)
			goto fail;
	}
	if (found == -1 || restart_reader_finish_container(&rr, cause) != 0)
		goto fail;
	*out = tables;
	return (0);

fail:
	key_bindings_restart_free(tables);
	return (-1);
}
