#!/bin/sh
# Exercise actual chooser key dispatch and the rendered cursor, not just ls.
set -eu
PATH=/bin:/usr/bin
TERM=screen
export PATH TERM
unset TMUX TMUX_PANE
. ./regress-common.inc
bin=${TEST_TMUX:-$(readlink -f ../tmux)}
root=$(mktemp -d)
HOME=$root
TMUX_TMPDIR=$root
export HOME TMUX_TMPDIR
inner() { "$bin" -Linner -f /dev/null "$@"; }
outer() { "$bin" -Louter -f /dev/null "$@"; }
trap 'outer kill-server 2>/dev/null || :; inner kill-server 2>/dev/null || :; rm -rf "$root"' EXIT
key() { outer send-keys -t terminal:0 "$@"; }
windows() { inner list-windows -t zebra -F '#{window_name}' | paste -sd, -; }
order() { inner ls -O index -F '#{session_name}' | paste -sd, -; }
identity() { inner list-panes -a -F '#{session_id} #{window_id} #{pane_id} #{pane_pid} #{pane_tty}' | sort; }
open_tree() {
	sort=$1
	shift
	inner choose-tree -Zst zebra:0 -O "$sort" -F '#{?session_format,S-#{session_name},W-#{window_name}}' "$@"
}
close_tree() {
	key q
	wait_for_output 0 inner display -p -t zebra:0 '#{pane_in_mode}'
}
visible() {
	screen=$(outer capture-pane -pt terminal:0) || return 1
	rows=$(printf '%s\n' "$screen" | awk '/ \(sort: / {exit} match($0, /S-[a-z]+$/) {print substr($0,RSTART+2)}' | paste -sd, -)
	[ "$rows" = "$1" ] && printf '%s\n' "$screen" | grep -Fq " $2 (sort: "
}
expect() {
	if ! wait_until visible "$1" "$2"; then
		outer capture-pane -pt terminal:0 >&2
		exit 1
	fi
}
inner new -ds zebra -n first 'exec sleep 600'
inner set -g status off
inner new-window -dt zebra: -n second 'exec sleep 600'
inner new -ds alpha 'exec sleep 600'
inner new -ds bravo 'exec sleep 600'
outer new -ds terminal -x 90 -y 32 "exec '$bin' -Linner -f /dev/null attach -t zebra"
wait_for_clients 1 inner
before=$(identity)
open_tree index
expect zebra,alpha,bravo zebra
key Right
wait_for_text W-second outer capture-pane -pt terminal:0
key J
expect alpha,zebra,bravo zebra
key S-Down
expect alpha,bravo,zebra zebra
key J K
expect alpha,zebra,bravo zebra
key S-Up
expect zebra,alpha,bravo zebra
key J J
expect alpha,bravo,zebra zebra
wait_for_text W-second outer capture-pane -pt terminal:0
close_tree
open_tree index -r
expect zebra,bravo,alpha zebra
key J
expect bravo,zebra,alpha zebra
close_tree
open_tree name
expect alpha,bravo,zebra zebra
key K Up
expect alpha,bravo,zebra bravo
close_tree
[ "$(order)" = alpha,zebra,bravo ]
# A filtered move exchanges only the visible positions, skipping zebra.
open_tree index -f '#{!=:#{session_name},zebra}'
key g
expect alpha,bravo alpha
key J
expect bravo,alpha alpha
close_tree
[ "$(order)" = bravo,zebra,alpha ]
inner swap-session -s alpha -t bravo
# Window rows still move the window, not the enclosing session.
open_tree index
expect alpha,zebra,bravo zebra
key Right Down J
wait_for_output second,first windows
key K
wait_for_output first,second windows
close_tree
[ "$(identity)" = "$before" ]
[ "$(inner ls -O creation -F '#{session_name}' | paste -sd, -)" = zebra,alpha,bravo ]
inner swap-session -s alpha -t bravo
[ "$(order)" = bravo,zebra,alpha ]
inner rename-session -t bravo charlie
inner new -ds more 'exec sleep 600'
inner kill-session -t alpha
[ "$(order)" = charlie,zebra,more ]
[ "$(inner ls -O index -F '#{session_id}:#{session_index}' | paste -sd, -)" = '$2:0,$0:1,$3:3' ]
inner detach-client -s zebra
wait_for_clients 0 inner
if [ "$(uname -s)" = Linux ]; then
	sleep .4
	before=$(identity)
	inner restart-server
	[ "$(identity)" = "$before" ]
	[ "$(order)" = charlie,zebra,more ]
fi
inner swap-session -R
[ "$(order)" = zebra,charlie,more ]
