#!/bin/sh
set -eu
export LC_ALL=C

if [ "$#" -eq 0 ]; then
    printf '%s\n' 'usage: tools/check-content.sh FILE...' >&2
    exit 2
fi

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
allow=$script_dir/check-content.allow
if [ ! -f "$allow" ]; then
    printf '%s\n' 'Could not read the content allowlist' >&2
    exit 2
fi

# Matches go to a scratch file so the matched text never enters a shell
# variable or the output; only the line number is read back.
matches=$(mktemp "${TMPDIR:-/tmp}/check-content.XXXXXX") || exit 2
trap 'rm -f -- "$matches"' EXIT HUP INT TERM

# The four classes. A refusal prints only file, line and class; the matched
# text never reaches the output.
class_pattern() {
    case $1 in
        home-path) printf '%s\n' '(^|[^[:alnum:]_])(/([Uu]sers|[Hh]ome|[Rr]oot))/|\\[Uu]sers\\' ;;
        email) printf '%s\n' '[[:alnum:]._%+-]+@[[:alnum:].-]+\.[[:alpha:]]{2,}' ;;
        key) printf '%s\n' '-----BEGIN [A-Z ]*PRIVATE KEY( BLOCK)?-----|ssh-rsa[[:space:]]+AAAA|AKIA[0-9A-Z]{16}|gh[pousr]_[A-Za-z0-9]{36}|github_pat_[A-Za-z0-9_]{22,}|sk-[A-Za-z0-9_-]{20,}|xox[baprs]-[A-Za-z0-9-]+' ;;
        *) return 1 ;;
    esac
}

# Exact file and class comparison: an entry for a.c must not excuse ab.c.
# The path travels in the environment, not through `awk -v`, because -v
# processes C-style and octal escapes: a name like tools/check\056sh would
# otherwise normalize to tools/check.sh and borrow its entry. The empty-string
# concatenation forces string comparison so a numeric-looking name cannot
# match a different spelling numerically.
is_allowed() {
    FILE=$1 CLASS=$2 awk '
        /^[[:space:]]*#/ { next }
        NF < 2 { next }
        ($1 "") == (ENVIRON["FILE"] "") && ($2 "") == (ENVIRON["CLASS"] "") { found = 1 }
        END { exit(found ? 0 : 1) }
    ' "$allow"
}

# One case-insensitive list for ROM and save names: an uppercase or mixed-case
# name is the same class on a case-sensitive filesystem.
is_rom_name() {
    case $1 in
        *.[vV][bB]|*.[vV][bB][oO][yY]|*.[rR][oO][mM]|*.[zZ][iI][pP]|\
        *.7[zZ]|*.[sS][aA][vV]|*.[sS][rR][mM]|*.[sS][tT][aA][tT][eE]) return 0 ;;
        *) return 1 ;;
    esac
}

class_matches() {
    if [ "$2" = rom-name ]; then
        is_rom_name "$1"
        return
    fi
    pattern=$(class_pattern "$2") || return 1
    # -a forces text matching so a NUL byte cannot hide a match.
    grep -qaE -e "$pattern" -- "$1"
}

result=0
for file in "$@"; do
    # A tracked entry that is not a readable regular file would otherwise be
    # skipped without a word. Refuse it so "not scanned" can never pass, and
    # refuse a symlink rather than scanning its target and missing the link
    # text, which can itself name a path.
    if [ -L "$file" ]; then
        printf '%s\n' "Could not scan symlink: $file" >&2
        exit 2
    fi
    if [ ! -f "$file" ]; then
        printf '%s\n' "Could not scan: $file" >&2
        exit 2
    fi
    if is_rom_name "$file"; then
        if is_allowed "$file" rom-name; then
            printf '%s\n' "allowed: $file:rom-name"
        else
            printf '%s\n' "$file:rom-name" >&2
            result=1
        fi
    fi
    for class in home-path email key; do
        pattern=$(class_pattern "$class")
        # A clean file makes grep exit 1, which is a pass, not a set -e exit.
        status=0
        grep -anE -e "$pattern" -- "$file" >"$matches" 2>/dev/null || status=$?
        if [ "$status" -eq 0 ]; then
            while IFS=: read -r line rest; do
                [ -n "$line" ] || continue
                if is_allowed "$file" "$class"; then
                    printf '%s\n' "allowed: $file:$line:$class"
                else
                    printf '%s\n' "$file:$line:$class" >&2
                    result=1
                fi
            done <"$matches"
        elif [ "$status" -ne 1 ]; then
            printf '%s\n' "Could not scan: $file" >&2
            exit 2
        fi
    done
done

# An allowlist entry whose file is missing, or whose scanned file no longer
# matches, fails the gate, so the allowlist cannot rot silently.
tab=$(printf '\t')
entries=$(awk '!/^[[:space:]]*#/ && NF >= 2 { print $1 "\t" $2 }' "$allow")
while IFS=$tab read -r entry_file entry_class; do
    [ -n "$entry_file" ] || continue
    if [ ! -f "$entry_file" ]; then
        printf '%s\n' "Stale allowlist entry: $entry_file $entry_class" >&2
        result=1
        continue
    fi
    for scanned in "$@"; do
        [ "$scanned" = "$entry_file" ] || continue
        if ! class_matches "$entry_file" "$entry_class"; then
            printf '%s\n' "Stale allowlist entry: $entry_file $entry_class" >&2
            result=1
        fi
        break
    done
done <<EOF_ENTRIES
$entries
EOF_ENTRIES

exit "$result"
