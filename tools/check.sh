#!/bin/sh
set -eu
cd "$(git rev-parse --show-toplevel)"
tools/check-public-tree.sh --index
tools/check-public-tree.sh --history HEAD

compiler=${CC:-cc}
case $("$compiler" --version) in
    *clang*) analyzer=clang ;;
    *GCC*|*'Free Software Foundation'*) analyzer=gcc ;;
    *) printf '%s\n' 'unsupported compiler' >&2; exit 1 ;;
esac

scratch=$(mktemp -d "${TMPDIR:-/tmp}/crimsonlad-check.XXXXXX")
trap 'rm -rf -- "$scratch"' EXIT HUP INT TERM
set -- -std=c11 -Werror -Wall -Wextra -Wpedantic -Wconversion -Wshadow \
    -Wstrict-prototypes -Isrc -Ifixtures -isystem third_party

# The public-tree check must refuse a planted path in a scratch repository's
# index and history, pass on a clean one, and refuse every ambiguous
# invocation. The real repository's own calls above stay the passing case.
tree_check=$(pwd)/tools/check-public-tree.sh
expect_tree_pass() {
    status=0
    "$@" >"$scratch/tree.log" 2>&1 || status=$?
    if [ "$status" -ne 0 ]; then
        cat "$scratch/tree.log" >&2
        printf '%s\n' "Public-tree check exited $status, expected 0" >&2
        exit 1
    fi
}
expect_tree_refusal() {
    want=$1
    message=$2
    shift 2
    status=0
    "$@" >"$scratch/tree.log" 2>&1 || status=$?
    if [ "$status" -ne "$want" ] || ! grep -qF "$message" "$scratch/tree.log"; then
        cat "$scratch/tree.log" >&2
        printf '%s\n' "Public-tree check exited $status, expected $want: $message" >&2
        exit 1
    fi
}
repo=$scratch/public-tree
mkdir -p "$repo"
(
    cd "$repo"
    git -c init.defaultBranch=main init -q
    git config user.name crimsonlad-check
    at=$(printf '%s' '@')
    git config user.email "crimsonlad-check${at}example.invalid"
    printf '%s\n' clean >tracked.txt
    git add tracked.txt
    git -c commit.gpgsign=false -c core.hooksPath=/dev/null commit -q -m clean
    expect_tree_pass "$tree_check" --index
    expect_tree_pass "$tree_check" --history HEAD
    expect_tree_refusal 2 'Usage:' "$tree_check"
    expect_tree_refusal 2 'Usage:' "$tree_check" --index extra
    expect_tree_refusal 2 'Usage:' "$tree_check" --history
    expect_tree_refusal 2 'Usage:' "$tree_check" --history HEAD extra
    expect_tree_refusal 2 'Usage:' "$tree_check" --bogus
    expect_tree_refusal 2 'Unknown revision:' "$tree_check" --history deadbeef
)
git clone -q --depth 1 "file://$repo" "$scratch/shallow"
(
    cd "$scratch/shallow"
    expect_tree_refusal 1 'The public history check requires a full checkout.' \
        "$tree_check" --history HEAD
    expect_tree_pass "$tree_check" --index
)
printf '%s\n' 'Public-tree controls passed'

# Each reserved component, including an uppercase spelling that proves the
# pathspec's case-insensitivity, is refused in the index and in history. A
# fresh scratch repository per component keeps one planted path out of the
# next component's history.
reserved_message='Public Git contains a reserved private path (.planning, .local or .gsd).'
expect_reserved_refusal() {
    reserved_path=$1
    reserved_repo=$scratch/reserved-$2
    mkdir -p "$reserved_repo"
    (
        cd "$reserved_repo"
        git -c init.defaultBranch=main init -q
        git config user.name crimsonlad-check
        at=$(printf '%s' '@')
        git config user.email "crimsonlad-check${at}example.invalid"
        printf '%s\n' clean >tracked.txt
        git add tracked.txt
        git -c commit.gpgsign=false -c core.hooksPath=/dev/null commit -q -m clean
        mkdir -p "$(dirname "$reserved_path")"
        printf '%s\n' probe >"$reserved_path"
        git add -f "$reserved_path"
        expect_tree_refusal 1 "$reserved_message" "$tree_check" --index
        git -c commit.gpgsign=false -c core.hooksPath=/dev/null commit -q -m plant
        git rm -q "$reserved_path"
        git -c commit.gpgsign=false -c core.hooksPath=/dev/null commit -q -m remove
        expect_tree_refusal 1 "$reserved_message" "$tree_check" --history HEAD
        expect_tree_pass "$tree_check" --index
    )
}
expect_reserved_refusal .planning/probe planning
expect_reserved_refusal .LOCAL/probe local
expect_reserved_refusal .Gsd/probe gsd
printf '%s\n' 'Public-tree reserved-path controls passed'

# The content scan must refuse planted home paths, addresses, key patterns and
# ROM or save names, accept a clean file, and error when given no file. The
# canonical run scans every tracked file and reports the authored allowlist
# matches only.
content_scan=$(pwd)/tools/check-content.sh
# Every allowlist entry must name a tracked file, so the canonical scan is
# guaranteed to cover it. An entry for an existing but untracked file would be
# neither missing nor scanned, so it would never be match-checked locally.
allowlist_tracked() {
    allowlist=$1
    allowlist_files=$2
    awk '!/^[[:space:]]*#/ && NF >= 2 { print $1 }' "$allowlist" >"$allowlist_files"
    while IFS= read -r entry_file; do
        [ -n "$entry_file" ] || continue
        if ! git ls-files --error-unmatch -- "$entry_file" >/dev/null 2>&1; then
            printf '%s\n' "Allowlist entry is not tracked: $entry_file" >&2
            return 1
        fi
    done <"$allowlist_files"
}
allowlist_tracked tools/check-content.allow "$scratch/allow-files" || exit 1
# Enumerate NUL-separated so a name Git would C-quote (non-ASCII or control
# bytes) still reaches the scan as one argument instead of being skipped.
tracked_files=$scratch/tracked-files
git ls-files -z >"$tracked_files" || exit 1
scan_tracked() {
    xargs -0 "$content_scan"
}
# Snapshot before the first run, so a write during that run is detected.
git status --porcelain >"$scratch/status-before"
scan_tracked <"$tracked_files" >"$scratch/content-clean.log" 2>&1 || {
    cat "$scratch/content-clean.log" >&2
    printf '%s\n' 'Content scan refused a tracked file' >&2
    exit 1
}
if ! grep -q '^allowed: tools/check-esde.c:' "$scratch/content-clean.log"; then
    cat "$scratch/content-clean.log" >&2
    printf '%s\n' 'Content scan did not report the check-esde.c match' >&2
    exit 1
fi
if ! grep -q '^allowed: tools/check.sh:' "$scratch/content-clean.log"; then
    cat "$scratch/content-clean.log" >&2
    printf '%s\n' 'Content scan did not report the check.sh match' >&2
    exit 1
fi
allowed=$(awk '/^allowed: / { n++ } END { print n + 0 }' "$scratch/content-clean.log")
if [ "$allowed" -ne 2 ]; then
    cat "$scratch/content-clean.log" >&2
    printf '%s\n' "Content scan reported $allowed allowed matches, expected 2" >&2
    exit 1
fi
if grep -qF -e 'tools/check-content.sh' -e 'tools/check-content.allow' \
    "$scratch/content-clean.log"; then
    cat "$scratch/content-clean.log" >&2
    printf '%s\n' 'Content scan matched its own files' >&2
    exit 1
fi
if ! grep -q '^export LC_ALL=C$' tools/check-content.sh; then
    printf '%s\n' 'Content scan does not set LC_ALL=C' >&2
    exit 1
fi
scan_tracked <"$tracked_files" >"$scratch/content-clean-2.log" 2>&1 || {
    cat "$scratch/content-clean-2.log" >&2
    printf '%s\n' 'Content scan refused a tracked file on the second run' >&2
    exit 1
}
git status --porcelain >"$scratch/status-after"
if ! cmp -s "$scratch/content-clean.log" "$scratch/content-clean-2.log" ||
    ! cmp -s "$scratch/status-before" "$scratch/status-after"; then
    printf '%s\n' 'Content scan is not idempotent or wrote a file' >&2
    exit 1
fi
# An entry for a tracked file passes; an entry for an existing untracked file
# is refused, so an untracked entry cannot hide from the canonical scan.
allow_repo=$scratch/content-allow
mkdir -p "$allow_repo"
(
    cd "$allow_repo"
    git -c init.defaultBranch=main init -q
    printf '%s\n' clean >tracked.txt
    git add tracked.txt
    printf '%s\n' clean >untracked.txt
    printf '%s\n' '# file class reason' 'tracked.txt email' >"$scratch/allow-good"
    allowlist_tracked "$scratch/allow-good" "$scratch/allow-good-files" || {
        printf '%s\n' 'Allowlist tracked control refused a tracked entry' >&2
        exit 1
    }
    printf '%s\n' '# file class reason' 'untracked.txt email' >"$scratch/allow-untracked"
    status=0
    allowlist_tracked "$scratch/allow-untracked" "$scratch/allow-untracked-files" \
        >"$scratch/allow-untracked.log" 2>&1 || status=$?
    if [ "$status" -eq 0 ] ||
        ! grep -qF 'Allowlist entry is not tracked: untracked.txt' "$scratch/allow-untracked.log"; then
        cat "$scratch/allow-untracked.log" >&2
        printf '%s\n' 'Allowlist tracked control accepted an untracked entry' >&2
        exit 1
    fi
)
printf '%s\n' 'Allowlist tracked control passed'
# The planted markers are built from parts so this file holds no literal
# match, and a refusal must never repeat them.
at=$(printf '%s' '@')
slash=$(printf '%s' '/')
dash5=$(printf '%s' '-----')
space=$(printf '%s' ' ')
token_tail=$(printf '%036d' 0)
home_marker="${slash}Users${slash}planted-home-marker"
email_marker="planted-email-marker${at}example.com"
key_marker="${dash5}BEGIN PRIVATE KEY${dash5}"

# A tracked name containing a glob metacharacter must arrive as one argument,
# and the scan must actually read it: the glob-named file holds a home path.
# A scratch copy of the scanner with an empty allowlist keeps this control
# independent of the repository's own allowlist.
args_repo=$scratch/content-args
mkdir -p "$args_repo/tools"
cp tools/check-content.sh "$args_repo/tools/check-content.sh"
printf '%s\n' '# file class reason' >"$args_repo/tools/check-content.allow"
(
    cd "$args_repo"
    git -c init.defaultBranch=main init -q
    printf '%s\n' "$home_marker" >'star*.txt'
    git add -- 'star*.txt'
    printf '%s\n' one >star-one.txt
    printf '%s\n' two >star-two.txt
    set -f
    set -- $(git ls-files)
    set +f
    if [ "$#" -ne 1 ] || [ "$1" != 'star*.txt' ]; then
        printf '%s\n' "Content scan argument control saw $# arguments, expected 1" >&2
        exit 1
    fi
    status=0
    ./tools/check-content.sh "$@" >"$scratch/content-args.log" 2>&1 || status=$?
    if [ "$status" -ne 1 ] || ! grep -qE ':home-path$' "$scratch/content-args.log"; then
        cat "$scratch/content-args.log" >&2
        printf '%s\n' 'Content scan did not refuse the glob-named file' >&2
        exit 1
    fi
    if grep -qF -e "$home_marker" "$scratch/content-args.log"; then
        cat "$scratch/content-args.log" >&2
        printf '%s\n' 'Content scan printed the glob control marker' >&2
        exit 1
    fi
)
printf '%s\n' 'Content scan argument control passed'

# A tracked name containing an awk escape sequence must not borrow another
# file's allowlist entry: the raw path is compared, not an escape-processed
# one. A name like tools/check\056sh is refused like any other match.
escape_repo=$scratch/content-escape
mkdir -p "$escape_repo/tools"
cp tools/check-content.sh "$escape_repo/tools/check-content.sh"
printf '%s\n' '# file class reason' \
    'tools/check.sh home-path plants a host path to prove the ES-DE checker refuses it' \
    >"$escape_repo/tools/check-content.allow"
printf '%s\n' "$home_marker" >"$escape_repo/tools/check\\056sh"
printf '%s\n' clean >"$escape_repo/tools/check.sh"
(
    cd "$escape_repo"
    status=0
    ./tools/check-content.sh 'tools/check\056sh' >"$scratch/content-escape.log" 2>&1 || status=$?
    if [ "$status" -ne 1 ] ||
        ! grep -qF 'tools/check\056sh:1:home-path' "$scratch/content-escape.log"; then
        cat "$scratch/content-escape.log" >&2
        printf '%s\n' 'Content scan excused an escape-named file' >&2
        exit 1
    fi
    if grep -qF 'allowed:' "$scratch/content-escape.log"; then
        cat "$scratch/content-escape.log" >&2
        printf '%s\n' 'Content scan allowed an escape-named file' >&2
        exit 1
    fi
)
printf '%s\n' 'Content scan escape control passed'
printf '%s\n' 'Content scan allowed matches reported'

