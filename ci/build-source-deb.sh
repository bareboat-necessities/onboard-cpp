#!/bin/bash
# Package the tested source tree as Debian source files and an installable .deb.
set -euo pipefail

output=${1:?artifact directory required}
version=$(dpkg-parsechangelog -S Version)
stem="onboard-cpp_${version#*:}"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

tree="$work/onboard-cpp"
mkdir "$tree"
git -c safe.directory="$PWD" archive --format=tar HEAD | tar -xf - -C "$tree"
install -m 644 debian/changelog "$tree/debian/changelog"
(cd "$work" && dpkg-source -b onboard-cpp)

package="$work/package"
source_files=("$work/$stem.dsc" "$work/$stem.tar.xz")
install -d "$package/DEBIAN" "$package/usr/src/onboard-cpp" "$package/usr/share/doc/onboard-cpp-src"
install -m 644 "${source_files[@]}" "$package/usr/src/onboard-cpp/"
install -m 644 debian/copyright "$package/usr/share/doc/onboard-cpp-src/"
gzip -n -9 < debian/changelog > "$package/usr/share/doc/onboard-cpp-src/changelog.gz"
cat > "$package/DEBIAN/control" <<EOF
Package: onboard-cpp-src
Source: onboard-cpp
Version: $version
Architecture: all
Section: devel
Priority: optional
Maintainer: $(dpkg-parsechangelog -S Maintainer)
Homepage: https://github.com/bareboat-necessities/onboard-cpp
Description: Debian source files for onboard-cpp
 This package installs the Debian source description and archive for the
 onboard-cpp on-screen keyboard under /usr/src/onboard-cpp/.
EOF

mkdir -p "$output"
dpkg-deb --root-owner-group --build "$package" "$output/onboard-cpp-src_${version#*:}_all.deb"
install -m 644 "${source_files[@]}" "$output/"
