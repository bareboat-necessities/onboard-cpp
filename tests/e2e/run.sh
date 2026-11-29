#!/bin/bash
# End-to-end test under Xvfb: start onboard-cpp, click keys, and record what
# an X11 client receives.
#
#   BUILD_DIR=build tests/e2e/run.sh AD03 LFSH AC06 long:AD03 shot:/tmp/popup.png
#
# Steps:
#   KEYID            tap the key with this id (ids as in the .onboard/.svg files)
#   long:KEYID       press for 0.9 s (long press)
#   at:X,Y           tap at screen coordinates
#   drag:X1,Y1,X2,Y2 press, hold (long press), move, release
#   swipe:X1,Y1,X2,Y2 press, move right away, release
#   move:X,Y         move the pointer (hover click)
#   sh:COMMAND       run a shell command, e.g. a D-Bus call
#   shot:FILE        screenshot of the root window (ImageMagick 'import')
#   sleep:SECONDS
#   cmd:ARGS         run a second onboard-cpp with ARGS (e.g. cmd:--toggle)
#   gdbus:METHOD     call org.onboard.Onboard.Keyboard.METHOD
#   prop:NAME        read a D-Bus property
#   struts           print _NET_WM_STRUT_PARTIAL of top-level windows
#   mem              print the keyboard's memory use (RSS, PSS)
#
# Results: $OUT/typed.txt (key events seen by the client), $OUT/onboard.log.
# Requires Xvfb, dbus-daemon, gdbus, a C compiler with Xlib/XTest headers.
set -u
SRC_DIR=$(cd "$(dirname "$0")/../.." && pwd)
BUILD_DIR=$(cd "${BUILD_DIR:-$SRC_DIR/build}" && pwd)
OUT=${OUT:-$BUILD_DIR/e2e}
mkdir -p "$OUT"
for tool in xtarget xclick xstruts; do
    if [ ! -x "$OUT/$tool" ] || [ "$SRC_DIR/tests/e2e/$tool.c" -nt "$OUT/$tool" ]; then
        cc -O1 -o "$OUT/$tool" "$SRC_DIR/tests/e2e/$tool.c" -lX11 -lXtst || exit 1
    fi
done

export DISPLAY=${E2E_DISPLAY:-:77}
Xvfb "$DISPLAY" -screen 0 1280x800x24 -nolisten tcp >/dev/null 2>&1 &
XVFB=$!
sleep 1
export XDG_CONFIG_HOME=$OUT/config XDG_DATA_HOME=$OUT/data
rm -rf "$XDG_CONFIG_HOME" "$XDG_DATA_HOME"
if [ -n "${E2E_CONFIG:-}" ]; then  # e.g. E2E_CONFIG='[word-suggestions]\nenabled=true'
    mkdir -p "$XDG_CONFIG_HOME/onboard-cpp"
    printf '%b\n' "$E2E_CONFIG" > "$XDG_CONFIG_HOME/onboard-cpp/onboard-cpp.conf"
fi
"$OUT/xtarget" > "$OUT/typed.txt" &
XT=$!
sleep 0.5
export DBUS_SESSION_BUS_ADDRESS=$(dbus-daemon --session --fork --print-address=1 --print-pid=3 3>"$OUT/dbus.pid" | head -1)
export ONBOARD_CPP_DATA_DIR=$SRC_DIR/data
ONBOARD_CPP_DUMP_KEYS=1 ${E2E_WRAPPER:-} "$BUILD_DIR/onboard-cpp" -d "${OBDEBUG:-info}" ${ONBOARD_ARGS:-} \
    > "$OUT/keys.txt" 2> "$OUT/onboard.log" &
OB=$!
# wait for the first draw, which dumps the key positions; a keyboard that
# starts hidden (E2E_HIDDEN=1, e.g. with auto-show) only for its D-Bus name
up() {
    if [ -n "${E2E_HIDDEN:-}" ]; then
        gdbus call --session --dest org.freedesktop.DBus --object-path /org/freedesktop/DBus \
            --method org.freedesktop.DBus.NameHasOwner org.onboard.Onboard 2>/dev/null | grep -q true
    else
        grep -q '^KEY ' "$OUT/keys.txt" 2>/dev/null
    fi
}
for _ in $(seq 100); do
    up && break
    sleep 0.2
done
up || echo "e2e: keyboard didn't come up" >&2
sleep 0.5

key() { grep "^KEY $1 " "$OUT/keys.txt" | tail -1 | awk '{print $3, $4}'; }  # latest layout
click() {
    local pos
    pos=$(key "$1")
    if [ -z "$pos" ]; then echo "e2e: no key '$1'" >&2; return; fi
    "$OUT/xclick" $pos "${2:-30}"
    sleep 0.15
}
dbus_call() {
    gdbus call --session --dest org.onboard.Onboard --object-path /org/onboard/Onboard/Keyboard --method "$@"
}

for k in "$@"; do
    case $k in
    shot:*) import -window root "${k#shot:}" ;;
    sleep:*) sleep "${k#sleep:}" ;;
    struts) "$OUT/xstruts" ;;
    smaps) awk '/^[0-9a-f]+-/{f=$6} /^Rss:/{r[f]+=$2} END{for (k in r) printf "SMAPS: %6d kB %s\n", r[k], k}' /proc/$OB/smaps | sort -k2 -nr | head -25 ;;
    mem) awk '/^(VmRSS|VmHWM|RssAnon|RssFile):/{printf "%s %s kB  ", $1, $2} END{print ""}' /proc/$OB/status | sed 's/^/MEM: /'
         awk '/^Pss:/{s+=$2} /^Private_Dirty:/{d+=$2} END{printf "MEM: PSS %d kB, private dirty %d kB\n", s, d}' /proc/$OB/smaps ;;
    cmd:*) "$BUILD_DIR/onboard-cpp" ${k#cmd:} 2>&1 | sed 's/^/CMD: /'; sleep 0.4 ;;
    gdbus:*) dbus_call "org.onboard.Onboard.Keyboard.${k#gdbus:}" | sed 's/^/GDBUS: /'; sleep 0.4 ;;
    prop:*) dbus_call org.freedesktop.DBus.Properties.Get org.onboard.Onboard.Keyboard "${k#prop:}" | sed 's/^/PROP: /' ;;
    long:*) click "${k#long:}" 900 ;;
    at:*) "$OUT/xclick" $(echo "${k#at:}" | tr , " "); sleep 0.2 ;;
    drag:*) "$OUT/xclick" drag $(echo "${k#drag:}" | tr , " "); sleep 0.2 ;;
    swipe:*) "$OUT/xclick" swipe $(echo "${k#swipe:}" | tr , " "); sleep 0.2 ;;
    move:*) "$OUT/xclick" move $(echo "${k#move:}" | tr , " "); sleep 0.1 ;;
    xkey:*) "$OUT/xclick" key "${k#xkey:}"; sleep 0.2 ;;  # a key from outside (XTest)
    sh:*) eval "${k#sh:}" 2>&1 | sed 's/^/SH: /' ;;  # $OB is the keyboard's pid
    *) click "$k" ;;
    esac
done
sleep 0.5
kill $OB $XT 2>/dev/null
sleep 0.3
kill $XVFB $(cat "$OUT/dbus.pid") 2>/dev/null
wait 2>/dev/null
cat "$OUT/typed.txt"
