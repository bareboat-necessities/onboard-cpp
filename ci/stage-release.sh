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
        expected_count=1
        if [ "$arch" = amd64 ]; then
            expected_count=2
        fi
        package="$directory/$stem.deb"
        if [ "${#builds[@]}" -ne "$expected_count" ] || [ "${#buildinfo[@]}" -ne 1 ] ||
            [ ! -f "$package" ] ||
            [ "${buildinfo[0]:-}" != "$directory/$stem.buildinfo" ]; then
            echo "Unexpected package or .buildinfo filenames for $suite/$arch ($stem)" >&2
            exit 1
        fi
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
        cp "$package" "$scratch/$suite/"
        stage_args+=(--asset "${buildinfo[0]}")
        if [ "$arch" = amd64 ]; then
            source_package="$directory/onboard-cpp-src_${package_version}_all.deb"
            if [ "$(dpkg-deb -f "$source_package" Package)" != onboard-cpp-src ] ||
                [ "$(dpkg-deb -f "$source_package" Architecture)" != all ] ||
                [ "$(dpkg-deb -f "$source_package" Version)" != "$package_version" ]; then
                echo "Source package metadata disagrees with the $suite build target" >&2
                exit 1
            fi
            source_payload="$scratch/source-$suite"
            dpkg-deb -x "$source_package" "$source_payload"
            for extension in dsc tar.xz; do
                stage_args+=(--asset "$source_payload/usr/src/onboard-cpp/onboard-cpp_${package_version}.$extension")
            done
            cp "$source_package" "$scratch/$suite/"
        fi
    done
done

python3 ci/debian_release.py stage \
    --repository "$repository" --tag "$tag" --source-commit "$source_commit" \
    --require-package onboard-cpp --require-package onboard-cpp-src \
    "${stage_args[@]}" --output "$output"
