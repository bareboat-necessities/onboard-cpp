#!/bin/bash
# Build the onboard-cpp Debian package inside a Debian container.
#
#   docker run --rm -v "$PWD":/src -w /src debian:bookworm ci/build-deb.sh
#
# Environment:
#   VERSION_SUFFIX  appended to the version in debian/changelog
#                   (e.g. "+ci42~bookworm"); the changelog is left alone if unset
#   OUT_DIR         where the .deb files go (default: dist)
set -euo pipefail

export DEBIAN_FRONTEND=noninteractive
OUT_DIR=${OUT_DIR:-dist}

apt-get update -qq
apt-get install -y -qq --no-install-recommends devscripts equivs build-essential >/dev/null
mk-build-deps --install --remove \
    --tool "apt-get -y -qq --no-install-recommends -o Debug::pkgProblemResolver=yes" debian/control

if [ -n "${VERSION_SUFFIX:-}" ]; then
    version="$(dpkg-parsechangelog -S Version)${VERSION_SUFFIX}"
    codename=$(. /etc/os-release && echo "${VERSION_CODENAME:-unstable}")
    {
        echo "onboard-cpp (${version}) ${codename}; urgency=medium"
        echo
        echo "  * Automated build${GITHUB_SHA:+ of ${GITHUB_SHA:0:12}}."
        echo
        echo " -- $(dpkg-parsechangelog -S Maintainer)  $(date -R)"
        echo
        cat debian/changelog
    } > debian/changelog.ci
    mv debian/changelog.ci debian/changelog
fi

dpkg-buildpackage -us -uc -b

mkdir -p "$OUT_DIR"
for f in ../onboard-cpp*_*.deb ../onboard-cpp*_*.ddeb; do
    [ -e "$f" ] || continue
    case $f in
        *-dbgsym_*) mkdir -p "$OUT_DIR/dbgsym" && mv "$f" "$OUT_DIR/dbgsym/" ;;
        *) mv "$f" "$OUT_DIR/" ;;
    esac
done
ls -l "$OUT_DIR"
