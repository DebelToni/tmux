#!/bin/sh
# Validate both screens, raw attributes, split byte sequences and repeatability.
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
cat >"$root/emit" <<'EOF'
stty -echo
printf 'normal: \033[1;38;2;30;20;10mA\tB\033[0m\r\n'
printf '\033]8;id=1;https://example.org/\033\\link\033]8;;\033\\\r\n'
printf 'wide: あ and 👩‍💻 and e\314\201\r\n'
printf '\033[?1049h\033[H\033[2Jalternate: あ 👩‍💻\033[38;2;21;'
read -r line
printf '22;23mDONE\033[0m\r\n'
read -r line
printf '\033[?1049l'
exec cat
EOF
"$bin" -S "$root/s" -f /dev/null new -ds test -x 80 -y 20 "exec sh '$root/emit'"
tries=0
until server capture-pane -pP | grep -q '38;2;21;'; do
	tries=$((tries+1)); [ "$tries" -lt 100 ] || exit 1
	sleep .02
done
snapshot() {
	server capture-pane -pR
	server capture-pane -aep -S -
	server capture-pane -pP
}
snapshot >"$root/before"
grep -q 'normal:' "$root/before"
grep -q 'example.org' "$root/before"
for i in 1 2; do
	server restart-server
	snapshot >"$root/after"
	diff -u "$root/before" "$root/after"
done
server send-keys Enter
tries=0
until server capture-pane -ep | grep -q '38;2;21;22;23mDONE'; do
	tries=$((tries+1)); [ "$tries" -lt 100 ] || exit 1
	sleep .02
done
server send-keys Enter
tries=0
until server capture-pane -p | grep -q 'wide: あ and 👩‍💻'; do
	tries=$((tries+1)); [ "$tries" -lt 100 ] || exit 1
	sleep .02
done
