#!/bin/sh

# Read the actual choose-tree display through an attached tmux client in a
# second server's PTY. capture-pane on the inner server shows the base pane.
set -e
PATH=/bin:/usr/bin
TERM=screen
export PATH TERM
unset TMUX TMUX_PANE
. "$(dirname "$0")/regress-common.inc"

[ -n "$TEST_TMUX" ] || TEST_TMUX=$(readlink -f ../tmux)
case "$TEST_TMUX" in
	/*) ;;
	*) exit 1 ;;
esac

TMP=$(mktemp -d)
HOME=$TMP/home
TMUX_TMPDIR=$TMP
export HOME TMUX_TMPDIR
mkdir "$HOME"

inner() { "$TEST_TMUX" -Linner -f /dev/null "$@"; }
outer() { "$TEST_TMUX" -Louter -f /dev/null "$@"; }
trap 'outer kill-server 2>/dev/null || :; inner kill-server 2>/dev/null || :; rm -rf "$TMP"' EXIT

key() { outer send-keys -t terminal:0 "$@"; }

resize()
{
	outer resize-window -t terminal:0 -y "$1"
	wait_for_output "$1" inner display-message -pt s00:0 '#{pane_height}'
}

open_tree()
{
	inner choose-tree -st s00:0 -O name "$@" -F \
	    '#{?pane_format,P-#{pane_index},#{?window_format,W-#{window_name},S-#{session_name}}}'
}

ids()
(
	prefix=$1
	i=$2
	while [ "$i" -le "$3" ]; do
		printf '%s%02d\n' "$prefix" "$i"
		i=$((i + 1))
	done
)

screen_matches()
{
	drawn=$(outer capture-pane -pt terminal:0) || return 1
	rows=$(printf '%s\n' "$drawn" | awk '
	    / \(sort: name\) \(view: preview\)/ { exit }
	    match($0, /(S-s[0-9][0-9]|W-[a-z]+[0-9][0-9]|P-[01])$/) {
		print substr($0, RSTART, RLENGTH)
	    }')
	[ "$rows" = "$expected" ] || return 1
	case "$preview" in
		any) return 0 ;;
		off) ! printf '%s\n' "$drawn" | grep -Fq '(view: preview)' ;;
		*) printf '%s\n' "$drawn" | grep -Fq " $preview (sort: name) (view: preview)" ;;
	esac
}

expect()
{
	preview=$2 expected=$3
	if ! wait_until screen_matches; then
		printf '%s: expected rows (preview: %s):\n%s\n' "$1" "$preview" "$expected" >&2
		printf 'Rendered screen:\n' >&2
		outer capture-pane -pt terminal:0 >&2
		exit 1
	fi
}

inner new-session -ds s00 -x 80 -y 32 'exec sleep 600'
inner set -g status off
for s in $(ids s 1 13); do
	inner new-session -ds "$s" -n one00 'exec sleep 600'
done
inner rename-window -t s08:0 eight00
for w in $(ids eight 1 12); do
	inner new-window -dt s08: -n "$w" 'exec sleep 600'
done
inner split-window -dt s08:12 'exec sleep 600'
for w in $(ids tail 1 4); do
	inner new-window -dt s13: -n "$w" 'exec sleep 600'
done

outer new-session -ds terminal -x 80 -y 32 \
    "exec '$TEST_TMUX' -Linner -f /dev/null attach -t s00"
wait_for_clients 1 inner
resize 32
open_tree
all=$(ids S-s 0 13)
expect 'initial tree' s00 "$all"
key -N 8 Down
expect 'before expansion' s08 "$all"
key Right
expect '32 rows with 13 windows' s08 "$(ids S-s 7 8; ids W-eight 0 12; ids S-s 9 13)"

resize 24
expect 'shrink with selection and preview' s08 "$(ids S-s 7 8; ids W-eight 0 12; ids S-s 9 9)"
resize 36
expect 'grow without blank list rows' s08 "$(ids S-s 3 8; ids W-eight 0 12; ids S-s 9 13)"
key h
expect 'collapse with selection and preview' s08 "$all"

resize 32
key g
key -N 2 Down
key l
expect 'short expansion does not scroll' s02 "$(ids S-s 0 2; printf 'W-one00\n'; ids S-s 3 13)"
key Left
expect 'collapse short session' s02 "$all"

resize 23
key End
key Right
expect 'expansion at end clamps to last full page' s13 \
    "$(ids S-s 5 13; printf 'W-one00\n'; ids W-tail 1 4)"
key Left
expect 'collapse at end' s13 "$all"

key g
key -N 8 Down
key +
exact=$(ids S-s 8 8; ids W-eight 0 12)
expect 'drop context when header and windows exactly fit' s08 "$exact"
key Right
expect 'second Right selects first window' 0 "$exact"
key -N 12 Down
key Right
expect 'opening a nested window leaves viewport unchanged' 12 "$exact"
key Down
expect 'scroll to first pane' any "$(ids W-eight 0 12; printf 'P-0\n')"
key -N 14 Up
key Left
expect 'collapse session with open nested window' s08 "$all"

resize 20
key l
expect 'oversized expansion with preview' s08 \
    "$(ids S-s 8 8; ids W-eight 0 10)"
key Left
expect 'collapse below full list height' s08 "$(ids S-s 2 13)"

resize 32
key Right
expect 'session span includes already expanded panes' s08 \
    "$(ids S-s 7 8; ids W-eight 0 12; printf 'P-0\nP-1\n'; ids S-s 9 11)"
key q
wait_for_output 0 inner display-message -pt s00:0 '#{pane_in_mode}'
open_tree -N
expect 'preview disabled' off "$all"
key -N 8 Down
key Right
expect 'no scroll when whole expansion fits without preview' off \
    "$(ids S-s 0 8; ids W-eight 0 12; ids S-s 9 13)"
key q
wait_for_output 0 inner display-message -pt s00:0 '#{pane_in_mode}'
for w in $(ids eight 13 34); do
	inner new-window -dt s08: -n "$w" 'exec sleep 600'
done
open_tree -N
expect 'large collapsed tree' off "$all"
key -N 8 Down
key Right
expect 'oversized expansion with preview disabled' off \
    "$(ids S-s 8 8; ids W-eight 0 30)"
key Enter
wait_for_output s08 inner list-clients -F '#{client_session}'
