#!/bin/sh
# Failed rehearsals and unsafe states must leave the issuing server usable.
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
"$bin" -S "$root/s" -f /dev/null new -ds test 'exec cat'
ids='#{pid} #{start_time} #{pane_id} #{pane_pid} #{pane_tty}'
identity=$(server display -p "$ids")
reject() {
	if server restart-server "$@" 2>"$root/error"; then
		echo "unexpected success: $*" >&2
		exit 1
	fi
	[ -s "$root/error" ]
	[ "$(server display -p "$ids")" = "$identity" ]
}
reject -b relative
reject -b "$root/not-found"
reject -b /bin/false
# A program returning zero without confirming the restored graph is not tmux.
reject -b /bin/true
cp "$bin" "$root/not-safe"
chmod 777 "$root/not-safe"
reject -b "$root/not-safe"
server wait-for -L held
reject
server wait-for -U held
server pipe-pane 'cat >/dev/null'
reject
server pipe-pane
reject ';' kill-server
server restart-server -n
server restart-server
[ "$(server display -p "$ids")" = "$identity" ]
