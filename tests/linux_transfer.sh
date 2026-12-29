#!/bin/sh
# Run under Xvfb on a dedicated test display. No host keyboard or files.
set -eu
test -n "$DISPLAY" && test "$APERTURE_TEST_DISPLAY" = "$DISPLAY" || exit 64
test "$SDL_VIDEO_DRIVER" = x11
bin=$1
work=$(mktemp -d)
target=
source=
finish() {
    if [ -n "$source" ]; then kill "$source" 2>/dev/null || :; fi
    if [ -n "$target" ]; then kill "$target" 2>/dev/null || :; fi
    cat "$work"/*.log 2>/dev/null || :
    rm -f "$work/target.log" "$work/source.log"
    rmdir "$work"
}
trap finish EXIT
wait_log() {
    for i in $(seq 1 120); do
        if grep -q "$1" "$2"; then return; fi
        sleep .15
    done
    echo "Timed out waiting for $1"
    exit 1
}
"$bin" clipboard
"$bin" target >"$work/target.log" 2>&1 &
target=$!
wait_log 'READY target' "$work/target.log"
"$bin" source >"$work/source.log" 2>&1 &
source=$!
wait_log 'READY source' "$work/source.log"
xdotool mousemove --sync 150 180
xdotool mousedown 1
wait_log DRAG_STARTED "$work/source.log"
xdotool mousemove --sync 730 220
sleep .35
xdotool mouseup 1
wait_log XDND_FILES_OK "$work/target.log"
wait "$target"
target=
wait "$source"
source=
echo DESKTOP_TRANSFER_PASS
