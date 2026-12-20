#!/bin/sh
set -eu
export LC_ALL=C

# The hosted qualification record is authored locally after the authorized push
# and dispatch. It is untrusted input: every required field is read from the
# frontmatter with a one-match-or-refuse helper, and each run section is
# cross-checked against the frontmatter so a green push cannot be read as
# release evidence.
[ "$#" -eq 1 ] || {
    printf '%s\n' 'usage: tools/check-qualification-record.sh RECORD' >&2
    exit 2
}
record=$1

refuse() { printf '%s\n' "$1" >&2; exit 1; }

[ -f "$record" ] && [ -r "$record" ] || {
    printf '%s\n' 'Could not read the qualification record' >&2
    exit 2
}

# Extract one frontmatter field (the lines between the first two `---`
# delimiters), requiring exactly one non-empty value. A body line never
# satisfies a field.
field() {
    field_value=$(awk -v key="$1" '
        NR == 1 && $0 == "---" { frontmatter = 1; next }
        frontmatter && $0 == "---" { exit }
        frontmatter {
            prefix = key ":"
            if (index($0, prefix) == 1) {
                value = substr($0, length(prefix) + 1)
                sub(/^[ ]*/, "", value)
                print value
            }
        }
    ' "$record")
    field_count=$(printf '%s\n' "$field_value" | sed '/^$/d' | wc -l | tr -d ' ')
    [ "$field_count" -eq 1 ] || refuse "$2"
}

field revision 'The qualification record has no revision'
revision=$field_value
printf '%s\n' "$revision" | grep -Eq '^[0-9a-f]{40}$' ||
    refuse 'The qualification record revision is not a full SHA'
field authorized_by 'The qualification record has no authorization'
authorized_by=$field_value
field authorized_at 'The qualification record has no authorization date'
authorized_at=$field_value
field published 'The qualification record does not state that v0.2.1 was not published'
[ "$field_value" = false ] ||
    refuse 'The qualification record does not state that v0.2.1 was not published'
grep -qF -- 'v0.2.1 was not published' "$record" ||
    refuse 'The qualification record does not state that v0.2.1 was not published'
field archive_sha256 'The qualification record has no archive digest'
archive_sha256=$field_value
printf '%s\n' "$archive_sha256" | grep -Eq '^[0-9a-f]{64}$' ||
    refuse 'The qualification record archive digest is not a SHA-256'
field retroarch_version 'The qualification record has no RetroArch version'
retroarch_version=$field_value
field push_run_id 'The qualification record has no push run'
push_run_id=$field_value
field dispatch_run_id 'The qualification record has no dispatch run'
dispatch_run_id=$field_value
printf '%s\n' "$push_run_id" | grep -Eq '^[0-9]+$' ||
    refuse 'The qualification record push run ID is not a number'
printf '%s\n' "$dispatch_run_id" | grep -Eq '^[0-9]+$' ||
    refuse 'The qualification record dispatch run ID is not a number'
[ "$push_run_id" != "$dispatch_run_id" ] ||
    refuse 'The qualification record conflates the push and dispatch runs'

# Print the body between a line exactly "## TITLE" and the next "## " heading.
section() {
    awk -v want="$1" '
        $0 == "## " want { inside = 1; next }
        inside && /^## / { inside = 0 }
        inside { print }
    ' "$record"
}

push=$(section 'Push run')
[ -n "$push" ] || refuse 'The qualification record has no push run'
dispatch=$(section 'Dispatch run')
[ -n "$dispatch" ] || refuse 'The qualification record has no dispatch run'

push_section_id=$(printf '%s\n' "$push" | sed -n 's/^- Run ID: *//p')
[ "$push_section_id" = "$push_run_id" ] ||
    refuse 'The qualification record conflates the push and dispatch runs'
dispatch_section_id=$(printf '%s\n' "$dispatch" | sed -n 's/^- Run ID: *//p')
[ "$dispatch_section_id" = "$dispatch_run_id" ] ||
    refuse 'The qualification record conflates the push and dispatch runs'

printf '%s\n' "$push" | grep -Eq '^- Event: push([[:space:]]|$)' ||
    refuse 'The push run does not name the push event'
printf '%s\n' "$dispatch" | grep -Eq '^- Event: workflow_dispatch([[:space:]]|$)' ||
    refuse 'The dispatch run does not name the dispatch event'
printf '%s\n' "$push" | grep -Eq '^- Preview: skipped([[:space:]]|$)' ||
    refuse 'The push run claims the preview ran'
printf '%s\n' "$dispatch" | grep -Eq '^- Preview: ran([[:space:]]|$)' ||
    refuse 'The dispatch run claims the preview was skipped'

push_revision=$(printf '%s\n' "$push" | sed -n 's/^- Revision: *//p')
[ "$push_revision" = "$revision" ] ||
    refuse 'The push run does not name the record revision'
dispatch_revision=$(printf '%s\n' "$dispatch" | sed -n 's/^- Revision: *//p')
[ "$dispatch_revision" = "$revision" ] ||
    refuse 'The dispatch run does not name the record revision'

# The dispatch section carries the release evidence, so its archive digest and
# RetroArch version must match the frontmatter exactly. An absent or
# contradictory line is an incomplete record.
dispatch_digest=$(printf '%s\n' "$dispatch" | sed -n 's/^- Archive SHA-256: *//p')
[ "$dispatch_digest" = "$archive_sha256" ] ||
    refuse 'The dispatch run does not name the record archive digest'
dispatch_version=$(printf '%s\n' "$dispatch" | sed -n 's/^- RetroArch version: *//p')
[ "$dispatch_version" = "$retroarch_version" ] ||
    refuse 'The dispatch run does not name the record RetroArch version'

# A failed or cancelled job is not qualification evidence. The accepted
# conclusion set is exactly success or skipped, and the rows that carry the
# evidence must be successful in the section that should own them.
if printf '%s\n' "$push" |
    grep -Eq '^\| [^|]+ \| (failure|cancelled) \|'; then
    refuse 'The push run records a failed or cancelled job'
fi
if printf '%s\n' "$dispatch" |
    grep -Eq '^\| [^|]+ \| (failure|cancelled) \|'; then
    refuse 'The dispatch run records a failed or cancelled job'
fi
printf '%s\n' "$push" |
    grep -Eq '^\| [^|]+ \| (success|skipped) \|' ||
    refuse 'The push run has no per-job conclusions'
printf '%s\n' "$dispatch" |
    grep -Eq '^\| [^|]+ \| (success|skipped) \|' ||
    refuse 'The dispatch run has no per-job conclusions'
printf '%s\n' "$push" |
    grep -Eq '^\| source-gate \| success \|' ||
    refuse 'The push run did not record a successful source gate'
printf '%s\n' "$dispatch" |
    grep -Eq '^\| source-gate \| success \|' ||
    refuse 'The dispatch run did not record a successful source gate'
printf '%s\n' "$dispatch" |
    grep -Eq '^\| Installed Linux x86-64 preview \| success \|' ||
    refuse 'The dispatch run did not record a successful installed preview'

printf '%s\n' 'Qualification record passed'
