/* $OpenBSD$ */

/* Private option helpers for the restart decoder. */
#ifndef TMUX_RESTART_OPTIONS_H
#define TMUX_RESTART_OPTIONS_H

struct cmd_list;
struct options_array_item;
struct options_entry;

int	options_restart_array_key_valid(const char *);
int	options_restart_array_set_command(struct options_entry *,
	    const char *, struct cmd_list *, char **);

#endif
