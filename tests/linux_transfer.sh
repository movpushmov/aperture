#!/bin/sh
# Run under Xvfb on a dedicated test display. No host keyboard or files.
set -eu
test -n "$DISPLAY" && test "$APERTURE_TEST_DISPLAY" = "$DISPLAY" || exit 64
test "$SDL_VIDEO_DRIVER" = x11
bin=$1
mode=${2:-x11}
work=$(mktemp -d)
target=
source=
weston=
finish() {
    if [ -n "$source" ]; then kill "$source" 2>/dev/null || :; fi
    if [ -n "$target" ]; then kill "$target" 2>/dev/null || :; fi
    if [ -n "$weston" ]; then kill "$weston" 2>/dev/null || :; fi
    cat "$work"/*.log 2>/dev/null || :
    rm -f "$work/target.log" "$work/source.log" "$work/wayland.log"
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
case $mode in
    wayland)
        export WAYLAND_DISPLAY="aperture-test-$$" SDL_VIDEO_DRIVER=wayland SDL_VIDEODRIVER=wayland
        weston --no-config --backend=x11 --width=1420 --height=920 --renderer=pixman \
            --idle-time=0 --socket="$WAYLAND_DISPLAY" >"$work/wayland.log" 2>&1 &
        weston=$!
        for i in $(seq 1 80); do
            if [ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]; then break; fi
            kill -0 "$weston" || exit 1
            sleep .25
        done
        test -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY"
        sleep 1
        parent=$(xwininfo -root -tree | awk '/"Weston Compositor/ {print $1; exit}')
        test -n "$parent"
        xdotool mousemove 0 0
        ;;
    x11) ;;
    *) exit 64 ;;
esac
"$bin" clipboard
"$bin" target >"$work/target.log" 2>&1 &
target=$!
wait_log 'READY target' "$work/target.log"
"$bin" source >"$work/source.log" 2>&1 &
source=$!
wait_log 'READY source' "$work/source.log"
if [ "$mode" = wayland ]; then
    # Wayland assigns its own toplevel positions. Find the small source
    # above the maximized receiver using only this nested Xvfb display.
    sleep 1
    for x in 155 446 737 1028 1320; do
        for y in 155 355 555 755 880; do
            xdotool mousemove --window "$parent" "$x" "$y"
            sleep .25
            if grep -q OVER_SOURCE "$work/source.log"; then break 2; fi
        done
    done
    grep -q OVER_SOURCE "$work/source.log"
else
    xdotool mousemove --sync 150 180
fi
xdotool mousedown 1
wait_log DRAG_STARTED "$work/source.log"
if [ "$mode" = wayland ]; then
    if [ "$x" -gt 700 ]; then end=110; else end=1280; fi
    xdotool mousemove --window "$parent" "$end" 410
    sleep .25
    xdotool mousemove --window "$parent" "$((end+24))" 430
    expected=WAYLAND_FILES_OK
else
    xdotool mousemove --sync 730 220
    expected=XDND_FILES_OK
fi
sleep .35
xdotool mouseup 1
wait_log "$expected" "$work/target.log"
wait "$target"
target=
wait "$source"
source=
echo DESKTOP_TRANSFER_PASS
