/*
 * Copyright (c) 2026 DebelToni
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include <sys/types.h>

#include "tmux.h"

static enum cmd_retval cmd_swap_session_exec(struct cmd *, struct cmdq_item *);

const struct cmd_entry cmd_swap_session_entry = {
	.name = "swap-session",
	.alias = NULL,
	.args = { "Rs:t:", 0, 0, NULL },
	.usage = "-R | [-s src-session] -t dst-session",
	.source = { 's', CMD_FIND_SESSION, 0 },
	.target = { 't', CMD_FIND_SESSION, 0 },
	.exec = cmd_swap_session_exec
};

static enum cmd_retval
cmd_swap_session_exec(struct cmd *self, struct cmdq_item *item)
{
	struct args	*args = cmd_get_args(self);
	struct session	*s;

	if (args_has(args, 'R')) {
		if (args_has(args, 's') || args_has(args, 't')) {
			cmdq_error(item, "-R cannot be combined with -s or -t");
			return (CMD_RETURN_ERROR);
		}
		RB_FOREACH(s, sessions, &sessions)
			s->idx = s->id;
	} else {
		if (!args_has(args, 't')) {
			cmdq_error(item, "missing destination session");
			return (CMD_RETURN_ERROR);
		}
		session_swap_index(cmdq_get_source(item)->s, cmdq_get_target(item)->s);
	}
	return (CMD_RETURN_NORMAL);
}
