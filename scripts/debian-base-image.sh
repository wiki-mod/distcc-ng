#!/bin/sh
set -eu

# What: Print the Debian base image for docker builds.
# Why: docker/base/Dockerfile is its only owner.
file="$(dirname "$0")/../docker/base/Dockerfile"
image="$(sed -nE 's/^FROM (debian:[a-z0-9.-]+@sha256:[0-9a-f]{64})$/\1/p' "$file")"

case "$image" in
    '' | *[[:space:]]*)
        printf 'error: expected one pinned Debian image in %s\n' "$file" >&2
        exit 1
        ;;
esac
printf '%s\n' "$image"
