#!/bin/bash
# Assemble already-tested artifacts from the six Debian jobs.
set -euo pipefail
shopt -s nullglob

source "$(dirname "$0")/debian-version.sh"

artifacts=${1:?artifact directory required}
output=${2:?output directory required}
repository=${GITHUB_REPOSITORY:-bareboat-necessities/onboard-cpp}
source_commit=$(git rev-parse HEAD)
source_epoch=$(git show -s --format=%ct "$source_commit")
source_version=$(dpkg-parsechangelog -S Version)
tag="v$source_version"
if [ "${GITHUB_REF_TYPE:-}" = tag ] && [ "${GITHUB_REF_NAME:-}" != "$tag" ]; then
    echo "Release tag must match debian/changelog: expected $tag, found ${GITHUB_REF_NAME:-unset}" >&2
    exit 1
fi

scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
stage_args=()
for suite in bookworm trixie; do
    mkdir "$scratch/$suite"
    stage_args+=(--suite-dir "$suite=$scratch/$suite")
    package_version="$source_version$(debian_version_suffix "$suite" "$source_epoch")"
    for arch in amd64 arm64 armhf; do
        directory="$artifacts/onboard-cpp_${suite}_${arch}"
        stem="onboard-cpp_${package_version}_${arch}"
        builds=("$directory"/*.deb)
        buildinfo=("$directory"/*.buildinfo)
        if [ "${#builds[@]}" -ne 1 ] || [ "${#buildinfo[@]}" -ne 1 ] ||
            [ "${builds[0]:-}" != "$directory/$stem.deb" ] ||
            [ "${buildinfo[0]:-}" != "$directory/$stem.buildinfo" ]; then
            echo "Expected one package and .buildinfo for $suite/$arch ($stem)" >&2
            exit 1
        fi
        package=${builds[0]}
        if [ "$(dpkg-deb -f "$package" Architecture)" != "$arch" ] ||
            [ "$(dpkg-deb -f "$package" Version)" != "$package_version" ]; then
            echo "Package metadata disagrees with the build target $suite/$arch ($stem)" >&2
            exit 1
        fi
        checksum=$(sha256sum "$package")
        size=$(stat -c %s "$package")
        if ! grep -Fqx " ${checksum%% *} $size $stem.deb" "${buildinfo[0]}"; then
            echo "Package digest or size disagrees with the .buildinfo for $suite/$arch ($stem)" >&2
            exit 1
        fi
        cp "${builds[0]}" "$scratch/$suite/"
        stage_args+=(--asset "${buildinfo[0]}")
    done
done

python3 ci/debian_release.py stage \
    --repository "$repository" --tag "$tag" --source-commit "$source_commit" \
    --require-package onboard-cpp "${stage_args[@]}" --output "$output"
