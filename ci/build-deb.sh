#!/bin/bash
# Build the onboard-cpp Debian package inside a Debian container.
#
#   docker run --rm -v "$PWD":/src -w /src debian:bookworm ci/build-deb.sh
#
# Environment:
#   DEBIAN_SUITE and DEBIAN_ARCHITECTURE  require this official build target
#                   and stamp a suite-specific package version; set both
#   SOURCE_DATE_EPOCH  source commit timestamp required for official builds
#                      to set deterministic package versions and build dates
#   VERSION_SUFFIX  appended to the version in debian/changelog
#                   for custom builds without DEBIAN_SUITE
#   OUT_DIR         where the Debian build artifacts go (default: dist)
set -euo pipefail

source "$(dirname "$0")/debian-version.sh"

export DEBIAN_FRONTEND=noninteractive
OUT_DIR=${OUT_DIR:-dist}
codename=$(. /etc/os-release && echo "${VERSION_CODENAME:-unstable}")
architecture=$(dpkg --print-architecture)
suffix=${VERSION_SUFFIX:-}

if [ -n "${DEBIAN_SUITE:-}${DEBIAN_ARCHITECTURE:-}" ]; then
    if [ -n "$suffix" ] || [ "${DEBIAN_SUITE:-}" != "$codename" ] ||
        [ "${DEBIAN_ARCHITECTURE:-}" != "$architecture" ]; then
        echo "Expected target ${DEBIAN_SUITE:-unset}/${DEBIAN_ARCHITECTURE:-unset}, found $codename/$architecture; omit VERSION_SUFFIX for official builds" >&2
        exit 1
    fi
    suffix=$(debian_version_suffix "$codename" "${SOURCE_DATE_EPOCH:-}")
    case "$architecture" in
        amd64|arm64|armhf) ;;
        *) echo "Unsupported Debian architecture: $architecture" >&2; exit 1 ;;
    esac
fi

apt-get update -qq
build_tools=(devscripts equivs build-essential)
if [ -n "${DEBIAN_SUITE:-}" ] && [ "$architecture" = amd64 ]; then
    build_tools+=(git)
fi
apt-get install -y -qq --no-install-recommends "${build_tools[@]}" >/dev/null
mk-build-deps --install --remove \
    --tool "apt-get -y -qq --no-install-recommends -o Debug::pkgProblemResolver=yes" debian/control

version="$(dpkg-parsechangelog -S Version)$suffix"
dpkg --validate-version "$version"
if [ -n "${DEBIAN_SUITE:-}" ]; then
    previous_version="0.4.2+$(debian_suite_revision "$codename")"
    if ! dpkg --compare-versions "$version" gt "$previous_version"; then
        echo "$version must upgrade the published $previous_version" >&2
        exit 1
    fi
fi

if [ -n "$suffix" ]; then
    original_changelog=$(mktemp)
    cp debian/changelog "$original_changelog"
    trap 'cp "$original_changelog" debian/changelog; rm -f "$original_changelog"' EXIT
    maintainer=$(dpkg-parsechangelog -S Maintainer)
    build_date=$(date -u -R -d "@${SOURCE_DATE_EPOCH:-$(date +%s)}")
    {
        echo "onboard-cpp (${version}) ${codename}; urgency=medium"
        echo
        echo "  * Automated build${GITHUB_SHA:+ of ${GITHUB_SHA:0:12}}."
        echo
        echo " -- $maintainer  $build_date"
        echo
        cat "$original_changelog"
    } > debian/changelog
fi

if [ -n "${DEBIAN_SUITE:-}" ] && [ "$architecture" = amd64 ]; then
    bash ci/build-source-deb.sh "$OUT_DIR"
fi
dpkg-buildpackage -us -uc -b

artifact_version=${version#*:}
mkdir -p "$OUT_DIR"
mv "../onboard-cpp_${artifact_version}_${architecture}.deb" \
   "../onboard-cpp_${artifact_version}_${architecture}.buildinfo" "$OUT_DIR/"
for extension in deb ddeb; do
    debug="../onboard-cpp-dbgsym_${artifact_version}_${architecture}.$extension"
    if [ -f "$debug" ]; then
        mkdir -p "$OUT_DIR/dbgsym"
        mv "$debug" "$OUT_DIR/dbgsym/"
    fi
done
ls -l "$OUT_DIR"
