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
# platforms graph must still name all of its jobs.
for f in "$public" "$release" "$platforms"; do
    [ -f "$f" ] && [ -r "$f" ] && [ -s "$f" ] ||
        refuse "Could not read a workflow: $f"
done
for job in changed macos ruleset windows platforms; do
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

want=$(printf '%s\n' preview publish-preview pr-title source-gate | LC_ALL=C sort)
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
if ! block "$public" gate | grep -q 'needs.pr-title.result'; then
    refuse 'The gate does not read the pr-title result'
fi
if ! block "$public" gate | grep -qF 'EVENT: ${{ github.event_name }}'; then
    refuse 'The gate does not read the event name'
fi
if ! block "$public" gate | grep -qxF '    if: always()'; then
    refuse 'The gate does not always run'
fi
if block "$public" gate | grep -q '^    name:'; then
    refuse 'The gate job has a name, which changes the required context'
fi
# The gate must accept exactly the event-aware outcomes and must require the
# source gate to have succeeded. Assert the whole arm set rather than a
# substring, so an added accepting arm or a widened catch-all cannot slip
# through: the only arms may be the event-aware set and a catch-all that exits
# non-zero.
gate=$(block "$public" gate)
if ! printf '%s\n' "$gate" |
    grep -Eq '^[[:space:]]*\*\)[[:space:]]*exit 1[[:space:]]*;;[[:space:]]*$'; then
    refuse 'The gate accepts a result other than the event-aware outcomes'
fi
# Collect the whole case-arm lines, normalised and sorted. Any extra accepting
# arm changes the set; the exact catch-all is checked above.
arms=$(printf '%s\n' "$gate" |
    awk '/^[[:space:]]*[^[:space:]].*[)][[:space:]]*(;;|exit 1[[:space:]]*;;)[[:space:]]*$/ {
        sub(/^[[:space:]]*/, "")
        sub(/[[:space:]]*$/, "")
        print
    }' | LC_ALL=C sort)
want=$(printf '%s\n' \
    'pull_request:skipped:skipped:success) ;;' \
    'push:skipped:skipped:skipped) ;;' \
    'workflow_dispatch:success:success:skipped) ;;' \
    'workflow_dispatch:skipped:skipped:skipped) ;;' \
    '*) exit 1 ;;' | LC_ALL=C sort)
[ "$arms" = "$want" ] ||
    refuse 'The gate does not accept exactly the event-aware outcomes'
if ! printf '%s\n' "$gate" |
    sed 's/^[[:space:]]*//; s/[[:space:]]*$//' |
    grep -Fxq '[ "$SOURCE" = success ]'; then
    refuse 'The gate does not require the source gate to succeed'
fi

# The pull_request trigger must re-run on a title edit and must carry no
# filter that could leave the required gate pending.
trigger=$(block "$public" pull_request)
if printf '%s\n' "$trigger" | grep -q '^    branches:'; then
    refuse 'The pull_request trigger has a branches filter'
fi
if ! printf '%s\n' "$trigger" |
    grep -qxF '    types: [opened, synchronize, reopened, edited]'; then
    refuse 'The pull_request trigger does not include edited'
fi
for workflow in "$public" "$release" "$platforms"; do
    if grep -Eq '^[[:space:]]*paths(-ignore)?:' "$workflow"; then
        refuse 'The workflow has a paths filter'
    fi
done

# The title job must run only on pull_request, check out nothing, hold no token
# and read the title only through its environment.
grep -qx '  pr-title:' "$public" || refuse 'The workflow has no pr-title job'
if block "$public" pr-title | grep -q '^    name:'; then
    refuse 'The pr-title job has a name, which changes the check context'
fi
if ! block "$public" pr-title |
    grep -qxF "    if: github.event_name == 'pull_request'"; then
    refuse 'The pr-title job does not run only on pull_request'
fi
if ! block "$public" pr-title | grep -qxF '    permissions: {}'; then
    refuse 'The pr-title job does not run with read-only permissions'
fi
if block "$public" pr-title | grep -q 'uses: actions/checkout'; then
    refuse 'The pr-title job checks out code'
