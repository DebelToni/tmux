#!/bin/sh

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
SHELL=/bin/sh
export PATH TERM LC_ALL SHELL

[ "$(uname -s)" = Linux ] || exit 0
[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
[ -x "$TEST_TMUX" ] || exit 1

ROOT=$(mktemp -d) || exit 1
HOME="$ROOT/home"
XDG_CONFIG_HOME="$HOME/.config"
mkdir -p "$XDG_CONFIG_HOME" || exit 1
export HOME XDG_CONFIG_HOME
unset TMUX TMUX_PANE TMUX_TMPDIR

inner()
{
	"$TEST_TMUX" -S "$ROOT/inner" -f /dev/null "$@"
}

outer()
{
	"$TEST_TMUX" -S "$ROOT/$phase" -f /dev/null "$@"
}

cleanup()
{
	inner kill-server >/dev/null 2>&1
	phase=before outer kill-server >/dev/null 2>&1
	phase=after outer kill-server >/dev/null 2>&1
	rm -rf "$ROOT"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail()
{
	echo "$*" >&2
	exit 1
}

wait_for()
{
	i=0
	while ! "$@"; do
		[ "$i" -lt 50 ] || fail "timed out: $*"
		i=$((i + 1))
		sleep 0.1
	done
}

attached()
{
	[ "$(inner list-clients -F '#{client_session}' 2>/dev/null)" = fixture ]
}

detached()
{
	clients=$(inner list-clients 2>/dev/null) && [ -z "$clients" ]
}

buffer_is()
{
	[ "$(inner show-buffer -b "$1" 2>/dev/null)" = "$2" ]
}

option_is()
{
	[ "$(inner show-options -gqv "$1" 2>/dev/null)" = "$2" ]
}

stock_binding_is_reset()
{
	[ "$(inner list-keys -T prefix -F '#{key_command}' c 2>/dev/null)" = \
	    "$stock_c" ]
}

attach()
{
	outer new-session -d -x 80 -y 24 "$TEST_TMUX" -S "$ROOT/inner" \
	    -f /dev/null attach-session -t fixture || fail "cannot start $phase client"
	wait_for attached
}

exercise()
{
	for buffer in frozen prompt late next_group; do
		inner delete-buffer -b "$buffer" 2>/dev/null || :
	done

	# The outer pane has a real terminal client. C-g switches its table;
	# the next key runs an already-parsed alias inside a nested command block.
	outer send-keys C-g x || fail "cannot send plugin keys"
	wait_for buffer_is frozen '-n; { literal } $HOME'
	outer send-keys -l 'typed nested text' || fail "cannot type at nested prompt"
	outer send-keys Enter || fail "cannot accept nested prompt"
	wait_for buffer_is prompt 'typed nested text'

	# This prompt takes a string, so it resolves the current alias when run.
	outer send-keys C-t || fail "cannot open deferred prompt"
	outer send-keys -l 'deferred text' || fail "cannot type at deferred prompt"
	outer send-keys Enter || fail "cannot accept deferred prompt"
	wait_for buffer_is late 'deferred text'

	# Failure skips the rest of the same group, then runs the later group.
	outer send-keys C-y || fail "cannot send grouped binding"
	wait_for buffer_is next_group independent
	if inner show-buffer -b skipped >/dev/null 2>&1; then
		fail "command after the failure ran in the same group"
	fi
}

inner new-session -d -s fixture -x 80 -y 24 'exec sleep 120' ||
	fail "cannot start server"
inner set -g @plugin-ready yes || fail "cannot set plugin fixture option"
inner set -t fixture @plugin-session 'session value' ||
	fail "cannot set session option"
inner set -w -t fixture:0 @plugin-window 'window value' ||
	fail "cannot set window option"
inner set -p -t fixture:0.0 @plugin-pane 'pane value' ||
	fail "cannot set pane option"
stock_c=$(inner list-keys -T prefix -F '#{key_command}' c) ||
	fail "cannot record the original stock c binding"
inner set -s 'command-alias[100]' 'fixture-frozen=set-buffer -b frozen' ||
	fail "cannot set compiled alias"
inner set -s 'command-alias[101]' 'fixture-late=set-buffer -b stale' ||
	fail "cannot set deferred alias"
inner set -s 'command-alias[103]' 'fixture-hook=set-buffer -b hook' ||
	fail "cannot set hook alias"
inner set -g @hook-order '' || fail "cannot mark hook invocations"
inner set-hook -g 'session-created[5]' \
    'set -gF @hook-order "#{@hook-order}S"' || fail "cannot bind session hook"
inner set-hook -g 'after-new-window[23]' \
    'fixture-hook -- "-hook; literal"; set -gF @hook-order "#{@hook-order}H"' ||
	fail "cannot bind aliased hook"

# This simulates the commands a plugin adds while the server is running.
# Neither server loads any configuration at startup.
cat >"$ROOT/plugin.conf" <<'EOF'
unbind-key '%'
unbind-key -a -T copy-mode-vi
bind-key -N 'Changed stock key' c display-message 'changed c'
bind-key -T empty-table -N 'note without command' F2
bind-key -n C-g switch-client -T restart-plugin
bind-key -r -T restart-plugin -N 'Synthetic plugin action' x {
	if-shell -F '#{@plugin-ready}' {
		fixture-frozen -- '-n; { literal } $HOME'
		command-prompt -b -p 'nested value' { set-buffer -b prompt -- '%%' }
	} {
		set-buffer -b wrong-branch 'if-shell used its else branch'
	}
}
bind-key -n C-t command-prompt -b -p 'deferred value' 'fixture-late -- "%%"'
bind-key -n C-y {
	select-window -t fixture:99999; set-buffer -b skipped yes
	set-buffer -b next_group independent
}
bind-key -n F10 { resize-pane -D -D3 }
bind-key -n F11 { resize-pane -D3 -D }
EOF
inner source-file "$ROOT/plugin.conf" || fail "cannot load synthetic plugin"
# A replacement must have no reason to reopen this file.
rm -f "$ROOT/plugin.conf"

inner set -s 'command-alias[100]' 'fixture-frozen=set-buffer -b stale' ||
	fail "cannot change compiled alias"
inner set -s 'command-alias[101]' 'fixture-late=set-buffer -b late' ||
	fail "cannot change deferred alias"
inner set -s 'command-alias[102]' 'set-buffer=display-message shadow' ||
	fail "cannot shadow a canonical command name"
inner set -s 'command-alias[103]' 'fixture-hook=set-buffer -b stale' ||
	fail "cannot change the hook alias"

phase=before
attach
exercise
inner list-keys -a >"$ROOT/keys.before" || fail "cannot list original bindings"
inner list-keys -T empty-table >/dev/null || fail "cannot find empty table"
cp "$TEST_TMUX" "$ROOT/candidate" || fail "cannot copy replacement image"
pid=$(inner display-message -p '#{pid}') || fail "cannot get server pid"
inner restart-server -n -b "$ROOT/candidate" || fail "rehearsal failed"
[ ! "/proc/$pid/exe" -ef "$ROOT/candidate" ] || fail "rehearsal replaced server"
inner detach-client -s fixture || fail "cannot detach original client"
wait_for detached

inner restart-server -b "$ROOT/candidate" || fail "restart-server failed"
[ "/proc/$pid/exe" -ef "$ROOT/candidate" ] || fail "wrong server image"
server_ready()
{
	inner has-session -t fixture >/dev/null 2>&1
}
wait_for server_ready
inner list-keys -a >"$ROOT/keys.after" || fail "cannot list restored bindings"
diff -u "$ROOT/keys.before" "$ROOT/keys.after" || fail "bindings changed"
inner list-keys -T empty-table >/dev/null || fail "empty table disappeared"
if inner list-keys -T copy-mode-vi >/dev/null 2>&1; then
	fail "removed stock table was recreated"
fi
if inner list-keys -T prefix '%' >/dev/null 2>&1; then
	fail "removed stock binding was recreated"
fi
option_is @plugin-ready yes || fail "global user option did not survive"
[ "$(inner show-options -qv -t fixture @plugin-session)" = 'session value' ] ||
	fail "session user option did not survive"
[ "$(inner show-options -wqv -t fixture:0 @plugin-window)" = 'window value' ] ||
	fail "window user option did not survive"
[ "$(inner show-options -pqv -t fixture:0.0 @plugin-pane)" = 'pane value' ] ||
	fail "pane user option did not survive"

phase=after
attach
exercise

# Hide default entries so the filtered binding is the only selectable key.
# Resetting it exercises the saved baseline, not the live list-keys snapshot.
inner customize-mode -t fixture:0 -f '#{==:#{key_note},Changed stock key}' ||
	fail "cannot open customize mode"
inner send-keys -t fixture:0 C Right j d y || fail "cannot reset changed key"
wait_for stock_binding_is_reset
inner send-keys -t fixture:0 q || fail "cannot exit customize mode"

option_is @hook-order '' || fail "startup replayed a creation hook"
inner new-window -d -t fixture -n hook-fixture 'exec sleep 120' ||
	fail "cannot trigger the restored hook"
wait_for buffer_is hook '-hook; literal'
option_is @hook-order H || fail "restored hook did not run exactly once"

exit 0
