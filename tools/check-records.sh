#!/bin/sh
set -eu
export LC_ALL=C

# The v0.13 archive and its requirements live in the ignored planning tree, so
# this check runs locally and skips explicitly in a hosted checkout. It refuses
# a phase without a non-draft validation record and a summary whose requirement
# IDs do not equal the traceability's Complete rows for that phase.
[ "$#" -eq 2 ] || {
    printf '%s\n' 'usage: tools/check-records.sh ARCHIVE REQUIREMENTS' >&2
    exit 2
}
archive=$1
requirements=$2

refuse() { printf '%s\n' "$1" >&2; exit 1; }

[ -d "$archive" ] || {
    printf '%s\n' "Could not read the v0.13 archive: $archive" >&2
    exit 2
}
[ -f "$requirements" ] && [ -r "$requirements" ] || {
    printf '%s\n' 'Could not read the v0.13 requirements' >&2
    exit 2
}

# All known IDs, and the IDs the traceability marks Complete for one phase.
# The table is fixed three-column markdown between "## Traceability" and the
# next "## " heading; each field is trimmed before comparison.
valid=$(awk -F'|' '
    /^## Traceability/ { inside = 1; next }
    inside && /^## / { inside = 0 }
    inside && /^\|/ {
        id = $2
        gsub(/^[[:space:]]+|[[:space:]]+$/, "", id)
        if (id ~ /^[A-Z][A-Z0-9]*-[0-9]+$/) print id
    }
' "$requirements" | LC_ALL=C sort -u)
[ -n "$valid" ] || {
    printf '%s\n' 'Could not read the v0.13 requirements' >&2
    exit 2
}

# A Complete row whose ID does not match the requirement format is a malformed
# traceability, not something a summary could satisfy. Refuse it by name so the
# record never becomes unsatisfiable.
malformed=$(awk -F'|' '
    /^## Traceability/ { inside = 1; next }
    inside && /^## / { inside = 0 }
    inside && /^\|/ {
        id = $2; s = $4
        gsub(/^[[:space:]]+|[[:space:]]+$/, "", id)
        gsub(/^[[:space:]]+|[[:space:]]+$/, "", s)
        if (s == "Complete" && id !~ /^[A-Z][A-Z0-9]*-[0-9]+$/) print id
    }
' "$requirements")
[ -z "$malformed" ] ||
    refuse "The v0.13 traceability has a malformed Complete requirement: $malformed"

expected_for() {
    awk -F'|' -v phase="Phase $1" '
        /^## Traceability/ { inside = 1; next }
        inside && /^## / { inside = 0 }
        inside && /^\|/ {
            id = $2; p = $3; s = $4
            gsub(/^[[:space:]]+|[[:space:]]+$/, "", id)
            gsub(/^[[:space:]]+|[[:space:]]+$/, "", p)
            gsub(/^[[:space:]]+|[[:space:]]+$/, "", s)
            if (id ~ /^[A-Z][A-Z0-9]*-[0-9]+$/ && p == phase && s == "Complete") print id
        }
    ' "$requirements" | LC_ALL=C sort
}

check_phase() {
    number=$1
    directory=$2
    validation="$archive/$directory/$number-VALIDATION.md"
    summary="$archive/$directory/$number-SUMMARY.md"

    [ -f "$validation" ] || refuse "Phase $number has no validation record"
    [ -f "$summary" ] || refuse "Phase $number has no summary"

    status=$(sed -n 's/^status: *//p' "$validation")
    status_count=$(printf '%s\n' "$status" | sed '/^$/d' | wc -l | tr -d ' ')
    [ "$status_count" -eq 1 ] || refuse "Phase $number validation record has no status"
    [ "$status" != draft ] || refuse "Phase $number validation record is a draft"
    [ "$status" = validated ] || refuse "Phase $number validation record is not validated"

    line=$(sed -n 's/^requirements-completed: *\[\(.*\)\]$/\1/p' "$summary")
    line_count=$(printf '%s\n' "$line" | sed '/^$/d' | wc -l | tr -d ' ')
    [ "$line_count" -eq 1 ] || refuse "Phase $number summary has no requirement IDs"
    [ -n "$line" ] || refuse "Phase $number summary has no requirement IDs"

    ids=$(printf '%s\n' "$line" | tr ',' '\n' |
        sed 's/^[[:space:]]*//; s/[[:space:]]*$//' | sed '/^$/d' | LC_ALL=C sort)
    expected=$(expected_for "$number")

    # An unknown ID or a known-but-not-complete ID is refused by name, then a
    # Complete ID the summary omits is refused. IDs compare as exact tokens.
    # Disable pathname expansion so a `*` or `?` in record content is compared
    # literally instead of expanding to a host path.
    set -f
    for id in $ids; do
        if ! printf '%s\n' "$valid" | grep -qxF -- "$id"; then
            refuse "Phase $number summary names an unknown requirement: $id"
        fi
        if ! printf '%s\n' "$expected" | grep -qxF -- "$id"; then
            refuse "Phase $number summary lists $id, which the traceability does not mark complete for Phase $number"
        fi
    done
    for id in $expected; do
        if ! printf '%s\n' "$ids" | grep -qxF -- "$id"; then
            refuse "Phase $number summary does not list $id"
        fi
    done
    set +f
}

check_phase 19 19-es-de-route-and-archive
check_phase 20 20-built-in-deck-controls-and-quit
check_phase 21 21-deck-qualification-and-release

printf '%s\n' 'v0.13 records passed'
