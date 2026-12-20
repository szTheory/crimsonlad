#!/bin/sh
set -eu
export LC_ALL=C

[ "$#" -eq 3 ] || {
    printf '%s\n' 'usage: tools/check-workflows.sh PUBLIC_HISTORY RELEASE PLATFORMS' >&2
    exit 2
}
public=$1 release=$2 platforms=$3

refuse() { printf '%s\n' "$1" >&2; exit 1; }

# Fail closed: every input must be a readable, non-empty file, and the
# platforms graph must still name all four of its jobs.
for f in "$public" "$release" "$platforms"; do
    [ -f "$f" ] && [ -r "$f" ] && [ -s "$f" ] ||
        refuse "Could not read a workflow: $f"
done
for job in changed macos windows platforms; do
    grep -qx "  $job:" "$platforms" || refuse "platforms.yml has no $job job"
done

# The verified node24 action pins. A bump updates these in the same commit.
expected_checkout=3d3c42e5aac5ba805825da76410c181273ba90b1
expected_upload=cf430e030ddbb5b0abf93d22962f4752f3646cd9
expected_download=9000827ccba6bdab643e8b6fd33ac0654aef8333

# Extract one top-level job block by its 2-space key.
block() {
    awk -v job="$2" '
        $0 == "  " job ":" { inside = 1; next }
        inside && /^  [A-Za-z0-9_-]+:$/ { inside = 0 }
        inside { print }
    ' "$1"
}

# Flow-style needs: [a, b] -> one name per line, sorted.
needs_of() {
    block "$1" "$2" | awk '
        /^    needs:/ {
            line = $0
            sub(/^    needs:[[:space:]]*/, "", line)
            gsub(/[][, ]/, "\n", line)
            print line
        }
    ' | sed '/^$/d' | LC_ALL=C sort
}

if grep -q 'private-paths' "$public" "$release" "$platforms"; then
    refuse 'A workflow still names the old source-gate job'
fi
grep -qx '  source-gate:' "$public" || refuse 'The workflow has no source-gate job'
if ! block "$public" source-gate | grep -q 'tools/check.sh'; then
    refuse 'The source-gate job does not run the canonical gate'
fi
if ! block "$public" preview | grep -q "github.event_name == 'workflow_dispatch'"; then
    refuse 'The preview is no longer limited to a dispatch on main'
fi
if ! block "$public" preview | grep -q "github.ref == 'refs/heads/main'"; then
    refuse 'The preview is no longer limited to main'
fi
if block "$public" preview | grep -q '^    needs:'; then
    refuse 'The preview still waits on another job'
fi

want=$(printf '%s\n' preview source-gate | LC_ALL=C sort)
got=$(needs_of "$public" publish-preview)
[ "$got" = "$want" ] || refuse 'The upload job does not need both gates'

if ! block "$public" preview | grep -q 'name: crimsonlad-preview-staging'; then
    refuse 'The preview does not stage its verified archive'
fi
if block "$public" preview | grep -q 'name: crimsonlad-linux-x86_64'; then
    refuse 'The preview uploads the release artifact name'
fi
if ! block "$public" publish-preview | grep -q 'uses: actions/upload-artifact'; then
    refuse 'The upload job does not upload the artifact'
fi
if ! block "$public" publish-preview | grep -q 'name: crimsonlad-linux-x86_64'; then
    refuse 'The upload job does not upload the release artifact name'
fi
if ! block "$public" publish-preview | grep -q 'name: crimsonlad-preview-staging'; then
    refuse 'The upload job does not download the preview staging artifact'
fi

want=$(printf '%s\n' preview publish-preview source-gate | LC_ALL=C sort)
got=$(needs_of "$public" gate)
[ "$got" = "$want" ] || refuse 'The gate does not need every job'
if ! block "$public" gate | grep -q 'needs.source-gate.result'; then
    refuse 'The gate does not read the source-gate result'
fi
if ! block "$public" gate | grep -q 'needs.preview.result'; then
    refuse 'The gate does not read the preview result'
fi
if ! block "$public" gate | grep -q 'needs.publish-preview.result'; then
    refuse 'The gate does not read the upload result'
fi
# The gate must accept exactly the paired outcomes and must require the source
# gate to have succeeded. Assert the whole arm set rather than a substring, so
# an added accepting arm or a widened catch-all cannot slip through: the only
# arms may be the known pair and a catch-all that exits non-zero.
gate=$(block "$public" gate)
if ! printf '%s\n' "$gate" |
    grep -Eq '^[[:space:]]*\*\)[[:space:]]*exit 1[[:space:]]*;;[[:space:]]*$'; then
    refuse 'The gate accepts a result other than success:success or skipped:skipped'