# Each content class gets its own planted input. The content refusals must not
# repeat the matched text, so the planted marker never reaches the log.
expect_content_refusal() {
    class=$1
    file=$2
    marker=${3:-}
    status=0
    "$content_scan" "$file" >"$scratch/content.log" 2>&1 || status=$?
    # Exactly 1: an exit-2 scan error must not pass for a content refusal.
    if [ "$status" -ne 1 ] || ! grep -qE ":$class\$" "$scratch/content.log"; then
        cat "$scratch/content.log" >&2
        printf '%s\n' "Content scan did not refuse $class: $file" >&2
        exit 1
    fi
    if [ -n "$marker" ] && grep -qF -e "$marker" "$scratch/content.log"; then
        cat "$scratch/content.log" >&2
        printf '%s\n' "Content scan printed the $class marker" >&2
        exit 1
    fi
}
printf '%s\n' "$home_marker" >"$scratch/planted-home.txt"
printf '%s\n' "$email_marker" >"$scratch/planted-address.txt"
printf '%s\n' "$key_marker" >"$scratch/planted-secret.txt"
expect_content_refusal home-path "$scratch/planted-home.txt" "$home_marker"
expect_content_refusal email "$scratch/planted-address.txt" "$email_marker"
expect_content_refusal key "$scratch/planted-secret.txt" "$key_marker"
# A match after a NUL byte must still be found: -a forces text matching so a
# binary file cannot hide a secret.
printf '\000%s\n' "$home_marker" >"$scratch/planted-binary.txt"
expect_content_refusal home-path "$scratch/planted-binary.txt" "$home_marker"
# Every key alternative gets its own planted input.
pgp_marker="${dash5}BEGIN PGP PRIVATE KEY BLOCK${dash5}"
ssh_marker="ssh-rsa${space}AAAA${token_tail}"
akia_marker="AKIA$(printf '%016d' 0)"
ghp_marker="ghp_${token_tail}"
gho_marker="gho_${token_tail}"
pat_marker="github_pat_${token_tail}"
sk_marker="sk-${token_tail}"
xox_marker="xoxb-${token_tail}"
printf '%s\n' "$pgp_marker" >"$scratch/planted-pgp.txt"
printf '%s\n' "$ssh_marker" >"$scratch/planted-ssh.txt"
printf '%s\n' "$akia_marker" >"$scratch/planted-akia.txt"
printf '%s\n' "$ghp_marker" >"$scratch/planted-ghp.txt"
printf '%s\n' "$gho_marker" >"$scratch/planted-gho.txt"
printf '%s\n' "$pat_marker" >"$scratch/planted-pat.txt"
printf '%s\n' "$sk_marker" >"$scratch/planted-sk.txt"
printf '%s\n' "$xox_marker" >"$scratch/planted-xox.txt"
expect_content_refusal key "$scratch/planted-pgp.txt" "$pgp_marker"
expect_content_refusal key "$scratch/planted-ssh.txt" "$ssh_marker"
expect_content_refusal key "$scratch/planted-akia.txt" "$akia_marker"
expect_content_refusal key "$scratch/planted-ghp.txt" "$ghp_marker"
expect_content_refusal key "$scratch/planted-gho.txt" "$gho_marker"
expect_content_refusal key "$scratch/planted-pat.txt" "$pat_marker"
expect_content_refusal key "$scratch/planted-sk.txt" "$sk_marker"
expect_content_refusal key "$scratch/planted-xox.txt" "$xox_marker"
# Every ROM or save extension gets its own planted name, and the match is
# case-insensitive: an uppercase or mixed-case name is the same class.
for extension in vb vboy rom zip 7z sav srm state \
    VB VBOY Vboy ROM ZIP 7Z SAV SRM STATE; do
    : >"$scratch/planted-cart.$extension"
    expect_content_refusal rom-name "$scratch/planted-cart.$extension"
done
printf '%s\n' 'clean content' >"$scratch/clean.txt"
status=0
"$content_scan" "$scratch/clean.txt" >"$scratch/content.log" 2>&1 || status=$?
if [ "$status" -ne 0 ]; then
    cat "$scratch/content.log" >&2
    printf '%s\n' 'Content scan refused a clean file' >&2
    exit 1
fi
status=0
"$content_scan" >"$scratch/content.log" 2>&1 || status=$?
if [ "$status" -ne 2 ] || ! grep -q 'usage:' "$scratch/content.log"; then
    cat "$scratch/content.log" >&2
    printf '%s\n' "Content scan with no arguments exited $status, expected 2" >&2
    exit 1
fi
# The allowlist cannot rot: a missing entry refuses the authored match, and an
# entry whose class no longer matches refuses itself.
stale=$scratch/content-stale
mkdir -p "$stale"
cp tools/check-content.sh "$stale/check-content.sh"
printf '%s\n' '# file class reason' \
    'tools/check.sh home-path plants a host path to prove the ES-DE checker refuses it' \
    >"$stale/check-content.allow"
status=0
sh "$stale/check-content.sh" tools/check-esde.c tools/check.sh \
    >"$scratch/content.log" 2>&1 || status=$?
if [ "$status" -eq 0 ] || ! grep -qE '^tools/check-esde\.c:[0-9]+:home-path$' "$scratch/content.log"; then
    cat "$scratch/content.log" >&2
    printf '%s\n' 'Content scan did not refuse a match missing from the allowlist' >&2
    exit 1
fi
printf '%s\n' '# file class reason' \
    'tools/check-esde.c email planted for the stale-entry control' \
    'tools/check.sh home-path plants a host path to prove the ES-DE checker refuses it' \
    >"$stale/check-content.allow"
status=0
sh "$stale/check-content.sh" tools/check-esde.c tools/check.sh \
    >"$scratch/content.log" 2>&1 || status=$?
if [ "$status" -eq 0 ] || ! grep -qF 'Stale allowlist entry: tools/check-esde.c email' "$scratch/content.log"; then
    cat "$scratch/content.log" >&2
    printf '%s\n' 'Content scan accepted a stale allowlist entry' >&2
    exit 1
fi
printf '%s\n' 'Content scan controls refused'

# The core source, info file and package guide must name the same version.
versions_agree() {
    core=$(sed -n 's/^#define CORE_VERSION "\(.*\)"$/\1/p' "$1")
    info=$(sed -n 's/^display_version = "\(.*\)"$/\1/p' "$2")
    guide=$(sed -n '1s/^# CrimsonLad \(.*\) preview$/\1/p' "$3")
    [ -n "$core" ] && [ "$core" = "$info" ] && [ "$core" = "$guide" ]
}
tracked_info=retroarch/crimsonlad_libretro.info
if ! versions_agree src/libretro.c "$tracked_info" docs/preview.md; then
    printf '%s\n' 'Version strings disagree' >&2
    exit 1
fi
sed 's/^display_version = .*/display_version = "0.0.0-other"/' "$tracked_info" >"$scratch/other.info"
if versions_agree src/libretro.c "$scratch/other.info" docs/preview.md; then
    printf '%s\n' 'Version check accepted a different info file' >&2
    exit 1
fi
printf '%s\n' 'Version strings agree'

# Release notes are tracked and match CORE_VERSION; each refusal is proven.
if ! git ls-files --error-unmatch -- RELEASE-NOTES.md >/dev/null 2>&1; then
    printf '%s\n' 'Release notes are not tracked' >&2
    exit 1
fi
notes_check=$(pwd)/tools/check-release-notes.sh
expect_notes_pass() {
    status=0
    "$notes_check" "$@" >"$scratch/notes.log" 2>&1 || status=$?
    if [ "$status" -ne 0 ]; then
        cat "$scratch/notes.log" >&2
        printf '%s\n' "Release notes check exited $status, expected 0" >&2
        exit 1
    fi
}
expect_notes_refusal() {
    want=$1
    message=$2
    shift 2
    status=0
    "$notes_check" "$@" >"$scratch/notes.log" 2>&1 || status=$?
    if [ "$status" -ne "$want" ] || ! grep -qF "$message" "$scratch/notes.log"; then
        cat "$scratch/notes.log" >&2
        printf '%s\n' "Release notes check exited $status, expected $want: $message" >&2
        exit 1
    fi
}
expect_notes_pass src/libretro.c RELEASE-NOTES.md
expect_notes_refusal 2 'Could not read the release notes' \
    src/libretro.c "$scratch/absent-notes.md"
: >"$scratch/empty-notes.md"
expect_notes_refusal 1 'Release notes have no heading' src/libretro.c "$scratch/empty-notes.md"
version=$(sed -n 's/^#define CORE_VERSION "\(.*\)"$/\1/p' src/libretro.c)
printf '# CrimsonLad %s\n' "$version" >"$scratch/heading-only.md"
expect_notes_refusal 1 'Release notes body is empty' src/libretro.c "$scratch/heading-only.md"
sed 's/^# CrimsonLad .*/# CrimsonLad 0.0.0/' RELEASE-NOTES.md >"$scratch/mismatch-notes.md"
cmp -s RELEASE-NOTES.md "$scratch/mismatch-notes.md" && {
    printf '%s\n' 'Release notes control changed nothing' >&2; exit 1; }
expect_notes_refusal 1 'Release notes heading does not match CORE_VERSION' \
    src/libretro.c "$scratch/mismatch-notes.md"
sed 's/^#define CORE_VERSION ".*"$/#define CORE_VERSION "9.9.9"/' src/libretro.c \
    >"$scratch/other-version.c"
cmp -s src/libretro.c "$scratch/other-version.c" && {
    printf '%s\n' 'Core version control changed nothing' >&2; exit 1; }
expect_notes_refusal 1 'Release notes heading does not match CORE_VERSION' \
    "$scratch/other-version.c" RELEASE-NOTES.md
printf '%s\n' 'no version' >"$scratch/no-version.c"
expect_notes_refusal 2 'Could not read one CORE_VERSION' \
    "$scratch/no-version.c" RELEASE-NOTES.md
expect_notes_refusal 2 'usage: tools/check-release-notes.sh SOURCE NOTES' "$notes_check"
printf '%s\n' 'Release notes controls passed'

# The workflow graph, release wiring and action pins are consistent; each
# mutation is proven on a scratch copy so the tracked workflows are untouched.
workflow_check=$(pwd)/tools/check-workflows.sh
expect_workflow_pass() {
    status=0
    "$workflow_check" "$@" >"$scratch/workflow.log" 2>&1 || status=$?
    if [ "$status" -ne 0 ]; then
        cat "$scratch/workflow.log" >&2
        printf '%s\n' "Workflow check exited $status, expected 0" >&2
        exit 1
    fi
}
expect_workflow_refusal() {
    want=$1
    message=$2
    shift 2
    status=0
    "$workflow_check" "$@" >"$scratch/workflow.log" 2>&1 || status=$?
    if [ "$status" -ne "$want" ] || ! grep -qF "$message" "$scratch/workflow.log"; then
        cat "$scratch/workflow.log" >&2
        printf '%s\n' "Workflow check exited $status, expected $want: $message" >&2
        exit 1
    fi
}
expect_workflow_pass .github/workflows/public-history.yml \
    .github/workflows/release.yml .github/workflows/platforms.yml
awk '/^  preview:$/ { print; print "    needs: source-gate"; next } { print }' \
    .github/workflows/public-history.yml >"$scratch/public-history-needs.yml"
