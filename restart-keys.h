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

#ifndef TMUX_RESTART_KEYS_H
#define TMUX_RESTART_KEYS_H

#include <stdint.h>

struct args_entry;
struct cmd_list;
struct key_binding;
struct key_table;
struct key_tables;
struct restart_budget;
struct restart_record;
struct restart_write_scope;
struct restart_writer;

int args_restart_optional(const struct args_entry *);

int restart_commands_write(struct restart_writer *,
    struct restart_write_scope *, uint16_t, struct cmd_list *, char **);
int restart_commands_read(struct restart_record *, struct restart_budget *,
    struct cmd_list **, char **);

int restart_keys_write(struct restart_writer *, struct restart_write_scope *,
    uint16_t, char **);
int restart_keys_read(struct restart_record *, struct restart_budget *,
    struct key_tables **, char **);

struct key_binding *key_bindings_restart_first(struct key_table *, int);
struct key_binding *key_bindings_restart_next(struct key_binding *);
int key_bindings_restart_insert_table(struct key_tables *, struct key_table *);
int key_bindings_restart_insert(struct key_table *, struct key_binding *, int);
void key_bindings_restart_free(struct key_tables *);
void key_bindings_restart_publish(struct key_tables *);

#endif
