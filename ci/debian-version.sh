#!/bin/bash
# Shared version suffix for the Debian build and release staging jobs.

debian_suite_revision() {
    case "$1" in
        bookworm) printf '%s\n' deb12u1 ;;
        trixie) printf '%s\n' deb13u1 ;;
        *) echo "Unsupported Debian suite: $1" >&2; return 1 ;;
    esac
}

debian_version_suffix() {
    local revision timestamp
    if [[ ! "$2" =~ ^[0-9]+$ ]]; then
        echo "Expected the source commit's Unix timestamp for official Debian builds" >&2
        return 1
    fi
    revision=$(debian_suite_revision "$1") || return
    timestamp=$(date -u -d "@$2" +%Y%m%d%H%M) || return
    printf '+%s+%s\n' "$revision" "$timestamp"
}
