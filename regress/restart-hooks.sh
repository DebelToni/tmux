#!/bin/sh

[ "$(uname -s)" = Linux ] || exit 0

set -eu
PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C
SHELL=/bin/sh
export PATH TERM LC_ALL SHELL
unset TMUX TMUX_PANE TMUX_TMPDIR XDG_CONFIG_HOME XDG_STATE_HOME

TEST_TMUX=$(readlink -f "${TEST_TMUX:-../tmux}")
[ -x "$TEST_TMUX" ]
ROOT=$(mktemp -d "${TMPDIR:-/tmp}/tmux-restart-hooks.XXXXXX")
HOME="$ROOT/home"
export HOME

run()
{
	"$TEST_TMUX" -S"$ROOT/tmux.sock" -f/dev/null "$@"
}

cleanup()
{
	run kill-server >/dev/null 2>&1 || :
	rm -rf "$ROOT"
}

fail()
{
	printf '%s\n' "$*" >&2
	exit 1
}

trap cleanup EXIT
trap 'exit 1' HUP INT TERM
mkdir "$HOME"
cp "$TEST_TMUX" "$ROOT/replacement"
run new-session -d -s hooks cat
run new-session -d -s shadow cat
pane=$(run split-window -dt hooks:0 -P -F '#{pane_id}' cat)
pid=$(run display-message -p '#{pid}')
run set -gw remain-on-exit on
run set-environment -g HOOK_TOKEN expanded

# Source typed command blocks, then change the aliases. Neither the old alias
# nor the canonical command can be expanded again when restoring these lists.
run set -s 'command-alias[24]' 'fixture-put=set-option -ga @trace'
run set -s default-client-command \
    "display-message -pt hooks:0 -- '-scalar \$HOOK_TOKEN ; #{session_name}'"
cat >"$ROOT/hooks.conf" <<'EOF'
set-hook -g 'session-renamed[02]' {
    fixture-put '-literal $HOOK_TOKEN ; "quote" \slash'
    if-shell -F '#{==:#{session_name},hooks}' {
        set -gaF @trace '|#{hook}:#{session_name}'
        set -g @empty ''
        bind-key -T option-fixture N { display-message -p 'nested ; key' }
    }
}
set-hook -g 'session-renamed[10]' { set -ga @trace '|ten' }
set-hook -g 'session-renamed[label]' { set -ga @trace '|label' }
set-hook -t shadow session-renamed ''
set-hook -g @fixture-event 'set -gF @event-result "#{hook}:#{session_name}"'
set -g '@plain name' 'set -g @plain-fired wrong'
EOF
run source-file "$ROOT/hooks.conf"
run set -s 'command-alias[24]' 'fixture-put=display-message'
run set -s 'command-alias[25]' 'set-option=display-message'
run set-hook -pt "$pane" pane-died \
    'set -gF @dead-hook "#{hook}:#{pane_id}"'

check_hooks()
{
	[ "$(run)" = '-scalar $HOOK_TOKEN ; hooks' ] ||
		fail 'scalar command option changed'
	[ "$(run show-options -pAv -t "$pane" remain-on-exit)" = on ] ||
		fail 'pane no longer inherits remain-on-exit'

	run set -g @trace ''
	run set -g @empty nonempty
	run set-hook -Rt shadow:0 session-renamed
	[ -z "$(run show-options -gv @trace)" ] ||
		fail 'empty local hook array no longer shadows the global array'
	run set-hook -Rt hooks:0 session-renamed
	expected='-literal $HOOK_TOKEN ; "quote" \slash|session-renamed:hooks|ten|label'
	[ "$(run show-options -gv @trace)" = "$expected" ] ||
		fail "hook arguments, format or array order changed: $(run show-options -gv @trace)"
	[ -z "$(run show-options -gv @empty)" ] || fail 'empty argument lost'
	[ "$(run list-keys -F '#{key_command}' -T option-fixture N)" = \
	    'display-message -p "nested ; key"' ] ||
		fail 'nested hook binding did not retain its command'
	run unbind-key -a -T option-fixture

	run set -g @event-result ''
	run set-hook -Et hooks:0 @fixture-event
	[ "$(run show-options -gv @event-result)" = '@fixture-event:hooks' ] ||
		fail 'custom @ hook event was not registered'
	run set-hook -Et hooks:0 '@plain name'
	[ "$(run show-options -gv '@plain name')" = 'set -g @plain-fired wrong' ] &&
	    [ -z "$(run show-options -gqv @plain-fired)" ] ||
		fail 'ordinary @ option changed or became a hook'
}

check_hooks
run set-hook -gt hooks:0 -B '@fixture-monitor::#{session_name}'
if error=$(run restart-server -n 2>&1); then
	fail 'restart accepted an active hook monitor'
fi
case "$error" in
*'restart does not support hook monitor @fixture-monitor (set-hook -B)'*) ;;
*) fail "wrong monitor refusal: $error" ;;
esac
run show-hooks -gB @fixture-monitor | grep -q '^@fixture-monitor::' ||
	fail 'refused restart removed the active monitor'
run set-hook -gu -B @fixture-monitor

run restart-server -b "$ROOT/replacement"
[ "$(readlink "/proc/$pid/exe")" = "$ROOT/replacement" ] ||
	fail 'replacement did not adopt the original server PID'
check_hooks

run send-keys -t "$pane" C-d
i=0
while [ "$(run show-options -gqv @dead-hook)" != "pane-died:$pane" ]; do
	[ "$i" -lt 50 ] || fail 'inherited remain-on-exit or pane hook was lost'
	i=$((i + 1))
	sleep 0.1
done
[ "$(run display-message -pt "$pane" '#{pane_dead}')" = 1 ] ||
	fail 'exited pane did not remain visible'
