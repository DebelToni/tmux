#!/bin/sh
# Validate visible and hidden dimensions before a restart can touch a PTY.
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
snapshot() {
	server list-windows -a -F '#{session_id} #{window_id} #{window_zoomed_flag} #{window_layout} #{window_visible_layout}'
	server list-panes -a -F '#{pane_id} #{pane_pid} #{pane_tty} #{pane_left},#{pane_top} #{pane_width}x#{pane_height} #{alternate_on} #{pane_floating_flag}'
}
check() {
	# Settle the live panes' 250 ms coalesced resizes.
	sleep .6
	snapshot >"$root/before"
	server restart-server -n
	server restart-server
	snapshot >"$root/after"
	diff -u "$root/before" "$root/after"
}
"$bin" -S "$root/s" -f /dev/null new -ds test -x 80 -y 32 'exec cat'
server split-window -d 'exec cat'
server set -w pane-border-status top
server set -w pane-scrollbars on
server set -w pane-scrollbars-position left
server set -p -t %0 pane-scrollbars-style 'width=3,pad=2'
server split-window -d "printf '\033[?1049h'; exec cat"
check
[ "$(server display -p -t %2 '#{alternate_on}:#{pane_width}')" = 1:80 ]
server set -w pane-border-status off
server set -w pane-scrollbars off
server new-pane -df -x 32 -y 8 -X 10 -Y 4 'exec cat'
server resize-pane -Z -t %0
check
server resize-pane -Z -t %0
server split-window -d ''
server new-session -ds grouped -t test
check
