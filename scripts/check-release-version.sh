#!/bin/sh
set -eu

# What: Stop on an invalid release state.
# Why: Failed checks cannot authorize a version stamp.
fail() {
    printf 'error: %s\n' "$*" >&2
    exit 1
}

case "$#:${1-}" in
    1:v*)
        prepare=no
        version="${1#v}"
        ;;
    2:--prepare)
        prepare=yes
        case "$2" in
            release/*) version="${2#release/}" ;;
            *) fail "expected release/X.Y.Z-NG, got '$2'" ;;
        esac
        ;;
    *)
        printf 'usage: %s vX.Y.Z-NG\n       %s --prepare release/X.Y.Z-NG\n' "$0" "$0" >&2
        exit 2
        ;;
esac

case "$version" in
    ''|*[!0-9.NG-]*) fail "invalid release version '$version'" ;;
esac
if ! printf '%s\n' "$version" | LC_ALL=C grep -Exq '(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)-NG'; then
    fail "expected X.Y.Z-NG, got '$version'"
fi

script_dir="$(dirname "$0")"
cd "$script_dir/.."
branch_ref="refs/heads/release/$version"
tag_ref="refs/tags/v$version"
branch="$(git symbolic-ref --quiet HEAD)" || fail "check out release/$version"
[ "$branch" = "$branch_ref" ] || fail "check out release/$version (found '$branch')"

local_tags="$(git for-each-ref --format='%(refname)' "$tag_ref")"
[ -z "$local_tags" ] || fail "local tag v$version already exists"

# What: Resolve the release branch and tag from origin.
# Why: A missing ref differs from an unreachable origin.
if refs="$(git ls-remote --exit-code --refs origin "$branch_ref" "$tag_ref")"; then
    [ "$prepare" = no ] || fail "release branch or tag already exists on origin: $refs"
    head="$(git rev-parse --verify HEAD)"
    expected="$(printf '%s\t%s' "$head" "$branch_ref")"
    [ "$refs" = "$expected" ] || fail "origin does not match the candidate or already has tag v$version: $refs"
else
    [ "$?" -eq 2 ] || fail "cannot read release refs from origin"
    [ "$prepare" = yes ] || fail "candidate branch release/$version does not exist on origin"
fi

# What: Extract the one canonical AC_INIT version.
# Why: Duplicate declarations must not pass as one value.
# From: #412
if [ ! -f configure.ac ] || [ -L configure.ac ]; then
    fail "expected a regular configure.ac"
fi
ac_init='^(AC_INIT\(\[distcc-ng\],\[)([^]]*)(\],.*)$'
stamp="$(LC_ALL=C sed -nE "s/$ac_init/\2:/p" configure.ac)"
case "$stamp" in
    *:) configured_version="${stamp%:}" ;;
    *) fail "cannot read the distcc-ng AC_INIT version from configure.ac" ;;
esac
case "$configured_version" in
    ''|*[!0-9A-Za-z.+_-]*) fail "expected one AC_INIT version in configure.ac" ;;
esac

if [ "$prepare" = yes ] && [ "$configured_version" != "$version" ]; then
    status="$(git status --porcelain)"
    [ -z "$status" ] || fail "release preparation requires a clean worktree"
    tmp="$(mktemp .configure.ac.XXXXXX)"
    trap 'rm -f "$tmp"' 0
    trap 'exit 1' HUP INT TERM
    cp -p configure.ac "$tmp"
    LC_ALL=C sed -E "s/$ac_init/\1$version\3/" configure.ac > "$tmp"
    mv "$tmp" configure.ac
    printf 'Prepared configure.ac for release/%s.\n' "$version"
elif [ "$prepare" = yes ]; then
    printf 'configure.ac already matches release/%s.\n' "$version"
else
    git diff --quiet HEAD -- configure.ac || fail "configure.ac differs from candidate HEAD"
    [ "$configured_version" = "$version" ] || fail "configure.ac is '$configured_version', expected '$version'"
    printf 'Candidate %s matches v%s; the tag does not exist.\n' "$head" "$version"
fi