fi
# Collect the whole case-arm lines, normalised and sorted. Any extra accepting
# arm changes the set; the exact catch-all is checked above.
arms=$(printf '%s\n' "$gate" |
    awk '/^[[:space:]]*[^[:space:]].*[)][[:space:]]*(;;|exit 1[[:space:]]*;;)[[:space:]]*$/ {
        sub(/^[[:space:]]*/, "")
        sub(/[[:space:]]*$/, "")
        print
    }' | LC_ALL=C sort)
want=$(printf '%s\n' 'success:success|skipped:skipped) ;;' '*) exit 1 ;;' |
    LC_ALL=C sort)
[ "$arms" = "$want" ] ||
    refuse 'The gate does not accept exactly success:success and skipped:skipped'
if ! printf '%s\n' "$gate" |
    sed 's/^[[:space:]]*//; s/[[:space:]]*$//' |
    grep -Fxq '[ "$SOURCE" = success ]'; then
    refuse 'The gate does not require the source gate to succeed'
fi

# The release must wait for the source gate and both platform jobs, call the
# reusable workflows that run them, and download the release-named artifact.
want=$(printf '%s\n' request linux platforms | LC_ALL=C sort)
got=$(needs_of "$release" publish)
[ "$got" = "$want" ] ||
    refuse 'The publish job does not need the source gate and both platform jobs'
if ! block "$release" linux | grep -qF 'uses: ./.github/workflows/public-history.yml'; then
    refuse 'The release does not run the Linux source gate'
fi
if ! block "$release" platforms | grep -qF 'uses: ./.github/workflows/platforms.yml'; then
    refuse 'The release does not run the platform jobs'
fi
if ! block "$release" publish | grep -qF 'name: crimsonlad-linux-x86_64'; then
    refuse 'The publish job does not download the release artifact'
fi

# Every non-local uses must be a full SHA with a version comment.
pin_failure=$(mktemp "${TMPDIR:-/tmp}/check-workflows.XXXXXX")
pin_expected_failure=$(mktemp "${TMPDIR:-/tmp}/check-workflows.XXXXXX")
trap 'rm -f -- "$pin_failure" "$pin_expected_failure"' EXIT
trap 'exit 1' HUP INT TERM
for file in "$public" "$release" "$platforms"; do
    awk '/^[[:space:]]*(- )?uses:/ { print }' "$file" |
    while IFS= read -r line; do
        ref=${line##*uses:}
        ref=${ref%%#*}
        ref=$(printf '%s' "$ref" | tr -d ' ')
        case $ref in
            ./*) continue ;;
        esac
        printf '%s\n' "$line" |
            grep -Eq 'uses: [^ ]+@[0-9a-f]{40} # v[0-9]' ||
            printf '%s\n' 'An action pin is not a full SHA with a version comment' \
                >>"$pin_failure"
    done
done
if [ -s "$pin_failure" ]; then
    cat "$pin_failure" >&2
    exit 1
fi

# Every non-local uses must name one of the three expected actions at its
# verified node24 SHA; an older full SHA or an unknown action is refused.
for file in "$public" "$release" "$platforms"; do
    awk '/^[[:space:]]*(- )?uses:/ { print }' "$file" |
    while IFS= read -r line; do
        ref=${line##*uses:}
        ref=${ref%%#*}
        ref=$(printf '%s' "$ref" | tr -d ' ')
        case $ref in
            ./*) continue ;;
        esac
        action=${ref%@*}
        sha=${ref##*@}
        case $action in
            actions/checkout) want=$expected_checkout ;;
            actions/upload-artifact) want=$expected_upload ;;
            actions/download-artifact) want=$expected_download ;;
            *) want='' ;;
        esac
        if [ -z "$want" ] || [ "$sha" != "$want" ]; then
            printf '%s\n' 'An action pin is not the expected SHA' \
                >>"$pin_expected_failure"
        fi
    done
done
if [ -s "$pin_expected_failure" ]; then
    cat "$pin_expected_failure" >&2
    exit 1
fi

# The publish job must check out the notes before it downloads the artifact.
checkout_line=$(block "$release" publish | grep -n 'uses: actions/checkout' |
    head -n 1 | cut -d: -f1)
download_line=$(block "$release" publish | grep -n 'uses: actions/download-artifact' |
    head -n 1 | cut -d: -f1)
[ -n "$checkout_line" ] || refuse 'The publish job does not check out the notes source'
[ -n "$download_line" ] || refuse 'The publish job does not download the artifact'
[ "$checkout_line" -lt "$download_line" ] ||
    refuse 'The publish job checks out after it downloads the artifact'

grep -qF 'tools/check-release-notes.sh src/libretro.c RELEASE-NOTES.md' "$release" ||
    refuse 'The publish job does not check the release notes'
grep -qF -- '--notes-file "$GITHUB_WORKSPACE/RELEASE-NOTES.md"' "$release" ||
    refuse 'The release does not pass the tracked notes file'
if grep -qF -- 'Linux x86-64 preview. See README.md in the archive.' "$release"; then
    refuse 'The release still holds the inline placeholder body'
fi

printf '%s\n' 'Workflow graph checks passed'
