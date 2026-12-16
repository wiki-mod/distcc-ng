#!/usr/bin/env bash
set -euo pipefail

if (( $# != 4 )); then
  printf '%s\n' 'Usage: rollover-release-changelog.sh VERSION DATE TAGGED LIVE' >&2
  exit 1
fi

version=$1
release_date=$2
tagged=$3
live=$4
if [[ ! $version =~ ^[0-9]+\.[0-9]+\.[0-9]+-NG$ ||
      ! $release_date =~ ^[0-9]{4}-[0-9]{2}-[0-9]{2}$ ||
      $(date -u -d "$release_date" +%F) != "$release_date" ]]; then
  printf '%s\n' 'Invalid release version or publication date' >&2
  exit 1
fi

# What: Require a terminating LF in each changelog.
# Why: Awk re-emits complete lines without changing bytes.
# From: #460
for file in "$tagged" "$live"; do
  last=$(tail -c 1 -- "$file" | od -An -tx1 | tr -d '[:space:]')
  if [[ $last != 0a ]]; then
    printf '%s\n' 'Changelog is empty or lacks a final LF' >&2
    exit 1
  fi
done

# What: Stage a replacement alongside the live changelog.
# Why: Drift and conflicting retries must leave it intact.
# From: #460
tmp=$(mktemp -- "${live}.rollover.XXXXXX")
trap 'rm -f -- "$tmp"' EXIT

LC_ALL=C awk -v version="$version" -v stamp="$release_date" '
# What: Reject an invalid rollover with a diagnostic.
# Why: A partial release must not consume current notes.
# From: #460
function fail(message) {
  print message > "/dev/stderr"
  exit 1
}
# What: Read the bytes between two section headings.
# Why: The tag owns the exact released Markdown.
# From: #460
function body(lines, file_number, start, end,    result, i) {
  for (i = start + 1; i < end; i++) result = result lines[file_number,i] "\n"
  return result
}
# What: Recognize unambiguous top-level H2 headings.
# Why: Non-heading markup must not hide note drift.
# From: #460
function is_heading(n, line,    token, tail) {
  if (fence[n] != "") {
    if (match(line, /^ ? ? ?(~~~+|```+)/)) {
      token = substr(line, 1, RLENGTH)
      tail = substr(line, RLENGTH + 1)
      sub(/^ +/, "", token)
      if (substr(token, 1, 1) == substr(fence[n], 1, 1) &&
          length(token) >= length(fence[n]) && tail ~ /^[ \t]*$/)
        fence[n] = ""
    }
    return 0
  }

  if (match(line, /^(~~~+|```+)/)) {
    token = substr(line, 1, RLENGTH)
    tail = substr(line, RLENGTH + 1)
    if (substr(token, 1, 1) == "`" && index(tail, "`"))
      ambiguous[n] = 1
    else
      fence[n] = token
    return 0
  }

  if (line ~ /^[ \t]+(~~~+|```+|##([ \t]|$))/ ||
      line ~ /^[ \t]*(-+|=+)[ \t]*$/ ||
      (line ~ /^[ \t]*</ && line !~ /^[ \t]*<!--[^<]*-->[ \t]*$/) ||
      (first[n] && line ~ /^#([ \t]|$)/)) {
    ambiguous[n] = 1
    return 0
  }
  if (line !~ /^##([ \t]|$)/) return 0
  if (line != "## [Unreleased]" &&
      line !~ /^## \[[0-9]+(\.[0-9]+)+-NG\] - [0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]$/) {
    ambiguous[n] = 1
    return 0
  }
  return 1
}
FNR == 1 { file++ }
{
  lines[file,FNR] = $0
  if (!is_heading(file, $0)) next
  if (!first[file]) first[file] = FNR
  if (unreleased[file] && !after[file]) after[file] = FNR
  if (dated[file] && !after_dated[file]) after_dated[file] = FNR
  if ($0 == "## [Unreleased]") {
    unreleased[file] = FNR
    unreleased_count[file]++
  }
  if (index($0, "## [" version "]") == 1) {
    dated[file] = FNR
    dated_count[file]++
  }
}
END {
  if (fence[1] != "" || fence[2] != "")
    fail("Unclosed Markdown code fence")
  if (ambiguous[1] || ambiguous[2])
    fail("Unsupported or ambiguous Markdown section syntax")
  if (file != 2 || unreleased_count[1] != 1 || unreleased_count[2] != 1 ||
      first[1] != unreleased[1] || first[2] != unreleased[2] ||
      !after[1] || !after[2] || dated_count[1] || dated_count[2] > 1)
    fail("Missing or ambiguous changelog section")
  released = body(lines, 1, unreleased[1], after[1])
  current = body(lines, 2, unreleased[2], after[2])
  if (released !~ /[^[:space:]]/) fail("Tagged Unreleased section is empty")
  heading = "## [" version "] - " stamp
  if (dated_count[2]) {
    target = dated[2]
    end = after_dated[2] ? after_dated[2] : FNR + 1
    if (lines[2,target] != heading || body(lines, 2, target, end) != released ||
        index(current, released))
      fail("Existing release section conflicts with tagged notes")
    for (i = 1; i <= FNR; i++) print lines[2,i]
    exit 0
  }
  if (current != released) fail("Unreleased changed since tag; no notes moved")
  for (i = 1; i <= FNR; i++) {
    print lines[2,i]
    if (i == unreleased[2]) {
      print ""
      print heading
    }
  }
}' "$tagged" "$live" > "$tmp"

if cmp -s -- "$live" "$tmp"; then
  exit 0
else
  cmp_status=$?
  if (( cmp_status != 1 )); then
    printf '%s\n' 'Changelog comparison failed' >&2
    exit "$cmp_status"
  fi
fi
chmod --reference="$live" -- "$tmp"
mv -- "$tmp" "$live"