cmp -s .github/workflows/public-history.yml "$scratch/public-history-needs.yml" && {
    printf '%s\n' 'Workflow control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'The preview still waits on another job' \
    "$scratch/public-history-needs.yml" .github/workflows/release.yml \
    .github/workflows/platforms.yml
sed 's/^    needs: \[source-gate, preview\]$/    needs: [source-gate]/' \
    .github/workflows/public-history.yml >"$scratch/public-history-upload.yml"
cmp -s .github/workflows/public-history.yml "$scratch/public-history-upload.yml" && {
    printf '%s\n' 'Upload control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'The upload job does not need both gates' \
    "$scratch/public-history-upload.yml" .github/workflows/release.yml \
    .github/workflows/platforms.yml
sed 's|@[0-9a-f]\{40\} # v7.0.1|@v7.0.1|' \
    .github/workflows/public-history.yml >"$scratch/public-history-pin.yml"
cmp -s .github/workflows/public-history.yml "$scratch/public-history-pin.yml" && {
    printf '%s\n' 'Pin control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'An action pin is not a full SHA with a version comment' \
    "$scratch/public-history-pin.yml" .github/workflows/release.yml \
    .github/workflows/platforms.yml
sed 's|@3d3c42e5aac5ba805825da76410c181273ba90b1 # v7.0.1|@11bd71901bbe5b1630ceea73d27597364c9af683 # v4.2.2|' \
    .github/workflows/public-history.yml >"$scratch/public-history-old-sha.yml"
cmp -s .github/workflows/public-history.yml "$scratch/public-history-old-sha.yml" && {
    printf '%s\n' 'Old-SHA control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'An action pin is not the expected SHA' \
    "$scratch/public-history-old-sha.yml" .github/workflows/release.yml \
    .github/workflows/platforms.yml
sed 's|--notes-file "\$GITHUB_WORKSPACE/RELEASE-NOTES.md"|--notes "Linux x86-64 preview. See README.md in the archive."|' \
    .github/workflows/release.yml >"$scratch/release-notes-inline.yml"
cmp -s .github/workflows/release.yml "$scratch/release-notes-inline.yml" && {
    printf '%s\n' 'Release wiring control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'The release does not pass the tracked notes file' \
    .github/workflows/public-history.yml "$scratch/release-notes-inline.yml" \
    .github/workflows/platforms.yml
sed 's/^  source-gate:$/  private-paths:/' \
    .github/workflows/public-history.yml >"$scratch/public-history-old-name.yml"
cmp -s .github/workflows/public-history.yml "$scratch/public-history-old-name.yml" && {
    printf '%s\n' 'Job-name control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'A workflow still names the old source-gate job' \
    "$scratch/public-history-old-name.yml" .github/workflows/release.yml \
    .github/workflows/platforms.yml

# The release graph's gating: the publish job must wait for the source gate and
# both platform jobs, call the reusable workflows that run them, and download
# the release-named artifact. Each link is broken on its own.
sed 's/^    needs: \[request, linux, platforms\]$/    needs: [request, linux]/' \
    .github/workflows/release.yml >"$scratch/release-publish-needs.yml"
cmp -s .github/workflows/release.yml "$scratch/release-publish-needs.yml" && {
    printf '%s\n' 'Publish-needs control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'The publish job does not need the source gate and both platform jobs' \
    .github/workflows/public-history.yml "$scratch/release-publish-needs.yml" \
    .github/workflows/platforms.yml
sed 's|uses: \./\.github/workflows/public-history\.yml|uses: ./.github/workflows/platforms.yml|' \
    .github/workflows/release.yml >"$scratch/release-linux-uses.yml"
cmp -s .github/workflows/release.yml "$scratch/release-linux-uses.yml" && {
    printf '%s\n' 'Linux-uses control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'The release does not run the Linux source gate' \
    .github/workflows/public-history.yml "$scratch/release-linux-uses.yml" \
    .github/workflows/platforms.yml
sed 's|uses: \./\.github/workflows/platforms\.yml|uses: ./.github/workflows/public-history.yml|' \
    .github/workflows/release.yml >"$scratch/release-platforms-uses.yml"
cmp -s .github/workflows/release.yml "$scratch/release-platforms-uses.yml" && {
    printf '%s\n' 'Platforms-uses control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'The release does not run the platform jobs' \
    .github/workflows/public-history.yml "$scratch/release-platforms-uses.yml" \
    .github/workflows/platforms.yml
sed 's/name: crimsonlad-linux-x86_64$/name: crimsonlad-wrong/' \
    .github/workflows/release.yml >"$scratch/release-download-name.yml"
cmp -s .github/workflows/release.yml "$scratch/release-download-name.yml" && {
    printf '%s\n' 'Download-name control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'The publish job does not download the release artifact' \
    .github/workflows/public-history.yml "$scratch/release-download-name.yml" \
    .github/workflows/platforms.yml

# The gate must accept exactly the event-aware outcomes and never a bare
# catch-all. Each mutation is a realistic weakening that a substring check
# would miss: a rewritten arm, an appended alternative, an accepting catch-all
# spelled four ways, an extra accepting arm, a second catch-all on the same
# line, and the source-result assertion removed or replaced.
gate_public=.github/workflows/public-history.yml
gate_release=.github/workflows/release.yml
gate_platforms=.github/workflows/platforms.yml
expect_gate_refusal() {
    gate_message=$1
    gate_file=$2
    cmp -s "$gate_public" "$gate_file" && {
        printf '%s\n' "Gate control changed nothing: $gate_file" >&2; exit 1; }
    expect_workflow_refusal 1 "$gate_message" "$gate_file" "$gate_release" "$gate_platforms"
}
sed 's/pull_request:skipped:skipped:success/pull_request:skipped:skipped:skipped/' \
    "$gate_public" >"$scratch/public-history-gate-arms.yml"
expect_gate_refusal 'The gate does not accept exactly the event-aware outcomes' \
    "$scratch/public-history-gate-arms.yml"
sed 's/pull_request:skipped:skipped:success/pull_request:skipped:skipped:success|failure:skipped:skipped:skipped/' \
    "$gate_public" >"$scratch/public-history-gate-append.yml"
expect_gate_refusal 'The gate does not accept exactly the event-aware outcomes' \
    "$scratch/public-history-gate-append.yml"
sed 's/\*) exit 1 ;;/*) ;;/' \
    "$gate_public" >"$scratch/public-history-gate-catchall.yml"
expect_gate_refusal 'The gate accepts a result other than the event-aware outcomes' \
    "$scratch/public-history-gate-catchall.yml"
for catchall in 'exit 0' 'true' ':'; do
    sed "s/\*) exit 1 ;;/*) $catchall ;;/" \
        "$gate_public" >"$scratch/public-history-gate-catchall-$catchall.yml"
    expect_gate_refusal 'The gate accepts a result other than the event-aware outcomes' \
        "$scratch/public-history-gate-catchall-$catchall.yml"
done
awk '/^[[:space:]]*[*][)][[:space:]]*exit 1[[:space:]]*;;[[:space:]]*$/ {
        print "              failure:skipped:skipped:skipped) ;;"
    }
    { print }' "$gate_public" >"$scratch/public-history-gate-extra-arm.yml"
expect_gate_refusal 'The gate does not accept exactly the event-aware outcomes' \
    "$scratch/public-history-gate-extra-arm.yml"
sed 's/^\([[:space:]]*\)pull_request:skipped:skipped:success) ;;$/\1pull_request:skipped:skipped:success) ;; *) ;;/' \
    "$gate_public" >"$scratch/public-history-gate-same-line.yml"
expect_gate_refusal 'The gate does not accept exactly the event-aware outcomes' \
    "$scratch/public-history-gate-same-line.yml"
grep -vF '[ "$SOURCE" = success ]' \
    "$gate_public" >"$scratch/public-history-gate-source-absent.yml"
expect_gate_refusal 'The gate does not require the source gate to succeed' \
    "$scratch/public-history-gate-source-absent.yml"
sed 's/\[ "\$SOURCE" = success \]/true/' \
    "$gate_public" >"$scratch/public-history-gate-source-true.yml"
expect_gate_refusal 'The gate does not require the source gate to succeed' \
    "$scratch/public-history-gate-source-true.yml"

# PR-04's five named weakenings each fail the static checker, and each
# mutation first proves it changed a scratch copy of the tracked workflow.
awk '/^  pull_request:$/ { print; print "    paths: [docs/**]"; next } { print }' \
    "$gate_public" >"$scratch/public-history-paths.yml"
expect_gate_refusal 'The workflow has a paths filter' \
    "$scratch/public-history-paths.yml"
sed '/^    if: always()$/d' \
    "$gate_public" >"$scratch/public-history-gate-always.yml"
expect_gate_refusal 'The gate does not always run' \
    "$scratch/public-history-gate-always.yml"
sed 's/^    needs: \[source-gate, preview, publish-preview, pr-title\]$/    needs: [source-gate, preview, publish-preview]/' \
    "$gate_public" >"$scratch/public-history-gate-needs.yml"
expect_gate_refusal 'The gate does not need every job' \
    "$scratch/public-history-gate-needs.yml"
awk '/^[[:space:]]*[*][)][[:space:]]*exit 1[[:space:]]*;;[[:space:]]*$/ {
        print "              pull_request:skipped:skipped:skipped) ;;"
    }
    { print }' "$gate_public" >"$scratch/public-history-gate-pr-skipped.yml"
expect_gate_refusal 'The gate does not accept exactly the event-aware outcomes' \
    "$scratch/public-history-gate-pr-skipped.yml"
awk '
    $0 == "  pr-title:" { inside = 1; next }
    inside && /^  [A-Za-z0-9_-]+:$/ { inside = 0 }
    inside { next }
    { print }
' "$gate_public" >"$scratch/public-history-no-title.yml"
expect_gate_refusal 'The workflow has no pr-title job' \
    "$scratch/public-history-no-title.yml"

# The title job's posture and grammar are each pinned by a mutation that first
# changes a scratch copy.
sed 's/^    permissions: {}$/    permissions:/' \
    "$gate_public" >"$scratch/pr-title-permissions.yml"
expect_gate_refusal 'The pr-title job does not run with read-only permissions' \
    "$scratch/pr-title-permissions.yml"
awk '/^  pr-title:$/ { inside = 1 }
    inside && /^      - env:$/ && !done {
        print "      - uses: actions/checkout@3d3c42e5aac5ba805825da76410c181273ba90b1 # v7.0.1"
        done = 1
    }
    { print }' "$gate_public" >"$scratch/pr-title-checkout.yml"
expect_gate_refusal 'The pr-title job checks out code' \
    "$scratch/pr-title-checkout.yml"
awk '/^          set -eu$/ {
        print
        print "          echo \"${{ github.event.pull_request.title }}\""
        next
    }
    { print }' "$gate_public" >"$scratch/pr-title-interpolated.yml"
expect_gate_refusal 'The pr-title job reads the title outside its environment' \
    "$scratch/pr-title-interpolated.yml"
sed 's/^    types: \[opened, synchronize, reopened, edited\]$/    types: [opened, synchronize, reopened]/' \
    "$gate_public" >"$scratch/pr-title-no-edited.yml"
expect_gate_refusal 'The pull_request trigger does not include edited' \
    "$scratch/pr-title-no-edited.yml"
sed '/wc -l/d' \
    "$gate_public" >"$scratch/pr-title-no-newline-guard.yml"
expect_gate_refusal 'The pr-title job does not refuse a multi-line title' \
    "$scratch/pr-title-no-newline-guard.yml"
awk '/^  gate:$/ { print; print "    name: gate"; next } { print }' \
    "$gate_public" >"$scratch/gate-named.yml"
expect_gate_refusal 'The gate job has a name, which changes the required context' \
    "$scratch/gate-named.yml"
sed "s/^[[:space:]]*pattern='.*'\$/          pattern='.*'/" \
    "$gate_public" >"$scratch/pr-title-any-pattern.yml"
expect_gate_refusal 'The pr-title pattern accepted a non-conforming title: Add the thing' \
    "$scratch/pr-title-any-pattern.yml"
sed 's/|revert|/|/' \
    "$gate_public" >"$scratch/pr-title-no-revert.yml"
expect_gate_refusal 'The pr-title pattern refused a conforming title: revert: undo the thing' \
    "$scratch/pr-title-no-revert.yml"
awk '/^  pr-title:$/ { print; print "    name: pr title"; next } { print }' \
    "$gate_public" >"$scratch/pr-title-named.yml"
expect_gate_refusal 'The pr-title job has a name, which changes the check context' \
    "$scratch/pr-title-named.yml"
sed "s/^    if: github.event_name == 'pull_request'\$/    if: always()/" \
    "$gate_public" >"$scratch/pr-title-always.yml"
expect_gate_refusal 'The pr-title job does not run only on pull_request' \
    "$scratch/pr-title-always.yml"
awk '/^  pull_request:$/ { print; print "    branches: [main]"; next } { print }' \
    "$gate_public" >"$scratch/pull-request-branches.yml"
expect_gate_refusal 'The pull_request trigger has a branches filter' \
    "$scratch/pull-request-branches.yml"
sed 's/needs\.pr-title\.result/needs.preview.result/' \
    "$gate_public" >"$scratch/gate-no-title-result.yml"
expect_gate_refusal 'The gate does not read the pr-title result' \
    "$scratch/gate-no-title-result.yml"
sed '/^          EVENT: \${{ github.event_name }}$/d' \
    "$gate_public" >"$scratch/gate-no-event.yml"
expect_gate_refusal 'The gate does not read the event name' \
    "$scratch/gate-no-event.yml"

# The preview's dispatch guard has both halves, and the staging transport and
# notes check remain named.
sed "s| && github.ref == 'refs/heads/main'||" \
    .github/workflows/public-history.yml >"$scratch/public-history-preview-ref.yml"
cmp -s .github/workflows/public-history.yml "$scratch/public-history-preview-ref.yml" && {
    printf '%s\n' 'Preview-ref control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'The preview is no longer limited to main' \
    "$scratch/public-history-preview-ref.yml" .github/workflows/release.yml \
    .github/workflows/platforms.yml
awk '
    /^  publish-preview:$/ { inblock = 1 }
    inblock && /^  [A-Za-z0-9_-]+:$/ && !/^  publish-preview:$/ { inblock = 0 }
    inblock && /name: crimsonlad-preview-staging/ {
        sub(/name: crimsonlad-preview-staging/, "name: crimsonlad-wrong")
    }
    { print }
' .github/workflows/public-history.yml >"$scratch/public-history-publish-download.yml"
cmp -s .github/workflows/public-history.yml "$scratch/public-history-publish-download.yml" && {
    printf '%s\n' 'Publish-download control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'The upload job does not download the preview staging artifact' \
    "$scratch/public-history-publish-download.yml" .github/workflows/release.yml \
    .github/workflows/platforms.yml
sed 's|run: tools/check-release-notes.sh src/libretro.c RELEASE-NOTES.md|run: echo skipped|' \
    .github/workflows/release.yml >"$scratch/release-no-notes-check.yml"
cmp -s .github/workflows/release.yml "$scratch/release-no-notes-check.yml" && {
    printf '%s\n' 'Notes-check control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'The publish job does not check the release notes' \
    .github/workflows/public-history.yml "$scratch/release-no-notes-check.yml" \
    .github/workflows/platforms.yml

# A missing, emptied or degraded input fails closed rather than printing
# "passed"; the platforms graph must keep all four of its jobs.
expect_workflow_refusal 1 "Could not read a workflow: $scratch/absent-platforms.yml" \
    .github/workflows/public-history.yml .github/workflows/release.yml \
    "$scratch/absent-platforms.yml"
for empty in public-history release platforms; do
    : >"$scratch/empty-$empty.yml"
    case $empty in
        public-history) empty_source=.github/workflows/public-history.yml ;;
        release) empty_source=.github/workflows/release.yml ;;
        platforms) empty_source=.github/workflows/platforms.yml ;;
    esac
    cmp -s "$empty_source" "$scratch/empty-$empty.yml" && {
        printf '%s\n' "Empty-input control changed nothing: $empty" >&2; exit 1; }
done
expect_workflow_refusal 1 "Could not read a workflow: $scratch/empty-public-history.yml" \
    "$scratch/empty-public-history.yml" .github/workflows/release.yml \
    .github/workflows/platforms.yml
expect_workflow_refusal 1 "Could not read a workflow: $scratch/empty-release.yml" \
    .github/workflows/public-history.yml "$scratch/empty-release.yml" \
    .github/workflows/platforms.yml
expect_workflow_refusal 1 "Could not read a workflow: $scratch/empty-platforms.yml" \
    .github/workflows/public-history.yml .github/workflows/release.yml \
    "$scratch/empty-platforms.yml"
sed '/^  windows:$/d' .github/workflows/platforms.yml >"$scratch/platforms-no-windows.yml"
cmp -s .github/workflows/platforms.yml "$scratch/platforms-no-windows.yml" && {
    printf '%s\n' 'Platforms-graph control changed nothing' >&2; exit 1; }
expect_workflow_refusal 1 'platforms.yml has no windows job' \
    .github/workflows/public-history.yml .github/workflows/release.yml \
    "$scratch/platforms-no-windows.yml"

# The drift job's guard, checkout, permissions and command, and the rollup's
# requirement on it, are each broken on a scratch copy. The tracked workflow is
# never edited.
platforms_source=.github/workflows/platforms.yml
expect_platforms_refusal() {
    platforms_message=$1
    platforms_file=$2
    cmp -s "$platforms_source" "$platforms_file" && {
        printf '%s\n' "Platforms control changed nothing: $platforms_file" >&2
        exit 1
    }
    expect_workflow_refusal 1 "$platforms_message" \
        .github/workflows/public-history.yml .github/workflows/release.yml \
        "$platforms_file"
}
awk '
    $0 == "  ruleset:" { inside = 1; next }
    inside && /^  [A-Za-z0-9_-]+:$/ { inside = 0 }
    inside { next }
    { print }
' "$platforms_source" >"$scratch/platforms-no-ruleset.yml"
expect_platforms_refusal 'platforms.yml has no ruleset job' \
    "$scratch/platforms-no-ruleset.yml"
sed "s/^    if: github.workflow == 'Platforms'\$/    if: github.event_name == 'workflow_dispatch'/" \
    "$platforms_source" >"$scratch/platforms-ruleset-guard.yml"
expect_platforms_refusal 'The ruleset job does not run only for the Platforms workflow' \
    "$scratch/platforms-ruleset-guard.yml"
awk '
    $0 == "  ruleset:" { inruleset = 1; print; next }
    inruleset && /^  [A-Za-z0-9_-]+:$/ { inruleset = 0 }
    inruleset && /^      - uses: actions\/checkout@/ { skip = 1 }
    inruleset && skip && /^          persist-credentials: false$/ { skip = 0; next }
    inruleset && skip { next }
    { print }
' "$platforms_source" >"$scratch/platforms-no-ruleset-checkout.yml"
expect_platforms_refusal 'The ruleset job does not check out the ruleset' \
    "$scratch/platforms-no-ruleset-checkout.yml"
awk '
    $0 == "  ruleset:" { inruleset = 1; print; next }
    inruleset && /^  [A-Za-z0-9_-]+:$/ { inruleset = 0 }
    inruleset && /^    permissions:$/ { skip = 1; next }
    inruleset && skip && /^      contents: read$/ { skip = 0; next }
    inruleset && skip { next }
    { print }
' "$platforms_source" >"$scratch/platforms-no-ruleset-permissions.yml"
expect_platforms_refusal 'The ruleset job does not narrow its permissions' \
    "$scratch/platforms-no-ruleset-permissions.yml"
sed 's|^      - run: tools/check-ruleset.sh --live "$GITHUB_REPOSITORY" .github/rulesets/main.json$|      - run: echo skipped|' \
    "$platforms_source" >"$scratch/platforms-no-live-comparison.yml"
expect_platforms_refusal 'The ruleset job does not run the live comparison' \
    "$scratch/platforms-no-live-comparison.yml"
sed 's/^    needs: \[changed, macos, windows, ruleset\]$/    needs: [changed, macos, windows]/' \
    "$platforms_source" >"$scratch/platforms-no-ruleset-needs.yml"
expect_platforms_refusal 'The platforms rollup does not require the ruleset job' \
    "$scratch/platforms-no-ruleset-needs.yml"
grep -vF '          RULESET: ${{ needs.ruleset.result }}' \
    "$platforms_source" >"$scratch/platforms-no-ruleset-result.yml"
expect_platforms_refusal 'The platforms rollup does not read the ruleset result' \
    "$scratch/platforms-no-ruleset-result.yml"
grep -vF '          [ "$WORKFLOW" != Platforms ] || [ "$RULESET" = success ]' \
    "$platforms_source" >"$scratch/platforms-no-ruleset-guard-line.yml"
expect_platforms_refusal 'The platforms rollup does not require the drift job on a direct run' \
    "$scratch/platforms-no-ruleset-guard-line.yml"
awk '/^on:$/ { print; print "  pull_request:"; next } { print }' \
    "$platforms_source" >"$scratch/platforms-pull-request.yml"
expect_platforms_refusal 'platforms.yml runs on pull_request' \
    "$scratch/platforms-pull-request.yml"

expect_workflow_refusal 2 'usage: tools/check-workflows.sh PUBLIC_HISTORY RELEASE PLATFORMS' \
    "$workflow_check"
printf '%s\n' 'Workflow controls passed'

# The checked-in ruleset is the single description of the required shape. The
# offline static projection is validated here; the live comparison runs only in
# the hosted drift job, because it needs the network and the repository
# identity. Each asserted field and fail-closed path gets its own mutation in
# the next block.
ruleset_check=$(pwd)/tools/check-ruleset.sh
expect_ruleset_pass() {
    status=0
    "$ruleset_check" "$@" >"$scratch/ruleset.log" 2>&1 || status=$?
    if [ "$status" -ne 0 ]; then
        cat "$scratch/ruleset.log" >&2
        printf '%s\n' "Ruleset check exited $status, expected 0" >&2
        exit 1
    fi
}
expect_ruleset_refusal() {
    want=$1
    message=$2
    shift 2
    status=0
    "$ruleset_check" "$@" >"$scratch/ruleset.log" 2>&1 || status=$?
    if [ "$status" -ne "$want" ] || ! grep -qF "$message" "$scratch/ruleset.log"; then
        cat "$scratch/ruleset.log" >&2
        printf '%s\n' "Ruleset check exited $status, expected $want: $message" >&2
        exit 1
    fi
}
expect_ruleset_pass --static .github/rulesets/main.json
if ! grep -qx 'Ruleset shape matches' "$scratch/ruleset.log"; then
    cat "$scratch/ruleset.log" >&2
    printf '%s\n' 'Ruleset check did not print the pass line' >&2
    exit 1
fi
projection_count=$("$ruleset_check" --project .github/rulesets/main.json | wc -l | tr -d ' ')
if [ "$projection_count" -ne 21 ]; then
    printf '%s\n' "Ruleset projection has $projection_count lines, expected 21" >&2
    exit 1
fi

# One mutation per asserted projection key and one per fail-closed case. Every
# copy is written under $scratch and guarded by a changed-nothing check, so a
# mutation that matches nothing fails the gate instead of proving the wrong
# thing. The tracked ruleset is never edited.
ruleset_source=.github/rulesets/main.json
expect_ruleset_shape_refusal() {
    ruleset_key=$1
    ruleset_file=$2
    cmp -s "$ruleset_source" "$ruleset_file" && {
        printf '%s\n' "Ruleset control changed nothing: $ruleset_file" >&2; exit 1; }
    expect_ruleset_refusal 1 "The ruleset shape differs: $ruleset_key" \
        --static "$ruleset_file"
}
# Delete a rule object with no parameters, from its opening brace to its close.
delete_ruleset_rule() {
    rule=$1
    out=$2
    start=$(awk -v want="      \"type\": \"$rule\"" \
        '$0 == want { print NR - 1; exit }' "$ruleset_source")
    [ -n "$start" ] || {
        printf '%s\n' "Ruleset control found no $rule rule" >&2
        exit 1
    }
    end=$(awk -v start="$start" \
        'NR > start && ($0 == "    }," || $0 == "    }") { print NR; exit }' \
        "$ruleset_source")
    [ -n "$end" ] || {
        printf '%s\n' "Ruleset control found no end of the $rule rule" >&2
        exit 1
    }
    awk -v start="$start" -v end="$end" 'NR < start || NR > end { print }' \
        "$ruleset_source" >"$out"
}
# Remove only the rule's type line, keeping its parameters, so the mutation
# isolates the rule line and the projection must report "rule".
delete_ruleset_type() {
    grep -vF "      \"type\": \"$1\"" "$ruleset_source"
}

sed 's/^  "name": "main",$/  "name": "other",/' \
    "$ruleset_source" >"$scratch/ruleset-name.json"
expect_ruleset_shape_refusal name "$scratch/ruleset-name.json"
sed 's/^  "target": "branch",$/  "target": "tag",/' \
    "$ruleset_source" >"$scratch/ruleset-target.json"
expect_ruleset_shape_refusal target "$scratch/ruleset-target.json"
sed 's/^  "enforcement": "disabled",$/  "enforcement": "active",/' \
    "$ruleset_source" >"$scratch/ruleset-enforcement.json"
expect_ruleset_shape_refusal enforcement "$scratch/ruleset-enforcement.json"
sed 's|^        "~DEFAULT_BRANCH"$|        "refs/heads/other"|' \
    "$ruleset_source" >"$scratch/ruleset-include.json"
expect_ruleset_shape_refusal include "$scratch/ruleset-include.json"
awk '$0 == "  \"bypass_actors\": []," {
        print "  \"bypass_actors\": ["
        print "    {"
        print "      \"actor_id\": 5,"
        print "      \"actor_type\": \"User\","
        print "      \"bypass_mode\": \"always\""
        print "    }"
        print "  ],"
        next
    }
    { print }' "$ruleset_source" >"$scratch/ruleset-bypass.json"
expect_ruleset_shape_refusal bypass_actors "$scratch/ruleset-bypass.json"
awk '$0 == "          \"squash\"" {
        print "          \"squash\","
        print "          \"merge\""
        next
    }
    { print }' "$ruleset_source" >"$scratch/ruleset-merge-methods.json"
expect_ruleset_shape_refusal pull_request.allowed_merge_methods \
    "$scratch/ruleset-merge-methods.json"
sed 's/^        "dismiss_stale_reviews_on_push": true,$/        "dismiss_stale_reviews_on_push": false,/' \
    "$ruleset_source" >"$scratch/ruleset-stale-reviews.json"
expect_ruleset_shape_refusal pull_request.dismiss_stale_reviews_on_push \
    "$scratch/ruleset-stale-reviews.json"
sed 's/^        "require_code_owner_review": false,$/        "require_code_owner_review": true,/' \
    "$ruleset_source" >"$scratch/ruleset-code-owner.json"
expect_ruleset_shape_refusal pull_request.require_code_owner_review \
    "$scratch/ruleset-code-owner.json"
sed 's/^        "require_extra_approval_for_unattributed_changes": false,$/        "require_extra_approval_for_unattributed_changes": true,/' \
    "$ruleset_source" >"$scratch/ruleset-extra-approval.json"
expect_ruleset_shape_refusal \
    pull_request.require_extra_approval_for_unattributed_changes \
    "$scratch/ruleset-extra-approval.json"
sed 's/^        "require_last_push_approval": false,$/        "require_last_push_approval": true,/' \
    "$ruleset_source" >"$scratch/ruleset-last-push.json"
expect_ruleset_shape_refusal pull_request.require_last_push_approval \
    "$scratch/ruleset-last-push.json"
sed 's/^        "required_approving_review_count": 0,$/        "required_approving_review_count": 1,/' \
    "$ruleset_source" >"$scratch/ruleset-review-count.json"
expect_ruleset_shape_refusal pull_request.required_approving_review_count \
    "$scratch/ruleset-review-count.json"
sed 's/^        "required_review_thread_resolution": false$/        "required_review_thread_resolution": true/' \
    "$ruleset_source" >"$scratch/ruleset-thread-resolution.json"
expect_ruleset_shape_refusal pull_request.required_review_thread_resolution \
    "$scratch/ruleset-thread-resolution.json"
sed 's/^        "strict_required_status_checks_policy": false,$/        "strict_required_status_checks_policy": true,/' \
    "$ruleset_source" >"$scratch/ruleset-strict.json"
expect_ruleset_shape_refusal required_status_checks.strict_required_status_checks_policy \
    "$scratch/ruleset-strict.json"
sed 's/^            "context": "gate",$/            "context": "other",/' \
    "$ruleset_source" >"$scratch/ruleset-context.json"
expect_ruleset_shape_refusal required_status_checks.context \
    "$scratch/ruleset-context.json"
sed 's/^            "integration_id": 15368$/            "integration_id": 1/' \
    "$ruleset_source" >"$scratch/ruleset-integration.json"
expect_ruleset_shape_refusal required_status_checks.integration_id \
    "$scratch/ruleset-integration.json"
delete_ruleset_rule required_linear_history "$scratch/ruleset-no-linear.json"
expect_ruleset_shape_refusal rule "$scratch/ruleset-no-linear.json"
delete_ruleset_rule deletion "$scratch/ruleset-no-deletion.json"
expect_ruleset_shape_refusal rule "$scratch/ruleset-no-deletion.json"
delete_ruleset_type pull_request >"$scratch/ruleset-no-pull-request.json"
expect_ruleset_shape_refusal rule "$scratch/ruleset-no-pull-request.json"
awk '$0 == "      \"exclude\": []" {
        print "      \"exclude\": ["
        print "        \"refs/heads/other\""
        print "      ]"
        next
    }
    { print }' "$ruleset_source" >"$scratch/ruleset-exclude.json"
expect_ruleset_shape_refusal exclude "$scratch/ruleset-exclude.json"
delete_ruleset_rule non_fast_forward "$scratch/ruleset-no-fast-forward.json"
expect_ruleset_shape_refusal rule "$scratch/ruleset-no-fast-forward.json"
delete_ruleset_type required_status_checks \
    >"$scratch/ruleset-no-status-checks.json"
expect_ruleset_shape_refusal rule "$scratch/ruleset-no-status-checks.json"

# The fail-closed paths: an absent, empty or truncated file, a duplicated key
# and every ambiguous invocation.
expect_ruleset_refusal 2 'Could not read the ruleset' \
    --static "$scratch/absent-ruleset.json"
: >"$scratch/empty-ruleset.json"
cmp -s "$ruleset_source" "$scratch/empty-ruleset.json" && {
    printf '%s\n' 'Ruleset control changed nothing: empty' >&2; exit 1; }
expect_ruleset_refusal 2 'Could not read the ruleset' \
    --static "$scratch/empty-ruleset.json"
head -n 5 "$ruleset_source" >"$scratch/truncated-ruleset.json"
cmp -s "$ruleset_source" "$scratch/truncated-ruleset.json" && {
    printf '%s\n' 'Ruleset control changed nothing: truncated' >&2; exit 1; }
expect_ruleset_refusal 2 'The ruleset JSON is not balanced' \
    --static "$scratch/truncated-ruleset.json"
awk '/^  "enforcement": "disabled",$/ {
        print
        print "  \"enforcement\": \"disabled\","
        next
    }
    { print }' "$ruleset_source" >"$scratch/duplicate-ruleset.json"
cmp -s "$ruleset_source" "$scratch/duplicate-ruleset.json" && {
    printf '%s\n' 'Ruleset control changed nothing: duplicate' >&2; exit 1; }
expect_ruleset_refusal 2 'The ruleset has a duplicate key: enforcement' \
    --static "$scratch/duplicate-ruleset.json"
ruleset_usage='usage: tools/check-ruleset.sh --static RULESET | --project RULESET | --compare PROJECTION RULESET | --live OWNER/REPO RULESET'
expect_ruleset_refusal 2 "$ruleset_usage" "$ruleset_check"
expect_ruleset_refusal 2 "$ruleset_usage" "$ruleset_check" --static
expect_ruleset_refusal 2 "$ruleset_usage" "$ruleset_check" --compare "$ruleset_source"
expect_ruleset_refusal 2 "$ruleset_usage" "$ruleset_check" --live

# The compare mode accepts the tracked projection, refuses a drifted value and
# a nonzero bypass count, accepts the unauthenticated bypass visibility gap
# with an explicit note, and fails closed on an unreadable projection.
"$ruleset_check" --project "$ruleset_source" >"$scratch/ruleset-live.txt"
expect_ruleset_pass --compare "$scratch/ruleset-live.txt" "$ruleset_source"
if ! grep -qx 'Live ruleset matches' "$scratch/ruleset.log"; then
    cat "$scratch/ruleset.log" >&2
    printf '%s\n' 'Ruleset compare did not print the pass line' >&2
    exit 1
fi
sed 's/^enforcement=disabled$/enforcement=active/' \
    "$scratch/ruleset-live.txt" >"$scratch/ruleset-live-enforcement.txt"
cmp -s "$scratch/ruleset-live.txt" "$scratch/ruleset-live-enforcement.txt" && {
    printf '%s\n' 'Ruleset control changed nothing: live-enforcement' >&2; exit 1; }
expect_ruleset_refusal 1 'The live ruleset differs: enforcement' \
    --compare "$scratch/ruleset-live-enforcement.txt" "$ruleset_source"
sed 's/^bypass_actors=0$/bypass_actors=1/' \
    "$scratch/ruleset-live.txt" >"$scratch/ruleset-live-bypass.txt"
cmp -s "$scratch/ruleset-live.txt" "$scratch/ruleset-live-bypass.txt" && {
    printf '%s\n' 'Ruleset control changed nothing: live-bypass' >&2; exit 1; }
expect_ruleset_refusal 1 'The live ruleset has a bypass actor' \
    --compare "$scratch/ruleset-live-bypass.txt" "$ruleset_source"
sed 's/^bypass_actors=0$/bypass_actors=unverifiable/' \
    "$scratch/ruleset-live.txt" >"$scratch/ruleset-live-unverifiable.txt"
cmp -s "$scratch/ruleset-live.txt" "$scratch/ruleset-live-unverifiable.txt" && {
    printf '%s\n' 'Ruleset control changed nothing: live-unverifiable' >&2; exit 1; }
expect_ruleset_pass --compare "$scratch/ruleset-live-unverifiable.txt" \
    "$ruleset_source"
if ! grep -qF 'Note: the live ruleset does not expose bypass_actors; the static check pins it empty' \
    "$scratch/ruleset.log"; then
    cat "$scratch/ruleset.log" >&2
    printf '%s\n' 'Ruleset compare did not print the bypass visibility note' >&2
    exit 1
fi
: >"$scratch/ruleset-empty-projection.txt"
cmp -s "$scratch/ruleset-live.txt" "$scratch/ruleset-empty-projection.txt" && {
    printf '%s\n' 'Ruleset control changed nothing: empty-projection' >&2; exit 1; }
expect_ruleset_refusal 2 'Could not read the live projection' \
    --compare "$scratch/ruleset-empty-projection.txt" "$ruleset_source"
printf '%s\n' 'Ruleset controls passed'

# The hosted qualification record is in the ignored planning tree, absent from
# a hosted checkout. The controls run everywhere against a synthetic record
# under $scratch; the real check runs only when the record exists. Every helper
# takes explicit arguments: $@ holds the compiler flags consumed by run_tests.
qualification_check=$(pwd)/tools/check-qualification-record.sh
expect_qualification_pass() {
    status=0
    "$qualification_check" "$@" >"$scratch/qualification.log" 2>&1 || status=$?
    if [ "$status" -ne 0 ]; then
        cat "$scratch/qualification.log" >&2
        printf '%s\n' "Qualification check exited $status, expected 0" >&2
        exit 1
    fi
}
expect_qualification_refusal() {
    want=$1
    message=$2
    shift 2
    status=0
    "$qualification_check" "$@" >"$scratch/qualification.log" 2>&1 || status=$?
    if [ "$status" -ne "$want" ] || ! grep -qF "$message" "$scratch/qualification.log"; then
        cat "$scratch/qualification.log" >&2
        printf '%s\n' "Qualification check exited $status, expected $want: $message" >&2
        exit 1
    fi
}
cat >"$scratch/qualification.md" <<'QUALIFICATION_EOF'
---
phase: 25-hosted-qualification-and-audit-records
revision: 0123456789abcdef0123456789abcdef01234567
authorized_by: maintainer
authorized_at: 2026-12-20
published: false
archive_sha256: abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789
retroarch_version: 1.18.0
push_run_id: 11111111111
dispatch_run_id: 22222222222
---

# Phase 25 - Hosted Qualification Record

The maintainer authorized the push of `main` and the `workflow_dispatch` of
`public-history.yml` on 2026-12-20. **v0.2.1 was not published.**

## Push run

- Run ID: 11111111111
- Event: push
- Revision: 0123456789abcdef0123456789abcdef01234567
- Preview: skipped (the preview runs only on workflow_dispatch on main)
- Artifacts: none

| Job | Conclusion |
| --- | --- |
| source-gate | success |

## Dispatch run

- Run ID: 22222222222
- Event: workflow_dispatch
- Revision: 0123456789abcdef0123456789abcdef01234567
- Preview: ran
- Archive: crimsonlad-linux-x86_64
- Archive SHA-256: abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789
- RetroArch version: 1.18.0

| Job | Conclusion |
| --- | --- |
| source-gate | success |
| Installed Linux x86-64 preview | success |
QUALIFICATION_EOF
expect_qualification_pass "$scratch/qualification.md"

# One mutation control per refusal. Each mutation runs on a copy under $scratch
# and is guarded by a changed-nothing check, so a mutation that matches nothing
# fails the gate instead of silently proving the wrong thing.
sed 's/^revision: .*/revision:/' "$scratch/qualification.md" >"$scratch/q-no-revision.md"
cmp -s "$scratch/qualification.md" "$scratch/q-no-revision.md" && {
    printf '%s\n' 'Qualification control changed nothing: no-revision' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record has no revision' \
    "$scratch/q-no-revision.md"

# A body line must not satisfy a frontmatter field: delete the frontmatter
# revision and add a same-named line in the body.
awk '
    NR == 1 && $0 == "---" { frontmatter = 1; print; next }
    frontmatter && $0 == "---" {
        frontmatter = 0; print; print ""
        print "revision: 0123456789abcdef0123456789abcdef01234567"; next }
    frontmatter && /^revision:/ { next }
    { print }
' "$scratch/qualification.md" >"$scratch/q-body-revision.md"
cmp -s "$scratch/qualification.md" "$scratch/q-body-revision.md" && {
    printf '%s\n' 'Qualification control changed nothing: body-revision' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record has no revision' \
    "$scratch/q-body-revision.md"

sed 's/^revision: .*/revision: 0123456789abcdef0123456789abcdef0123456/' \
    "$scratch/qualification.md" >"$scratch/q-short-revision.md"
cmp -s "$scratch/qualification.md" "$scratch/q-short-revision.md" && {
    printf '%s\n' 'Qualification control changed nothing: short-revision' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record revision is not a full SHA' \
    "$scratch/q-short-revision.md"

sed 's/^authorized_by: .*/authorized_by:/' "$scratch/qualification.md" \
    >"$scratch/q-no-authorization.md"
cmp -s "$scratch/qualification.md" "$scratch/q-no-authorization.md" && {
    printf '%s\n' 'Qualification control changed nothing: no-authorization' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record has no authorization' \
    "$scratch/q-no-authorization.md"

sed 's/^authorized_at: .*/authorized_at:/' "$scratch/qualification.md" \
    >"$scratch/q-no-auth-date.md"
cmp -s "$scratch/qualification.md" "$scratch/q-no-auth-date.md" && {
    printf '%s\n' 'Qualification control changed nothing: no-auth-date' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record has no authorization date' \
    "$scratch/q-no-auth-date.md"

sed 's/^published: false/published: true/' "$scratch/qualification.md" \
    >"$scratch/q-published-true.md"
cmp -s "$scratch/qualification.md" "$scratch/q-published-true.md" && {
    printf '%s\n' 'Qualification control changed nothing: published-true' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record does not state that v0.2.1 was not published' \
    "$scratch/q-published-true.md"

sed '/v0\.2\.1 was not published/d' "$scratch/qualification.md" \
    >"$scratch/q-not-published-removed.md"
cmp -s "$scratch/qualification.md" "$scratch/q-not-published-removed.md" && {
    printf '%s\n' 'Qualification control changed nothing: not-published-removed' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record does not state that v0.2.1 was not published' \
    "$scratch/q-not-published-removed.md"

sed 's/^archive_sha256: .*/archive_sha256:/' "$scratch/qualification.md" \
    >"$scratch/q-no-digest.md"
cmp -s "$scratch/qualification.md" "$scratch/q-no-digest.md" && {
    printf '%s\n' 'Qualification control changed nothing: no-digest' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record has no archive digest' \
    "$scratch/q-no-digest.md"

sed 's/^archive_sha256: .*/archive_sha256: abcdef0123456789abcdef0123456789abcdef0123456789abcdef012345678/' \
    "$scratch/qualification.md" >"$scratch/q-short-digest.md"
cmp -s "$scratch/qualification.md" "$scratch/q-short-digest.md" && {
    printf '%s\n' 'Qualification control changed nothing: short-digest' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record archive digest is not a SHA-256' \
    "$scratch/q-short-digest.md"

sed 's/^retroarch_version: .*/retroarch_version:/' "$scratch/qualification.md" \
    >"$scratch/q-no-retroarch.md"
cmp -s "$scratch/qualification.md" "$scratch/q-no-retroarch.md" && {
    printf '%s\n' 'Qualification control changed nothing: no-retroarch' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record has no RetroArch version' \
    "$scratch/q-no-retroarch.md"

sed 's/^push_run_id: .*/push_run_id:/' "$scratch/qualification.md" \
    >"$scratch/q-no-push-run.md"
cmp -s "$scratch/qualification.md" "$scratch/q-no-push-run.md" && {
    printf '%s\n' 'Qualification control changed nothing: no-push-run' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record has no push run' \
    "$scratch/q-no-push-run.md"

sed 's/^dispatch_run_id: .*/dispatch_run_id:/' "$scratch/qualification.md" \
    >"$scratch/q-no-dispatch-run.md"
cmp -s "$scratch/qualification.md" "$scratch/q-no-dispatch-run.md" && {
    printf '%s\n' 'Qualification control changed nothing: no-dispatch-run' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record has no dispatch run' \
    "$scratch/q-no-dispatch-run.md"

sed 's/^push_run_id: .*/push_run_id: notanumber/' "$scratch/qualification.md" \
    >"$scratch/q-push-not-number.md"
cmp -s "$scratch/qualification.md" "$scratch/q-push-not-number.md" && {
    printf '%s\n' 'Qualification control changed nothing: push-not-number' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record push run ID is not a number' \
    "$scratch/q-push-not-number.md"

sed 's/^dispatch_run_id: .*/dispatch_run_id: notanumber/' "$scratch/qualification.md" \
    >"$scratch/q-dispatch-not-number.md"
cmp -s "$scratch/qualification.md" "$scratch/q-dispatch-not-number.md" && {
    printf '%s\n' 'Qualification control changed nothing: dispatch-not-number' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record dispatch run ID is not a number' \
    "$scratch/q-dispatch-not-number.md"

sed 's/^dispatch_run_id: .*/dispatch_run_id: 11111111111/' "$scratch/qualification.md" \
    >"$scratch/q-equal-ids.md"
cmp -s "$scratch/qualification.md" "$scratch/q-equal-ids.md" && {
    printf '%s\n' 'Qualification control changed nothing: equal-ids' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record conflates the push and dispatch runs' \
    "$scratch/q-equal-ids.md"

sed 's/^- Run ID: 11111111111$/- Run ID: 99999999999/' "$scratch/qualification.md" \
    >"$scratch/q-section-id.md"
cmp -s "$scratch/qualification.md" "$scratch/q-section-id.md" && {
    printf '%s\n' 'Qualification control changed nothing: section-id' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record conflates the push and dispatch runs' \
    "$scratch/q-section-id.md"

sed '/^## Push run$/d' "$scratch/qualification.md" >"$scratch/q-no-push-heading.md"
cmp -s "$scratch/qualification.md" "$scratch/q-no-push-heading.md" && {
    printf '%s\n' 'Qualification control changed nothing: no-push-heading' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record has no push run' \
    "$scratch/q-no-push-heading.md"

sed '/^## Dispatch run$/d' "$scratch/qualification.md" >"$scratch/q-no-dispatch-heading.md"
cmp -s "$scratch/qualification.md" "$scratch/q-no-dispatch-heading.md" && {
    printf '%s\n' 'Qualification control changed nothing: no-dispatch-heading' >&2; exit 1; }
expect_qualification_refusal 1 'The qualification record has no dispatch run' \
    "$scratch/q-no-dispatch-heading.md"

sed 's/^- Event: push$/- Event: none/' "$scratch/qualification.md" \
    >"$scratch/q-push-no-event.md"
cmp -s "$scratch/qualification.md" "$scratch/q-push-no-event.md" && {
    printf '%s\n' 'Qualification control changed nothing: push-no-event' >&2; exit 1; }
expect_qualification_refusal 1 'The push run does not name the push event' \
    "$scratch/q-push-no-event.md"

sed 's/^- Event: workflow_dispatch$/- Event: none/' "$scratch/qualification.md" \
    >"$scratch/q-dispatch-no-event.md"
cmp -s "$scratch/qualification.md" "$scratch/q-dispatch-no-event.md" && {
    printf '%s\n' 'Qualification control changed nothing: dispatch-no-event' >&2; exit 1; }
expect_qualification_refusal 1 'The dispatch run does not name the dispatch event' \
    "$scratch/q-dispatch-no-event.md"

sed 's/^- Preview: skipped.*/- Preview: ran/' "$scratch/qualification.md" \
    >"$scratch/q-push-preview-ran.md"
cmp -s "$scratch/qualification.md" "$scratch/q-push-preview-ran.md" && {
    printf '%s\n' 'Qualification control changed nothing: push-preview-ran' >&2; exit 1; }
expect_qualification_refusal 1 'The push run claims the preview ran' \
    "$scratch/q-push-preview-ran.md"

sed 's/^- Preview: ran$/- Preview: skipped/' "$scratch/qualification.md" \
    >"$scratch/q-dispatch-preview-skipped.md"
cmp -s "$scratch/qualification.md" "$scratch/q-dispatch-preview-skipped.md" && {
    printf '%s\n' 'Qualification control changed nothing: dispatch-preview-skipped' >&2; exit 1; }
expect_qualification_refusal 1 'The dispatch run claims the preview was skipped' \
    "$scratch/q-dispatch-preview-skipped.md"

awk '
    $0 == "## Push run" { inside = 1; print; next }
    inside && /^## / { inside = 0 }
    inside && /^- Revision: / {
        sub(/^- Revision: .*/, "- Revision: fedcba9876543210fedcba9876543210fedcba98") }
    { print }
' "$scratch/qualification.md" >"$scratch/q-push-revision.md"
cmp -s "$scratch/qualification.md" "$scratch/q-push-revision.md" && {
    printf '%s\n' 'Qualification control changed nothing: push-revision' >&2; exit 1; }
expect_qualification_refusal 1 'The push run does not name the record revision' \
    "$scratch/q-push-revision.md"

awk '
    $0 == "## Dispatch run" { inside = 1; print; next }
    inside && /^## / { inside = 0 }
    inside && /^- Revision: / {
        sub(/^- Revision: .*/, "- Revision: fedcba9876543210fedcba9876543210fedcba98") }
    { print }
' "$scratch/qualification.md" >"$scratch/q-dispatch-revision.md"
cmp -s "$scratch/qualification.md" "$scratch/q-dispatch-revision.md" && {
    printf '%s\n' 'Qualification control changed nothing: dispatch-revision' >&2; exit 1; }
expect_qualification_refusal 1 'The dispatch run does not name the record revision' \
    "$scratch/q-dispatch-revision.md"

# The dispatch section's digest and version must match the frontmatter, so a
# contradictory digest or a missing evidence line is refused.
awk '
    $0 == "## Dispatch run" { inside = 1; print; next }
    inside && /^## / { inside = 0 }
    inside && /^- Archive SHA-256: / {
        sub(/^- Archive SHA-256: .*/, "- Archive SHA-256: 0000000000000000000000000000000000000000000000000000000000000000") }
    { print }
' "$scratch/qualification.md" >"$scratch/q-dispatch-digest-mismatch.md"
cmp -s "$scratch/qualification.md" "$scratch/q-dispatch-digest-mismatch.md" && {
    printf '%s\n' 'Qualification control changed nothing: dispatch-digest-mismatch' >&2; exit 1; }
expect_qualification_refusal 1 'The dispatch run does not name the record archive digest' \
    "$scratch/q-dispatch-digest-mismatch.md"

awk '
    $0 == "## Dispatch run" { inside = 1; print; next }
    inside && /^## / { inside = 0 }
    inside && /^- Archive SHA-256: / { next }
    { print }
' "$scratch/qualification.md" >"$scratch/q-dispatch-no-digest.md"
cmp -s "$scratch/qualification.md" "$scratch/q-dispatch-no-digest.md" && {
    printf '%s\n' 'Qualification control changed nothing: dispatch-no-digest' >&2; exit 1; }
expect_qualification_refusal 1 'The dispatch run does not name the record archive digest' \
    "$scratch/q-dispatch-no-digest.md"

awk '
    $0 == "## Dispatch run" { inside = 1; print; next }
    inside && /^## / { inside = 0 }
    inside && /^- RetroArch version: / { next }
    { print }
' "$scratch/qualification.md" >"$scratch/q-dispatch-no-retroarch.md"
cmp -s "$scratch/qualification.md" "$scratch/q-dispatch-no-retroarch.md" && {
    printf '%s\n' 'Qualification control changed nothing: dispatch-no-retroarch' >&2; exit 1; }
expect_qualification_refusal 1 'The dispatch run does not name the record RetroArch version' \
    "$scratch/q-dispatch-no-retroarch.md"

awk '
    $0 == "## Push run" { inside = 1; print; next }
    inside && /^## / { inside = 0 }
    inside && /^\| [^|]+ \| (success|skipped|failure|cancelled) \|/ { next }
    { print }
' "$scratch/qualification.md" >"$scratch/q-push-no-conclusions.md"
cmp -s "$scratch/qualification.md" "$scratch/q-push-no-conclusions.md" && {
    printf '%s\n' 'Qualification control changed nothing: push-no-conclusions' >&2; exit 1; }
expect_qualification_refusal 1 'The push run has no per-job conclusions' \
    "$scratch/q-push-no-conclusions.md"

awk '
    $0 == "## Dispatch run" { inside = 1; print; next }
    inside && /^## / { inside = 0 }
    inside && /^\| [^|]+ \| (success|skipped|failure|cancelled) \|/ { next }
    { print }
' "$scratch/qualification.md" >"$scratch/q-dispatch-no-conclusions.md"
cmp -s "$scratch/qualification.md" "$scratch/q-dispatch-no-conclusions.md" && {
    printf '%s\n' 'Qualification control changed nothing: dispatch-no-conclusions' >&2; exit 1; }
expect_qualification_refusal 1 'The dispatch run has no per-job conclusions' \
    "$scratch/q-dispatch-no-conclusions.md"

# A failed source gate and a fully cancelled dispatch section are not
# qualification evidence, even though they carry conclusion rows.
awk '
    $0 == "## Push run" { inside = 1; print; next }
    inside && /^## / { inside = 0 }
    inside && /^\| source-gate \| success \|/ {
        sub(/\| success \|/, "| failure |") }
    { print }
' "$scratch/qualification.md" >"$scratch/q-push-gate-failure.md"
cmp -s "$scratch/qualification.md" "$scratch/q-push-gate-failure.md" && {
    printf '%s\n' 'Qualification control changed nothing: push-gate-failure' >&2; exit 1; }
expect_qualification_refusal 1 'The push run records a failed or cancelled job' \
    "$scratch/q-push-gate-failure.md"

awk '
    $0 == "## Dispatch run" { inside = 1; print; next }
    inside && /^## / { inside = 0 }
    inside { gsub(/success|skipped/, "cancelled") }
    { print }
' "$scratch/qualification.md" >"$scratch/q-dispatch-cancelled.md"
cmp -s "$scratch/qualification.md" "$scratch/q-dispatch-cancelled.md" && {
    printf '%s\n' 'Qualification control changed nothing: dispatch-cancelled' >&2; exit 1; }
expect_qualification_refusal 1 'The dispatch run records a failed or cancelled job' \
    "$scratch/q-dispatch-cancelled.md"

expect_qualification_refusal 2 'Could not read the qualification record' \
    "$scratch/absent-qualification.md"
expect_qualification_refusal 2 'usage: tools/check-qualification-record.sh RECORD'

printf '%s\n' 'Qualification controls passed'

if [ -f .planning/phases/25-hosted-qualification-and-audit-records/25-QUALIFICATION.md ]; then
    "$qualification_check" \
        .planning/phases/25-hosted-qualification-and-audit-records/25-QUALIFICATION.md
else
    printf '%s\n' 'No qualification record in this checkout; record check skipped'
fi

# The v0.13 archive and its requirements are in the ignored planning tree,
# absent from a hosted checkout. The controls run everywhere against a
# synthetic fixture under $scratch; the real check runs only when the archive
# exists. Every helper takes explicit arguments: $@ holds the compiler flags.
records_check=$(pwd)/tools/check-records.sh
expect_records_pass() {
    status=0
    "$records_check" "$@" >"$scratch/records.log" 2>&1 || status=$?
    if [ "$status" -ne 0 ]; then
        cat "$scratch/records.log" >&2
        printf '%s\n' "Records check exited $status, expected 0" >&2
        exit 1
    fi
}
expect_records_refusal() {
    want=$1
    message=$2
    shift 2
    status=0
    "$records_check" "$@" >"$scratch/records.log" 2>&1 || status=$?
    if [ "$status" -ne "$want" ] || ! grep -qF "$message" "$scratch/records.log"; then
        cat "$scratch/records.log" >&2
        printf '%s\n' "Records check exited $status, expected $want: $message" >&2
        exit 1
    fi
}

# A self-contained synthetic archive and requirements table, using the directory
# names tools/check-records.sh resolves. AA-01 and AA-03 are both Complete for
# Phase 19, so removing one leaves a non-empty list and reaches the missing-ID
# refusal; AA-02 is Deferred, so listing it must be refused as not-complete.
records_base=$scratch/records-base
mkdir -p "$records_base/19-es-de-route-and-archive" \
    "$records_base/20-built-in-deck-controls-and-quit" \
    "$records_base/21-deck-qualification-and-release"
cat >"$scratch/records-requirements.md" <<'RECORDS_REQUIREMENTS_EOF'
# Synthetic requirements

## Traceability

| Requirement | Phase | Status |
| --- | --- | --- |
| AA-01 | Phase 19 | Complete |
| AA-03 | Phase 19 | Complete |
| AA-02 | Phase 19 | Deferred (999.8) |
| BB-01 | Phase 20 | Complete |
| CC-01 | Phase 21 | Complete |
RECORDS_REQUIREMENTS_EOF
printf '%s\n' '---' 'status: validated' '---' \
    >"$records_base/19-es-de-route-and-archive/19-VALIDATION.md"
printf '%s\n' '---' 'status: validated' '---' \
    >"$records_base/20-built-in-deck-controls-and-quit/20-VALIDATION.md"
printf '%s\n' '---' 'status: validated' '---' \
    >"$records_base/21-deck-qualification-and-release/21-VALIDATION.md"
printf '%s\n' 'requirements-completed: [AA-01, AA-03]' \
    >"$records_base/19-es-de-route-and-archive/19-SUMMARY.md"
printf '%s\n' 'requirements-completed: [BB-01]' \
    >"$records_base/20-built-in-deck-controls-and-quit/20-SUMMARY.md"
printf '%s\n' 'requirements-completed: [CC-01]' \
    >"$records_base/21-deck-qualification-and-release/21-SUMMARY.md"
expect_records_pass "$records_base" "$scratch/records-requirements.md"
if ! grep -qx 'v0.13 records passed' "$scratch/records.log"; then
    cat "$scratch/records.log" >&2
    printf '%s\n' 'Records pass control did not print the pass line' >&2
    exit 1
fi

# One control per refusal. Each mutation runs on a copy under $scratch and is
# guarded by a changed-nothing check, so a mutation that matches nothing fails
# the gate instead of silently proving the wrong thing.
cp -R "$records_base" "$scratch/records-no-validation"
rm -- "$scratch/records-no-validation/19-es-de-route-and-archive/19-VALIDATION.md"
if [ ! -f "$records_base/19-es-de-route-and-archive/19-VALIDATION.md" ] ||
    [ -f "$scratch/records-no-validation/19-es-de-route-and-archive/19-VALIDATION.md" ]; then
    printf '%s\n' 'Records control changed nothing: no-validation' >&2
    exit 1
fi
expect_records_refusal 1 'Phase 19 has no validation record' \
    "$scratch/records-no-validation" "$scratch/records-requirements.md"

cp -R "$records_base" "$scratch/records-no-summary"
rm -- "$scratch/records-no-summary/19-es-de-route-and-archive/19-SUMMARY.md"
if [ ! -f "$records_base/19-es-de-route-and-archive/19-SUMMARY.md" ] ||
    [ -f "$scratch/records-no-summary/19-es-de-route-and-archive/19-SUMMARY.md" ]; then
    printf '%s\n' 'Records control changed nothing: no-summary' >&2
    exit 1
fi
expect_records_refusal 1 'Phase 19 has no summary' \
    "$scratch/records-no-summary" "$scratch/records-requirements.md"

cp -R "$records_base" "$scratch/records-no-status"
sed '/^status: /d' "$records_base/19-es-de-route-and-archive/19-VALIDATION.md" \
    >"$scratch/records-no-status/19-es-de-route-and-archive/19-VALIDATION.md"
cmp -s "$records_base/19-es-de-route-and-archive/19-VALIDATION.md" \
    "$scratch/records-no-status/19-es-de-route-and-archive/19-VALIDATION.md" && {
    printf '%s\n' 'Records control changed nothing: no-status' >&2; exit 1; }
expect_records_refusal 1 'Phase 19 validation record has no status' \
    "$scratch/records-no-status" "$scratch/records-requirements.md"

cp -R "$records_base" "$scratch/records-draft"
sed 's/^status: validated$/status: draft/' \
    "$records_base/19-es-de-route-and-archive/19-VALIDATION.md" \
    >"$scratch/records-draft/19-es-de-route-and-archive/19-VALIDATION.md"
cmp -s "$records_base/19-es-de-route-and-archive/19-VALIDATION.md" \
    "$scratch/records-draft/19-es-de-route-and-archive/19-VALIDATION.md" && {
    printf '%s\n' 'Records control changed nothing: draft' >&2; exit 1; }
expect_records_refusal 1 'Phase 19 validation record is a draft' \
    "$scratch/records-draft" "$scratch/records-requirements.md"

cp -R "$records_base" "$scratch/records-pending"
sed 's/^status: validated$/status: pending/' \
    "$records_base/19-es-de-route-and-archive/19-VALIDATION.md" \
    >"$scratch/records-pending/19-es-de-route-and-archive/19-VALIDATION.md"
cmp -s "$records_base/19-es-de-route-and-archive/19-VALIDATION.md" \
    "$scratch/records-pending/19-es-de-route-and-archive/19-VALIDATION.md" && {
    printf '%s\n' 'Records control changed nothing: pending' >&2; exit 1; }
expect_records_refusal 1 'Phase 19 validation record is not validated' \
    "$scratch/records-pending" "$scratch/records-requirements.md"

cp -R "$records_base" "$scratch/records-empty-ids"
sed 's/^requirements-completed: .*/requirements-completed: []/' \
    "$records_base/19-es-de-route-and-archive/19-SUMMARY.md" \
    >"$scratch/records-empty-ids/19-es-de-route-and-archive/19-SUMMARY.md"
cmp -s "$records_base/19-es-de-route-and-archive/19-SUMMARY.md" \
    "$scratch/records-empty-ids/19-es-de-route-and-archive/19-SUMMARY.md" && {
    printf '%s\n' 'Records control changed nothing: empty-ids' >&2; exit 1; }
expect_records_refusal 1 'Phase 19 summary has no requirement IDs' \
    "$scratch/records-empty-ids" "$scratch/records-requirements.md"

cp -R "$records_base" "$scratch/records-unknown-id"
sed 's/^requirements-completed: \[AA-01, AA-03\]$/requirements-completed: [AA-01, AA-03, FOO-99]/' \
    "$records_base/19-es-de-route-and-archive/19-SUMMARY.md" \
    >"$scratch/records-unknown-id/19-es-de-route-and-archive/19-SUMMARY.md"
cmp -s "$records_base/19-es-de-route-and-archive/19-SUMMARY.md" \
    "$scratch/records-unknown-id/19-es-de-route-and-archive/19-SUMMARY.md" && {
    printf '%s\n' 'Records control changed nothing: unknown-id' >&2; exit 1; }
expect_records_refusal 1 'Phase 19 summary names an unknown requirement: FOO-99' \
    "$scratch/records-unknown-id" "$scratch/records-requirements.md"

# A `*` in the summary is compared literally, not pathname-expanded into a
# host file, so the diagnostic names the offending ID.
cp -R "$records_base" "$scratch/records-glob-id"
sed 's/^requirements-completed: \[AA-01, AA-03\]$/requirements-completed: [*, AA-03]/' \
    "$records_base/19-es-de-route-and-archive/19-SUMMARY.md" \
    >"$scratch/records-glob-id/19-es-de-route-and-archive/19-SUMMARY.md"
cmp -s "$records_base/19-es-de-route-and-archive/19-SUMMARY.md" \
    "$scratch/records-glob-id/19-es-de-route-and-archive/19-SUMMARY.md" && {
    printf '%s\n' 'Records control changed nothing: glob-id' >&2; exit 1; }
expect_records_refusal 1 'Phase 19 summary names an unknown requirement: *' \
    "$scratch/records-glob-id" "$scratch/records-requirements.md"

# A Complete row whose ID fails the requirement format is refused as a
# malformed traceability rather than making the summary unsatisfiable.
awk '{ print }
    /^\| AA-01 \| Phase 19 \| Complete \|$/ {
        print "| esde-01 | Phase 19 | Complete |" }' \
    "$scratch/records-requirements.md" >"$scratch/records-requirements-malformed.md"
cmp -s "$scratch/records-requirements.md" "$scratch/records-requirements-malformed.md" && {
    printf '%s\n' 'Records control changed nothing: malformed-complete' >&2; exit 1; }
expect_records_refusal 1 'The v0.13 traceability has a malformed Complete requirement: esde-01' \
    "$records_base" "$scratch/records-requirements-malformed.md"

cp -R "$records_base" "$scratch/records-deferred-id"
sed 's/^requirements-completed: \[AA-01, AA-03\]$/requirements-completed: [AA-01, AA-02, AA-03]/' \
    "$records_base/19-es-de-route-and-archive/19-SUMMARY.md" \
    >"$scratch/records-deferred-id/19-es-de-route-and-archive/19-SUMMARY.md"
cmp -s "$records_base/19-es-de-route-and-archive/19-SUMMARY.md" \
    "$scratch/records-deferred-id/19-es-de-route-and-archive/19-SUMMARY.md" && {
    printf '%s\n' 'Records control changed nothing: deferred-id' >&2; exit 1; }
expect_records_refusal 1 'Phase 19 summary lists AA-02, which the traceability does not mark complete for Phase 19' \
    "$scratch/records-deferred-id" "$scratch/records-requirements.md"

cp -R "$records_base" "$scratch/records-missing-id"
sed 's/^requirements-completed: \[AA-01, AA-03\]$/requirements-completed: [AA-03]/' \
    "$records_base/19-es-de-route-and-archive/19-SUMMARY.md" \
    >"$scratch/records-missing-id/19-es-de-route-and-archive/19-SUMMARY.md"
cmp -s "$records_base/19-es-de-route-and-archive/19-SUMMARY.md" \
    "$scratch/records-missing-id/19-es-de-route-and-archive/19-SUMMARY.md" && {
    printf '%s\n' 'Records control changed nothing: missing-id' >&2; exit 1; }
expect_records_refusal 1 'Phase 19 summary does not list AA-01' \
    "$scratch/records-missing-id" "$scratch/records-requirements.md"

expect_records_refusal 2 'Could not read the v0.13 archive: <path>' \
    "$scratch/absent-records-archive" "$scratch/records-requirements.md"
expect_records_refusal 2 'Could not read the v0.13 requirements' \
    "$records_base" "$scratch/absent-records-requirements.md"
expect_records_refusal 2 'usage: tools/check-records.sh ARCHIVE REQUIREMENTS'
printf '%s\n' 'Records controls passed'

if [ -d .planning/milestones/v0.13-phases ]; then
    "$records_check" .planning/milestones/v0.13-phases \
        .planning/milestones/v0.13-REQUIREMENTS.md
else
    printf '%s\n' 'No v0.13 archive in this checkout; records check skipped'
fi

# Every shell entry point must parse. A broken script must be refused.
for script in tools/*.sh; do
    sh -n "$script"
done
printf '%s\n' 'if true; then' >"$scratch/broken.sh"
if sh -n "$scratch/broken.sh" 2>/dev/null; then
    printf '%s\n' 'Shell syntax check accepted a broken script' >&2
    exit 1
fi
printf '%s\n' 'Shell syntax passed'

# The ES-DE custom system must name the packaged core, the ROM placeholder and
# no host path. Each authored mutation must be refused on its own.
"$compiler" "$@" tools/check-esde.c -o "$scratch/check-esde"
"$scratch/check-esde" esde/es_systems.xml crimsonlad_libretro.so
expect_esde_refusal() {
    sed "$1" esde/es_systems.xml >"$scratch/es_systems.xml"
    if cmp -s esde/es_systems.xml "$scratch/es_systems.xml"; then
        printf '%s\n' "ES-DE control changed nothing: $1" >&2
        exit 1
    fi
    if "$scratch/check-esde" "$scratch/es_systems.xml" crimsonlad_libretro.so \
        >"$scratch/esde.log" 2>&1; then
        cat "$scratch/esde.log" >&2
        printf '%s\n' "ES-DE control was accepted: $1" >&2
        exit 1
    fi
}
expect_esde_refusal 's|<name>virtualboy</name>|<name>virtualboy_other</name>|'
expect_esde_refusal 's|<command label="CrimsonLad">%EMULATOR_RETROARCH% -L %CORE_RETROARCH%/crimsonlad_libretro.so %ROM%</command>|<command label="CrimsonLad">%EMULATOR_RETROARCH% -L %CORE_RETROARCH%/crimsonlad_libretro.so</command>|'
expect_esde_refusal 's|crimsonlad_libretro.so|absent_libretro.so|'
expect_esde_refusal 's|<path>%ROMPATH%/virtualboy</path>|<path>/home/deck/roms</path>|'
expect_esde_refusal 's|</system>||'
expect_esde_refusal 's|</system>|<loadExclusive/></system>|'
expect_esde_refusal 's|<extension>.*</extension>|<extension>.bin .zip</extension>|'
expect_esde_refusal 's|<theme>virtualboy</theme>|<theme>other</theme>|'
expect_esde_refusal 's|<command label="CrimsonLad">|<command>|'
printf '%s\n' 'ES-DE custom system controls refused'

# Run the replay probe and require an exit status.
expect_replay() {
    want=$1
    shift
    status=0
    "$scratch/replay" "$@" >"$scratch/replay.log" 2>&1 || status=$?
    if [ "$status" -ne "$want" ]; then
        cat "$scratch/replay.log" >&2
        printf '%s\n' "Replay probe exited $status, expected $want" >&2
        exit 1
    fi
}
expect_replay_output() {
    if ! grep -q "$1" "$scratch/replay.log"; then
        cat "$scratch/replay.log" >&2
        printf '%s\n' "Replay probe did not report: $1" >&2
        exit 1
    fi
}
check_replay() {
    "$scratch/make-diagnostic" "$scratch/diagnostic.vb"
    expect_replay 0 "$scratch/diagnostic.vb" 1000000
    expect_replay_output 'guest budget exhausted'
    head -c 1024 /dev/zero | LC_ALL=C tr '\0' '\377' >"$scratch/stop.vb"
    expect_replay 2 "$scratch/stop.vb" 1000000
    expect_replay_output 'unsupported guest opcode at PC=fffffff0'
    expect_replay 1 "$scratch/absent-cartridge.vb" 1000000
    if grep -qF -e absent-cartridge -e "$scratch" "$scratch/replay.log"; then
        printf '%s\n' 'Replay probe printed a path' >&2
        exit 1
    fi
    for budget in 0 12x 4294967296; do
        expect_replay 1 "$scratch/diagnostic.vb" "$budget"
    done
    printf '%s\n' 'Replay probe checks passed'
}

# Run the picture checker and require an exit status and a message.
expect_picture() {
    want=$1
    message=$2
    shift 2
    status=0
    "$scratch/check-picture" "$@" >"$scratch/picture.log" 2>&1 || status=$?
    if [ "$status" -ne "$want" ] || ! grep -q "$message" "$scratch/picture.log"; then
        cat "$scratch/picture.log" >&2
        printf '%s\n' "Picture checker exited $status, expected $want: $message" >&2
        exit 1
    fi
}
# The expectation describes the cells of the authored pad cartridge only.
check_picture() {
    "$scratch/make-pad-witness" positive "$scratch/pad.vb"
    printf '%s\n' 'budget 10' 'press 10' 'after_press 20' 'hold 60' 'after_hold 20' \
        'picture 256 64 64 263 71 058a703da34ed325' \
        'up 64 64 64 71 71 64 96 64 103 71' \
        'down 64 128 64 135 71 64 160 64 167 71' \
        'left 64 192 64 199 71 64 224 64 231 71' \
        'right 64 256 64 263 71 64 288 64 295 71' >"$scratch/pad.expect"
    expect_picture 0 'picture check passed' "$scratch/pad.vb" "$scratch/pad.expect"
    cat "$scratch/picture.log"
    for direction in up down left right; do
        if ! grep -q "^$direction hold: frames=60 " "$scratch/picture.log"; then
            printf '%s\n' "Picture checker did not report the $direction hold" >&2
            exit 1
        fi
    done
    if grep -qF -e "$scratch" "$scratch/picture.log"; then
        printf '%s\n' 'Picture checker printed a path' >&2
        exit 1
    fi
    sed 's/^picture 256 /picture 255 /' "$scratch/pad.expect" >"$scratch/lit.expect"
    expect_picture 2 'picture does not match' "$scratch/pad.vb" "$scratch/lit.expect"
    # The same lit region with another hash: only the hash can reject it.
    sed 's/058a703da34ed325$/058a703da34ed326/' "$scratch/pad.expect" >"$scratch/hash.expect"
    expect_picture 2 'picture does not match' "$scratch/pad.vb" "$scratch/hash.expect"
    sed -e 's/^up /was_up /' -e 's/^down /up /' -e 's/^was_up /down /' \
        "$scratch/pad.expect" >"$scratch/swapped.expect"
    expect_picture 2 'up change does not match' "$scratch/pad.vb" "$scratch/swapped.expect"
    printf '%s\n' 'Picture checker controls passed'
    check_picture_failures
}

# Each way a picture can fail has its own authored cartridge and message.
expect_failing_variant() {
    "$scratch/make-pad-witness" "$1" "$scratch/$1.vb"
    expect_picture 2 "$2" "$scratch/$1.vb" "$scratch/pad.expect"
}
# The held variants must get past every press and fail in a hold.
require_presses_passed() {
    if ! grep -q '^right press:' "$scratch/picture.log"; then
        cat "$scratch/picture.log" >&2
        printf '%s\n' 'Picture checker failed before the holds' >&2
        exit 1
    fi
}
check_picture_failures() {
    expect_failing_variant blank 'blank picture'
    expect_failing_variant uniform 'blank picture'
    sed 's/^budget 10$/budget 2/' "$scratch/pad.expect" >"$scratch/short.expect"
    expect_picture 2 'blank picture' "$scratch/pad.vb" "$scratch/short.expect"
    expect_failing_variant drift 'picture changed without input'
    expect_failing_variant held-stop 'guest stopped'
    require_presses_passed
    expect_failing_variant held-restless 'up did not settle'
    require_presses_passed
    # A press longer than the variant's delay starts the blinking cell, which
    # is dark again when the change is measured. The press stage must fail.
    sed 's/^press 10$/press 40/' "$scratch/pad.expect" >"$scratch/long-press.expect"
    expect_picture 2 'up did not settle' "$scratch/held-restless.vb" "$scratch/long-press.expect"
    if grep -q '^up hold:' "$scratch/picture.log"; then
        cat "$scratch/picture.log" >&2
        printf '%s\n' 'Picture checker let a restless press reach the holds' >&2
        exit 1
    fi
    expect_failing_variant flicker 'picture not steady'
    # A cartridge that ignores Up fails the authored expectation, and an
    # expectation that states no change for Up is refused.
    expect_failing_variant dead-up 'up change does not match'
    sed 's/^up .*/up 0 0 0 0 0 0 0 0 0 0/' "$scratch/pad.expect" >"$scratch/dead.expect"
    expect_picture 1 'Bad expectation' "$scratch/dead-up.vb" "$scratch/dead.expect"
    printf '%s\n' 'Picture checker failure controls passed'
    check_picture_watchdog
    check_picture_refusals
}

# The watchdog must say so. Signal a long run once it has printed its first
# line, instead of waiting for the alarm.
check_picture_watchdog() {
    sed -e 's/^hold 60$/hold 10000/' -e 's/^after_hold 20$/after_hold 10000/' \
        "$scratch/pad.expect" >"$scratch/slow.expect"
    "$scratch/check-picture" "$scratch/pad.vb" "$scratch/slow.expect" \
        >"$scratch/picture.log" 2>&1 &
    checker=$!
    waited=0
    until grep -q '^picture:' "$scratch/picture.log" || [ "$waited" -ge 60 ]; do
        sleep 1
        waited=$((waited + 1))
    done
    kill -ALRM "$checker" || true
    status=0
    wait "$checker" || status=$?
    if [ "$status" -ne 2 ] || ! grep -q '^picture check timed out$' "$scratch/picture.log"; then
        cat "$scratch/picture.log" >&2
        printf '%s\n' "Picture checker exited $status, expected 2: picture check timed out" >&2
        exit 1
    fi
    printf '%s\n' 'Picture checker watchdog control passed'
}

# Every refusal rule of the expectation parser, each broken alone, then the
# accepted forms and the file and argument refusals.
refuse_file() {
    expect_picture 1 'Bad expectation' "$scratch/pad.vb" "$scratch/bad.expect"
}
# Change the authored expectation with a sed script that must have an effect.
refuse_edit() {
    sed "$@" "$scratch/pad.expect" >"$scratch/bad.expect"
    if cmp -s "$scratch/pad.expect" "$scratch/bad.expect"; then
        printf '%s\n' "Parser control changed nothing: $*" >&2
        exit 1
    fi
    refuse_file
}
# Append one line, after removing the line for a key if one is named.
refuse_line() {
    { sed "/^$1 /d" "$scratch/pad.expect"; printf "$2\n"; } >"$scratch/bad.expect"
    refuse_file
}
# A file or argument refusal must not repeat a path or a file name.
expect_pathless() {
    expect_picture 1 "$@"
    if grep -qF -e "$scratch" -e absent- -e short.vb "$scratch/picture.log"; then
        printf '%s\n' 'Picture checker printed a path' >&2
        exit 1
    fi
}
check_picture_refusals() {
    # Keys: an unknown one, a repeated one and a missing one. No line is named
    # "unknown", so the first two only append.
    refuse_line unknown 'unknown 1'
    refuse_line unknown 'press 10'
    refuse_edit '/^hold /d'
    # Integers.
    refuse_edit 's/^budget 10$/budget 0/'
    refuse_edit 's/^budget 10$/budget 10001/'
    refuse_edit 's/^after_press 20$/after_press 1/'
    refuse_edit 's/^after_hold 20$/after_hold 1/'
    refuse_edit 's/^press 10$/press +10/'
    refuse_edit 's/^press 10$/press 10x/'
    # Field counts.
    refuse_edit 's/^press 10$/press/'
    refuse_edit 's/^press 10$/press 10 1/'
    refuse_edit 's/^picture .*/& 1/'
    refuse_edit 's/^up .*/& 1/'
    refuse_edit 's/^\(up .*\) [0-9]*$/\1/'
    # Ranges.
    refuse_edit 's/^picture 256 /picture 86017 /'
    refuse_edit 's/^\(picture 256 64 64\) 263 /\1 384 /'
    refuse_edit 's/^\(picture 256 64 64 263\) 71 /\1 224 /'
    # Corner order.
    refuse_edit 's/^picture 256 64 64 263 /picture 256 264 64 263 /'
    refuse_edit 's/^picture 256 64 64 /picture 256 64 72 /'
    refuse_edit 's/^\(up 64 64 64 71 71 64\) 96 64 103 /\1 103 64 96 /'
    # An empty set has no box.
    refuse_edit 's/^up 64 /up 0 /'
    # Hash digits.
    refuse_edit 's/058a703da34ed325$/058a703da34ed32/'
    refuse_edit 's/058a703da34ed325$/058a703da34ed3255/'
    refuse_edit 's/058a703da34ed325$/058a703da34ed32g/'
    # Line length and bytes. The zero-padded value and the zero byte would
    # read as "press 10" without their own rules.
    refuse_line press "press 10$(printf '%130s' '')"
    refuse_line press "press $(printf '%0122d' 10)" # 128 bytes, one too many.
    refuse_line press 'press 10\000'
    printf '%s\n' 'Bad expectation controls refused'

    # Accepted forms: any line order, and an empty set with a zero box.
    sed '1!G;h;$!d' "$scratch/pad.expect" >"$scratch/reversed.expect"
    expect_picture 0 'picture check passed' "$scratch/pad.vb" "$scratch/reversed.expect"
    sed 's/^up 64 64 64 71 71 /up 0 0 0 0 0 /' "$scratch/pad.expect" >"$scratch/empty.expect"
    expect_picture 2 'up change does not match' "$scratch/pad.vb" "$scratch/empty.expect"

    # Files and arguments.
    expect_pathless 'Could not read the cartridge' \
        "$scratch/absent-cartridge.vb" "$scratch/pad.expect"
    head -c 16 /dev/zero >"$scratch/short.vb"
    expect_pathless 'Cartridge refused' "$scratch/short.vb" "$scratch/pad.expect"
    head -c 16777217 /dev/zero >"$scratch/long.vb"
    expect_pathless 'Could not read the cartridge' "$scratch/long.vb" "$scratch/pad.expect"
    expect_pathless 'Could not read the expectation' \
        "$scratch/pad.vb" "$scratch/absent-expectation"
    expect_pathless 'usage: check-picture ROM EXPECTATION' "$scratch/pad.vb"
    printf '%s\n' 'Picture checker refusal controls passed'
}

# Build and run every test with the given compiler flags.
run_tests() {
    "$compiler" "$@" src/machine.c src/devices.c tests/witness.c -o "$scratch/witness"
    "$scratch/witness"
    "$compiler" "$@" src/machine.c src/devices.c tests/shr.c -o "$scratch/shr"
    "$scratch/shr"
    "$compiler" "$@" src/machine.c src/devices.c tests/shl.c -o "$scratch/shl"
    "$scratch/shl"
    "$compiler" "$@" src/machine.c src/devices.c tests/cpu.c -o "$scratch/cpu"
    "$scratch/cpu"
    "$compiler" "$@" src/machine.c src/devices.c tests/display.c -o "$scratch/display"
    "$scratch/display"
    "$compiler" "$@" src/machine.c src/devices.c fixtures/diagnostic.c tests/devices.c -o "$scratch/devices"
    "$scratch/devices"
    "$compiler" "$@" src/machine.c src/devices.c src/libretro.c \
        fixtures/diagnostic.c fixtures/witness-cart.c tests/libretro.c -o "$scratch/libretro"
    "$scratch/libretro"
    "$compiler" "$@" src/machine.c src/devices.c tools/replay.c -o "$scratch/replay"
    "$compiler" "$@" fixtures/diagnostic.c tools/make-diagnostic.c -o "$scratch/make-diagnostic"
    check_replay
    "$compiler" "$@" fixtures/witness-cart.c tests/make-pad-witness.c -o "$scratch/make-pad-witness"
    "$compiler" "$@" src/machine.c src/devices.c src/libretro.c tools/check-picture.c \
        -o "$scratch/check-picture"
    check_picture
}
run_tests "$@" -O2
# UBSan reports and exits 0 unless recovery is off.
sanitize='-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all'
# A sanitizer abort must not pass for a status that a test expects, such as 1.
export ASAN_OPTIONS=abort_on_error=0:exitcode=99
export UBSAN_OPTIONS=abort_on_error=0:exitcode=99
export LSAN_OPTIONS=exitcode=99
# shellcheck disable=SC2086 # The flags are separate words.
run_tests "$@" $sanitize

# A sanitizer that reports nothing would pass any test. Each authored fault must fail.
# shellcheck disable=SC2086
"$compiler" "$@" $sanitize tests/canary.c -o "$scratch/canary"
expect_report() {
    # The subshell keeps the shell's abort notice in the log.
    status=0
    ("$scratch/canary" "$1"; exit "$?") >"$scratch/canary.log" 2>&1 || status=$?
    if [ "$status" -ne 99 ]; then
        cat "$scratch/canary.log" >&2
        printf '%s\n' "Sanitizer canary $1 exited $status, expected 99" >&2
        exit 1
    fi
    if ! grep -q "$2" "$scratch/canary.log"; then
        cat "$scratch/canary.log" >&2
        printf '%s\n' "Sanitizer canary $1 failed without its report" >&2
        exit 1
    fi
}
expect_report heap heap-buffer-overflow
expect_report overflow 'signed integer overflow'
printf '%s\n' 'Sanitizer canaries failed as required'

# The analyzed sources are the glob expansion, checked against the tracked set
# so a new src/*.c cannot be omitted. An authored defect must fail with the
# analyzer's own token, and a clean source must pass.
list_analyzer_sources() {
    for source in "$@"; do
        case $source in
            *'*'*)
                printf '%s\n' "Analyzer source pattern did not expand: $source" >&2
                return 1
                ;;
        esac
        if [ ! -f "$source" ]; then
            printf '%s\n' "Analyzer source is not a file: $source" >&2
            return 1
        fi
        printf '%s\n' "$source"
    done
}
require_analyzer_list() {
    if [ ! -s "$1" ]; then
        printf '%s\n' 'Analyzer source list is empty' >&2
        return 1
    fi
}
source_coverage_ok() {
    analyzer_list=$1
    analyzer_tracked=$scratch/analyzer-tracked
    if ! git ls-files -- ':(glob)src/*.c' ':(glob)fixtures/*.c' ':(glob)tools/*.c' \
        >"$analyzer_tracked"; then
        return 1
    fi
    LC_ALL=C sort "$analyzer_tracked" >"$scratch/analyzer-tracked-sorted"
    LC_ALL=C sort "$analyzer_list" >"$scratch/analyzer-list-sorted"
    cmp -s "$scratch/analyzer-tracked-sorted" "$scratch/analyzer-list-sorted"
}
list_analyzer_sources src/*.c fixtures/*.c tools/*.c >"$scratch/analyzer-sources" || exit 1
require_analyzer_list "$scratch/analyzer-sources" || exit 1
if ! source_coverage_ok "$scratch/analyzer-sources"; then
    printf '%s\n' 'Analyzer source list does not match the tracked C sources' >&2
    exit 1
fi
sed '$d' "$scratch/analyzer-sources" >"$scratch/analyzer-missing"
if source_coverage_ok "$scratch/analyzer-missing"; then
    printf '%s\n' 'Analyzer coverage accepted an omitted source' >&2
    exit 1
fi
LC_ALL=C sort -r "$scratch/analyzer-sources" >"$scratch/analyzer-reversed"
if ! source_coverage_ok "$scratch/analyzer-reversed"; then
    printf '%s\n' 'Analyzer coverage rejected a reordered list' >&2
    exit 1
fi
{ sed -n '1p' "$scratch/analyzer-sources"; cat "$scratch/analyzer-sources"; } \
    >"$scratch/analyzer-duplicate"
if source_coverage_ok "$scratch/analyzer-duplicate"; then
    printf '%s\n' 'Analyzer coverage accepted a duplicate path' >&2
    exit 1
fi
if list_analyzer_sources 'absent-dir/*.c' \
    >"$scratch/analyzer-absent" 2>"$scratch/analyzer-absent.err"; then
    printf '%s\n' 'Analyzer accepted a literal source pattern' >&2
    exit 1
fi
if ! grep -qF 'Analyzer source pattern did not expand: absent-dir/*.c' \
    "$scratch/analyzer-absent.err"; then
    cat "$scratch/analyzer-absent.err" >&2
    printf '%s\n' 'Analyzer pattern refusal did not name the pattern' >&2
    exit 1
fi
list_analyzer_sources >"$scratch/analyzer-empty" || exit 1
if require_analyzer_list "$scratch/analyzer-empty"; then
    printf '%s\n' 'Analyzer empty-list control was accepted' >&2
    exit 1
fi
printf '%s\n' 'Analyzer empty-list control passed'
printf '%s\n' 'Analyzer source coverage control passed'

while IFS= read -r source; do
    case $analyzer in
        clang) "$compiler" "$@" --analyze -Xanalyzer -analyzer-werror \
                   "$source" -o "$scratch/analysis.plist" ;;
        gcc) "$compiler" "$@" -fanalyzer -c "$source" -o "$scratch/analysis.o" ;;
    esac
done <"$scratch/analyzer-sources"

printf '%s\n' 'int main(void)' '{' '    int *p = 0;' '    return *p;' '}' \
    >"$scratch/null-deref.c"
printf '%s\n' 'int main(void)' '{' '    int x = 1;' '    return x - 1;' '}' \
    >"$scratch/clean.c"
expect_analyzer_run() {
    want=$1
    token=$2
    analyzer_file=$3
    shift 3
    status=0
    case $analyzer in
        clang) "$compiler" "$@" --analyze -Xanalyzer -analyzer-werror \
                   "$analyzer_file" -o "$scratch/analysis.plist" \
                   >"$scratch/analyzer.log" 2>&1 || status=$? ;;
        gcc) "$compiler" "$@" -fanalyzer -c "$analyzer_file" -o "$scratch/analysis.o" \
                   >"$scratch/analyzer.log" 2>&1 || status=$? ;;
    esac
    if [ "$status" -ne "$want" ]; then
        cat "$scratch/analyzer.log" >&2
        printf '%s\n' "Analyzer exited $status, expected $want for $analyzer_file" >&2
        exit 1
    fi
    if [ -n "$token" ] && ! grep -qF "$token" "$scratch/analyzer.log"; then
        cat "$scratch/analyzer.log" >&2
        printf '%s\n' "Analyzer did not report $token" >&2
        exit 1
    fi
}
case $analyzer in
    clang) analyzer_token=core.NullDereference ;;
    gcc) analyzer_token=analyzer-null-dereference ;;
esac
expect_analyzer_run 1 "$analyzer_token" "$scratch/null-deref.c" "$@"
expect_analyzer_run 0 '' "$scratch/clean.c" "$@"
printf '%s\n' 'Analyzer defect control passed'