fi
title_reads=$(grep -c 'github.event.pull_request.title' "$public" || true)
if [ "$title_reads" -ne 1 ] ||
    ! grep -qxF '          TITLE: ${{ github.event.pull_request.title }}' "$public"; then
    refuse 'The pr-title job reads the title outside its environment'
fi
if ! block "$public" pr-title | grep -q 'wc -l'; then
    refuse 'The pr-title job does not refuse a multi-line title'
fi
# Exactly one grammar pattern, exercised against the authored fixture table.
pattern_count=$(block "$public" pr-title |
    grep -c "^[[:space:]]*pattern='.*'\$" || true)
[ "$pattern_count" -eq 1 ] ||
    refuse 'The pr-title job does not have exactly one grammar pattern'
title_pattern=$(block "$public" pr-title |
    sed -n "s/^[[:space:]]*pattern='\(.*\)'\$/\1/p")
title_pass() {
    printf '%s\n' "$1" | LC_ALL=C grep -Eq "$title_pattern" ||
        refuse "The pr-title pattern refused a conforming title: $1"
}
title_refuse() {
    if printf '%s\n' "$1" | LC_ALL=C grep -Eq "$title_pattern"; then
        refuse "The pr-title pattern accepted a non-conforming title: $1"
    fi
}
title_pass 'feat: add the thing'
title_pass 'fix(core): correct the thing'
title_pass 'feat(ui)!: break the thing'
title_pass 'chore(deps): bump actions/checkout from 1 to 2'
title_pass 'chore(deps-dev): bump the dev dependency'
title_pass 'revert: undo the thing'
title_pass 'refactor(machine/cpu): split the decoder'
title_refuse 'Add the thing'
title_refuse 'Feat: add the thing'
title_refuse 'feat:add the thing'
title_refuse 'feat: '
title_refuse 'feat:'
title_refuse 'feat(): empty scope'
title_refuse 'feat(scope with space): x'
title_refuse 'feat : x'
title_refuse 'feat:  x'
title_refuse 'Merge pull request #1 from x'
title_refuse 'Revert "feat: x"'
title_refuse 'build/ci: x'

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

# The ruleset drift job runs only for this workflow's own schedule or dispatch,
# never during a release call, checks out the ruleset with no credentials,
# narrows its permissions, and runs the live comparison. The rollup requires it
# when it runs and accepts its skip when a caller invokes this workflow.
ruleset_job=$(block "$platforms" ruleset)
if ! printf '%s\n' "$ruleset_job" |
    grep -qxF "    if: github.workflow == 'Platforms'"; then
    refuse 'The ruleset job does not run only for the Platforms workflow'
fi
if ! printf '%s\n' "$ruleset_job" | grep -q 'uses: actions/checkout' ||
    ! printf '%s\n' "$ruleset_job" |
        grep -qxF '          persist-credentials: false'; then
    refuse 'The ruleset job does not check out the ruleset'
fi
if ! printf '%s\n' "$ruleset_job" | grep -qxF '    permissions:' ||
    ! printf '%s\n' "$ruleset_job" | grep -qxF '      contents: read'; then
    refuse 'The ruleset job does not narrow its permissions'
fi
if ! printf '%s\n' "$ruleset_job" | grep -qxF \
    '      - run: tools/check-ruleset.sh --live "$GITHUB_REPOSITORY" .github/rulesets/main.json'; then
    refuse 'The ruleset job does not run the live comparison'
fi
if ! needs_of "$platforms" platforms | grep -qx 'ruleset'; then
    refuse 'The platforms rollup does not require the ruleset job'
fi
platforms_rollup=$(block "$platforms" platforms)
if ! printf '%s\n' "$platforms_rollup" |
    grep -qxF '          RULESET: ${{ needs.ruleset.result }}'; then
    refuse 'The platforms rollup does not read the ruleset result'
fi
if ! printf '%s\n' "$platforms_rollup" |
    grep -qxF '          [ "$WORKFLOW" != Platforms ] || [ "$RULESET" = success ]'; then
    refuse 'The platforms rollup does not require the drift job on a direct run'
fi
if grep -q '^  pull_request:' "$platforms"; then
    refuse 'platforms.yml runs on pull_request'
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
