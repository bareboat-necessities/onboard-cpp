#!/bin/bash
# Install a built package into a clean Debian container and smoke-test it.
#
#   docker run --rm -v "$PWD":/src -w /src debian:bookworm ci/test-deb.sh dist/onboard-cpp_*.deb
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive

apt-get update -qq
apt-get install -y -qq --no-install-recommends onboard >/dev/null
input_group=$(getent group input || test "$?" -eq 2)
version=$(dpkg-deb -f "${1:?runtime .deb required}" Version)
source_package="$(dirname "$1")/onboard-cpp-src_${version#*:}_all.deb"
source_options=()
if [ -f "$source_package" ]; then
    source_options=("$source_package" dpkg-dev)
fi
apt-get install -y -qq --no-install-recommends "$@" "${source_options[@]}" >/dev/null

if [ "${#source_options[@]}" -ne 0 ]; then
    test "$(dpkg-query -W -f '${Architecture} ${Version}' onboard-cpp-src)" = "all $version"
    scratch=$(mktemp -d)
    trap 'rm -rf "$scratch"' EXIT
    dpkg-source -x "/usr/src/onboard-cpp/onboard-cpp_${version#*:}.dsc" "$scratch/source"
    test -f "$scratch/source/CMakeLists.txt"
    test "$(dpkg-parsechangelog -l "$scratch/source/debian/changelog" -S Version)" = "$version"
fi

set -x
test "$(dpkg-query -S /usr/bin/onboard)" = 'onboard: /usr/bin/onboard'
test "$(dpkg-query -S /usr/bin/onboard-cpp)" = 'onboard-cpp: /usr/bin/onboard-cpp'
test -x /usr/bin/onboard
test "$(getent group input || test "$?" -eq 2)" = "$input_group"
test ! -e /etc/xdg/autostart/onboard-cpp.desktop
onboard-cpp --version
onboard-cpp --list-layouts | grep -q '^Compact'
onboard-cpp --list-themes | grep -q '^Nightshade'
test -f /usr/lib/udev/rules.d/72-onboard-cpp-uinput.rules
test -f /usr/share/applications/onboard-cpp.desktop
test -f /usr/share/onboard-cpp/ui/settings.ui
test -f /usr/share/onboard-cpp/emojione/svg/1f600.svg
test -f /usr/share/onboard-cpp/ui/settings_scanner_dialog.ui
test -f /usr/share/onboard-cpp/models/en_US.lm
test "$(ls /usr/share/onboard-cpp/models/*.lm | wc -l)" -ge 29
onboard-cpp-render -l Compact -t Nightshade -s 900x300 -o /tmp/compact.png
test -s /tmp/compact.png
for layout in Small Phone Full-Keyboard Whiteboard; do
    onboard-cpp-render -l "$layout" -s 800x300 -o "/tmp/$layout.png"
done
