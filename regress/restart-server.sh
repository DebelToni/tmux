#!/bin/sh
# Exercise replacement with a distinct executable inode on a private server.
set -eu
[ "$(uname -s)" = Linux ] || exit 0
export LC_ALL=C.UTF-8 TERM=screen SHELL=/bin/sh
unset TMUX TMUX_PANE
bin=${TEST_TMUX:-$(readlink -f ../tmux)}
root=$(mktemp -d)
export HOME=$root
server() { "$bin" -N -S "$root/s" "$@"; }
cleanup() {
	server kill-server 2>/dev/null || :
	rm -rf "$root"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
cp "$bin" "$root/tmux-2"
chmod 700 "$root/tmux-2"
# Do not replay a configuration that can launch programs or restore sessions.
printf 'run-shell "echo called >>%s/starts"\n' "$root" >"$root/.tmux.conf"
"$bin" -S "$root/s" -f "$root/.tmux.conf" new -ds test 'exec cat'
ids='#{pid} #{start_time} #{session_id} #{window_id} #{pane_id} #{pane_pid} #{pane_tty}'
identity=$(server display -p "$ids")
pid=${identity%% *}
socket=$(stat -c %i "$root/s")
for image in "$root/tmux-2" "$bin"; do
	server restart-server -n -b "$image"
	[ ! "/proc/$pid/exe" -ef "$image" ]
	server restart-server -b "$image"
	[ "/proc/$pid/exe" -ef "$image" ]
	[ "$(server display -p "$ids")" = "$identity" ]
	[ "$(stat -c %i "$root/s")" = "$socket" ]
	[ "$(wc -l <"$root/starts")" -eq 1 ]
done
server send-keys after Enter
n=0
while [ "$(server capture-pane -p | grep -c '^after$')" -lt 2 ]; do
	n=$((n + 1)); [ "$n" -lt 100 ] || exit 1
	sleep .02
done
server new-window -d 'sleep 30'
[ "$(server list-panes -a -F '#{pane_id}' | sort | tr '\n' ' ')" = '%0 %1 ' ]
