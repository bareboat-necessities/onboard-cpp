#!/bin/bash
# Test the Onboard window under an X11 window manager that implements EWMH.
set -euo pipefail

if [[ ${1:-} != --inside-x11 ]]; then
    exec xvfb-run -a -s '-screen 0 1280x800x24' dbus-run-session -- "$0" --inside-x11
fi

src_dir=$(cd "$(dirname "$0")/../.." && pwd)
build_dir=$(cd "${BUILD_DIR:-$src_dir/build}" && pwd)
work_dir=$(mktemp -d)
export XDG_CONFIG_HOME=$work_dir/config XDG_DATA_HOME=$work_dir/data XDG_CACHE_HOME=$work_dir/cache
export ONBOARD_CPP_DATA_DIR=$src_dir/data GDK_BACKEND=x11 LC_ALL=C
config=$XDG_CONFIG_HOME/onboard-cpp/onboard-cpp.conf
mkdir -p "$(dirname "$config")"

keyboard_pid= window_id= wm_pid=
finish() {
    local result=$?
    if ((result != 0)); then
        cat "$work_dir"/*.log >&2
        if [[ -n $window_id ]]; then
            xwininfo -id "$window_id" >&2 || true
            xprop -id "$window_id" _NET_WM_STATE >&2 || true
        fi
    fi
    if [[ -n $keyboard_pid ]]; then
        kill "$keyboard_pid" 2>/dev/null || true
        wait "$keyboard_pid" 2>/dev/null || true
    fi
    if [[ -n $wm_pid ]]; then
        kill "$wm_pid" 2>/dev/null || true
        wait "$wm_pid" 2>/dev/null || true
    fi
    rm -rf "$work_dir"
}
trap finish EXIT

wait_for() {
    local description=$1
    shift
    for _ in {1..100}; do
        if "$@"; then
            return 0
        fi
        sleep 0.05
    done
    echo "Timed out waiting for $description" >&2
    return 1
}

has_window_manager() {
    xprop -root -notype _NET_SUPPORTING_WM_CHECK | grep -q '0x'
}

find_keyboard_window() {
    window_id=$(wmctrl -lp 2>/dev/null | awk -v pid="$keyboard_pid" '$3 == pid && $NF == "Onboard" {print $1; exit}')
    [[ -n $window_id ]]
}

start_keyboard() {
    "$build_dir/onboard-cpp" -d info "$@" >"$work_dir/onboard.log" 2>&1 &
    keyboard_pid=$!
    wait_for 'the Onboard window' find_keyboard_window
}

stop_keyboard() {
    kill "$keyboard_pid"
    wait "$keyboard_pid"
    keyboard_pid= window_id=
}

geometry_matches() {
    local geometry
    geometry=$(xwininfo -id "$window_id" | awk '
        /Absolute upper-left X:/ { x=$NF }
        /Absolute upper-left Y:/ { y=$NF }
        /Width:/ { width=$NF }
        /Height:/ { height=$NF }
        END { print x, y, width, height }
    ')
    [[ $geometry == "$1" ]]
}

has_wm_state() {
    xprop -id "$window_id" _NET_WM_STATE | grep -Fq "_NET_WM_STATE_$1"
}

expect_protected_geometry() {
    local geometry=$1
    wait_for "geometry $geometry" geometry_matches "$geometry"
    if has_wm_state FULLSCREEN || has_wm_state MAXIMIZED; then
        echo 'Onboard retained fullscreen or maximized state' >&2
        return 1
    fi
}

write_geometry() {
    printf '[window.landscape]\nx=%s\ny=%s\nwidth=%s\nheight=%s\n' "$@" > "$config"
}

cat > "$work_dir/openbox.xml" <<'EOF'
<openbox_config xmlns="http://openbox.org/3.4/rc">
  <applications>
    <application class="OnboardTestOversize" title="Onboard">
      <size><width>100%</width><height>100%</height></size>
    </application>
  </applications>
</openbox_config>
EOF
openbox --sm-disable --config-file "$work_dir/openbox.xml" >"$work_dir/openbox.log" 2>&1 &
wm_pid=$!
wait_for Openbox has_window_manager

start_keyboard
expect_protected_geometry '0 640 1280 160'
stop_keyboard

# A window manager may assign the whole screen without setting a fullscreen flag.
start_keyboard --class=OnboardTestOversize
expect_protected_geometry '0 640 1280 160'
stop_keyboard

printf '[window]\nprevent-fullscreen=false\n' > "$config"
start_keyboard --class=OnboardTestOversize --position-y=0
wait_for 'screen-filling Openbox rule with protection disabled' geometry_matches '0 0 1280 800'
stop_keyboard

write_geometry 0 0 1280 800
start_keyboard
expect_protected_geometry '0 640 1280 160'
stop_keyboard

write_geometry 120 340 700 170
start_keyboard
expect_protected_geometry '120 340 700 170'

# Wait out the initial configure events so this also exercises geometry saving.
sleep 1.1
# Give Openbox and Onboard time to process each asynchronous state request.
wmctrl -ir "$window_id" -b add,fullscreen
sleep 0.3
expect_protected_geometry '120 340 700 170'
wmctrl -ir "$window_id" -b add,maximized_vert,maximized_horz
sleep 1.1
expect_protected_geometry '120 340 700 170'
stop_keyboard

start_keyboard
expect_protected_geometry '120 340 700 170'
stop_keyboard

write_geometry 120 340 700 170
printf '\n[window]\nprevent-fullscreen=false\n' >> "$config"
start_keyboard
wmctrl -ir "$window_id" -b add,fullscreen
wait_for fullscreen has_wm_state FULLSCREEN
wmctrl -ir "$window_id" -b remove,fullscreen
wait_for 'geometry restored after fullscreen' geometry_matches '120 340 700 170'
wmctrl -ir "$window_id" -b add,maximized_vert,maximized_horz
wait_for maximization has_wm_state MAXIMIZED_VERT
wait_for maximization has_wm_state MAXIMIZED_HORZ
stop_keyboard
