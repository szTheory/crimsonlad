#!/bin/sh
set -eu
export LC_ALL=C

usage() {
    printf '%s\n' 'usage: tools/check-ruleset.sh --static RULESET | --project RULESET | --compare PROJECTION RULESET | --live OWNER/REPO RULESET' >&2
    exit 2
}

case "${1:-}" in
    --static) [ "$#" -eq 2 ] || usage; mode=static; ruleset=$2 ;;
    --project) [ "$#" -eq 2 ] || usage; mode=project; ruleset=$2 ;;
    --compare) [ "$#" -eq 3 ] || usage; mode=compare; live_projection=$2; ruleset=$3 ;;
    --live) [ "$#" -eq 3 ] || usage; mode=live; slug=$2; ruleset=$3 ;;
    *) usage ;;
esac

# The checked-in ruleset is untrusted input. A missing, unreadable or empty
# file, unbalanced braces or brackets, or a duplicated asserted key fails
# closed before any projection runs.
load_ruleset() {
    file=$1
    [ -f "$file" ] && [ -r "$file" ] && [ -s "$file" ] || {
        printf '%s\n' 'Could not read the ruleset' >&2
        exit 2
    }
    open_braces=$(tr -cd '{' <"$file" | wc -c | tr -d ' ')
    close_braces=$(tr -cd '}' <"$file" | wc -c | tr -d ' ')
    open_brackets=$(tr -cd '[' <"$file" | wc -c | tr -d ' ')
    close_brackets=$(tr -cd ']' <"$file" | wc -c | tr -d ' ')
    if [ "$open_braces" -ne "$close_braces" ] ||
        [ "$open_brackets" -ne "$close_brackets" ]; then
        printf '%s\n' 'The ruleset JSON is not balanced' >&2
        exit 2
    fi
    for key in name target enforcement include exclude bypass_actors \
        allowed_merge_methods dismiss_stale_reviews_on_push \
        require_code_owner_review require_extra_approval_for_unattributed_changes \
        require_last_push_approval required_approving_review_count \
        required_review_thread_resolution strict_required_status_checks_policy \
        context integration_id; do
        count=$(grep -c "^[[:space:]]*\"$key\":" "$file" || true)
        if [ "$count" -gt 1 ]; then
            printf '%s\n' "The ruleset has a duplicate key: $key" >&2
            exit 2
        fi
    done
}

# One quoted string value for a key, regardless of indentation.
scalar_string() {
    sed -n "s/^[[:space:]]*\"$2\": \"\([^\"]*\)\",\{0,1\}[[:space:]]*$/\1/p" "$1"
}

# One unquoted literal (boolean or number) value for a key.
scalar_literal() {
    sed -n "s/^[[:space:]]*\"$2\": \([a-z0-9][a-z0-9]*\),\{0,1\}[[:space:]]*$/\1/p" "$1"
}

# The string elements of a named array, one per line. An inline empty array
# contributes nothing.
array_values() {
    awk -v key="$2" '
        $0 ~ "^[[:space:]]*\"" key "\":[[:space:]]*\\[[[:space:]]*\\]" { next }
        $0 ~ "^[[:space:]]*\"" key "\":[[:space:]]*\\[" { inside = 1; next }
        inside && $0 ~ "^[[:space:]]*\\]" { inside = 0; next }
        inside && $0 ~ "^[[:space:]]*\"" {
            line = $0
            sub(/^[[:space:]]*"/, "", line)
            sub(/".*$/, "", line)
            print line
        }
    ' "$1"
}

join_values() {
    awk 'NR > 1 { printf "," } { printf "%s", $0 } END { printf "\n" }'
}

# The canonical key=value projection. Every asserted field is one line, so a
# changed value, an added rule or a non-empty bypass list changes the set.
project() {
    file=$1
    printf 'name=%s\n' "$(scalar_string "$file" name)"
    printf 'target=%s\n' "$(scalar_string "$file" target)"
    printf 'enforcement=%s\n' "$(scalar_string "$file" enforcement)"
    printf 'include=%s\n' "$(array_values "$file" include | join_values)"
    printf 'exclude=%s\n' "$(array_values "$file" exclude | join_values)"
    printf 'bypass_actors=%s\n' "$(grep -c '"actor_id"' "$file" || true)"
    printf 'pull_request.allowed_merge_methods=%s\n' \
        "$(array_values "$file" allowed_merge_methods | join_values)"
    printf 'pull_request.dismiss_stale_reviews_on_push=%s\n' \
        "$(scalar_literal "$file" dismiss_stale_reviews_on_push)"
    printf 'pull_request.require_code_owner_review=%s\n' \
        "$(scalar_literal "$file" require_code_owner_review)"
    printf 'pull_request.require_extra_approval_for_unattributed_changes=%s\n' \
        "$(scalar_literal "$file" require_extra_approval_for_unattributed_changes)"
    printf 'pull_request.require_last_push_approval=%s\n' \
        "$(scalar_literal "$file" require_last_push_approval)"
    printf 'pull_request.required_approving_review_count=%s\n' \
        "$(scalar_literal "$file" required_approving_review_count)"
    printf 'pull_request.required_review_thread_resolution=%s\n' \
        "$(scalar_literal "$file" required_review_thread_resolution)"
    printf 'required_status_checks.strict_required_status_checks_policy=%s\n' \
        "$(scalar_literal "$file" strict_required_status_checks_policy)"
    printf 'required_status_checks.context=%s\n' "$(scalar_string "$file" context)"
    printf 'required_status_checks.integration_id=%s\n' \
        "$(scalar_literal "$file" integration_id)"
    sed -n 's/^[[:space:]]*"type": "\([^"]*\)",\{0,1\}[[:space:]]*$/rule=\1/p' "$file"
}

# The exact shape the checked-in ruleset must carry. Sorted with LC_ALL=C.
expected_projection() {
    cat <<'RULESET_EOF'
bypass_actors=0
enforcement=disabled
exclude=
include=~DEFAULT_BRANCH
name=main
pull_request.allowed_merge_methods=squash
pull_request.dismiss_stale_reviews_on_push=true
pull_request.require_code_owner_review=false
pull_request.require_extra_approval_for_unattributed_changes=false
pull_request.require_last_push_approval=false
pull_request.required_approving_review_count=0
pull_request.required_review_thread_resolution=false
required_status_checks.context=gate
required_status_checks.integration_id=15368
required_status_checks.strict_required_status_checks_policy=false
rule=deletion
rule=non_fast_forward
rule=pull_request
rule=required_linear_history
rule=required_status_checks
target=branch
RULESET_EOF
}

# The key of the first differing projection line, preferring the expected line
# so a deleted rule reports "rule".
first_difference() {
    diff "$1" "$2" |
        awk '/^[<>] / { line = substr($0, 3); sub(/=.*/, "", line); print line; exit }'
}

compare_projections() {
    live=$1
    checked=$2
    [ -f "$live" ] && [ -r "$live" ] && [ -s "$live" ] || {
        printf '%s\n' 'Could not read the live projection' >&2
        exit 2
    }
    project "$checked" | LC_ALL=C sort >"$tmp/checked"
    if grep -qx 'bypass_actors=unverifiable' "$live"; then
        sed 's/^bypass_actors=unverifiable$/bypass_actors=0/' "$live" |
            LC_ALL=C sort >"$tmp/live"
        printf '%s\n' 'Note: the live ruleset does not expose bypass_actors; the static check pins it empty'
    else
        LC_ALL=C sort "$live" >"$tmp/live"
    fi
    if grep -Eq '^bypass_actors=[1-9][0-9]*$' "$tmp/live"; then
        printf '%s\n' 'The live ruleset has a bypass actor' >&2
        exit 1
    fi
    if cmp -s "$tmp/checked" "$tmp/live"; then
        printf '%s\n' 'Live ruleset matches'
        return 0
    fi
    key=$(first_difference "$tmp/checked" "$tmp/live")
    [ -n "$key" ] || key=unknown
    printf '%s\n' "The live ruleset differs: $key" >&2
    exit 1
}

if [ "$mode" = project ]; then
    load_ruleset "$ruleset"
    project "$ruleset" | LC_ALL=C sort
    exit 0
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/check-ruleset.XXXXXX")
trap 'rm -rf -- "$tmp"' EXIT HUP INT TERM

if [ "$mode" = static ]; then
    load_ruleset "$ruleset"
    project "$ruleset" | LC_ALL=C sort >"$tmp/checked"
    expected_projection | LC_ALL=C sort >"$tmp/expected"
    if cmp -s "$tmp/expected" "$tmp/checked"; then
        printf '%s\n' 'Ruleset shape matches'
        exit 0
    fi
    key=$(first_difference "$tmp/expected" "$tmp/checked")
    [ -n "$key" ] || key=unknown
    printf '%s\n' "The ruleset shape differs: $key" >&2
    exit 1
fi

if [ "$mode" = compare ]; then
    load_ruleset "$ruleset"
    compare_projections "$live_projection" "$ruleset"
    exit 0
fi

# --live: the network and jq are confined to this branch, and every failure is
# fail-closed and free of host paths.
load_ruleset "$ruleset"
case $slug in
    */*) ;;
    *) usage ;;
esac
owner=${slug%%/*}
repository=${slug#*/}
case $repository in
    */*) usage ;;
esac
case $owner in
    ''|*[!A-Za-z0-9._-]*) usage ;;
esac
case $repository in
    ''|*[!A-Za-z0-9._-]*) usage ;;
esac
command -v curl >/dev/null 2>&1 || {
    printf '%s\n' 'Could not read the live ruleset (no curl)' >&2
    exit 2
}
command -v jq >/dev/null 2>&1 || {
    printf '%s\n' 'Could not read the live ruleset (no jq)' >&2
    exit 2
}
name=$(scalar_string "$ruleset" name)
code=$(curl -sS --max-time 30 -o "$tmp/list.json" -w '%{http_code}' \
    -H 'Accept: application/vnd.github+json' \
    -H 'X-GitHub-Api-Version: 2022-11-28' \
    "https://api.github.com/repos/$slug/rulesets?includes_parents=false&per_page=100" \
    2>/dev/null) || code=000
if [ "$code" != 200 ]; then
    printf '%s\n' "Could not read the live ruleset (HTTP $code)" >&2
    exit 1
fi
matches=$(jq --arg name "$name" '[.[] | select(.name == $name)] | length' \
    "$tmp/list.json" 2>/dev/null) || matches=invalid
case $matches in
    ''|*[!0-9]*)
        printf '%s\n' 'Could not read the live ruleset (unreadable response)' >&2
        exit 1 ;;
    0)
        printf '%s\n' 'The live ruleset is missing' >&2
        exit 1 ;;
    1) ;;
    *)
        printf '%s\n' 'The live ruleset is ambiguous' >&2
        exit 1 ;;
esac
id=$(jq -r --arg name "$name" '.[] | select(.name == $name) | .id' \
    "$tmp/list.json" 2>/dev/null) || id=
case $id in
    ''|*[!0-9]*)
        printf '%s\n' 'Could not read the live ruleset (unreadable response)' >&2
        exit 1 ;;
esac
code=$(curl -sS --max-time 30 -o "$tmp/full.json" -w '%{http_code}' \
    -H 'Accept: application/vnd.github+json' \
    -H 'X-GitHub-Api-Version: 2022-11-28' \
    "https://api.github.com/repos/$slug/rulesets/$id" 2>/dev/null) || code=000
if [ "$code" != 200 ]; then
    printf '%s\n' "Could not read the live ruleset (HTTP $code)" >&2
    exit 1
fi
if ! jq -r '
    "name=\(.name)",
    "target=\(.target)",
    "enforcement=\(.enforcement)",
    "include=\(.conditions.ref_name.include | join(","))",
    "exclude=\(.conditions.ref_name.exclude | join(","))",
    "bypass_actors=\(if has("bypass_actors") then (.bypass_actors | length) else "unverifiable" end)",
    (.rules[] | "rule=\(.type)"),
    (.rules[] | select(.type == "pull_request") | .parameters |
        "pull_request.allowed_merge_methods=\(.allowed_merge_methods | join(","))",
        "pull_request.dismiss_stale_reviews_on_push=\(.dismiss_stale_reviews_on_push)",
        "pull_request.require_code_owner_review=\(.require_code_owner_review)",
        "pull_request.require_extra_approval_for_unattributed_changes=\(.require_extra_approval_for_unattributed_changes)",
        "pull_request.require_last_push_approval=\(.require_last_push_approval)",
        "pull_request.required_approving_review_count=\(.required_approving_review_count)",
        "pull_request.required_review_thread_resolution=\(.required_review_thread_resolution)"),
    (.rules[] | select(.type == "required_status_checks") | .parameters |
        "required_status_checks.strict_required_status_checks_policy=\(.strict_required_status_checks_policy)",
        (.required_status_checks[] |
            "required_status_checks.context=\(.context)",
            "required_status_checks.integration_id=\(.integration_id // "none")"))
' "$tmp/full.json" >"$tmp/live-projection.raw" 2>/dev/null; then
    printf '%s\n' 'Could not read the live ruleset (unreadable response)' >&2
    exit 1
fi
LC_ALL=C sort "$tmp/live-projection.raw" >"$tmp/live-projection"
compare_projections "$tmp/live-projection" "$ruleset"
