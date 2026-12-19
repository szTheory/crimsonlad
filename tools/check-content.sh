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

# The four classes. A refusal prints only file, line and class; the matched
# text never reaches the output.
class_pattern() {
    case $1 in
        home-path) printf '%s\n' '/(Users|home)/' ;;
        email) printf '%s\n' '[[:alnum:]._%+-]+@[[:alnum:].-]+\.[[:alpha:]]{2,}' ;;
        key) printf '%s\n' '-----BEGIN ([A-Z]+ )?PRIVATE KEY-----|ssh-rsa[[:space:]]+AAAA|AKIA[0-9A-Z]{16}|ghp_[A-Za-z0-9]{36}' ;;
        *) return 1 ;;
    esac
}

# Exact file and class comparison: an entry for a.c must not excuse ab.c.
is_allowed() {
    awk -v file="$1" -v class="$2" '
        /^[[:space:]]*#/ { next }
        NF < 2 { next }
        $1 == file && $2 == class { found = 1 }
        END { exit(found ? 0 : 1) }
    ' "$allow"
}

class_matches() {
    case $2 in
        rom-name)
            case $1 in
                *.vb|*.vboy|*.rom|*.zip|*.7z|*.sav|*.srm|*.state) return 0 ;;
                *) return 1 ;;
            esac
            ;;
    esac
    pattern=$(class_pattern "$2") || return 1
    grep -qE -e "$pattern" -- "$1"
}

result=0
for file in "$@"; do
    [ -f "$file" ] || continue
    case $file in
        *.vb|*.vboy|*.rom|*.zip|*.7z|*.sav|*.srm|*.state)
            if is_allowed "$file" rom-name; then
                printf '%s\n' "allowed: $file:rom-name"
            else
                printf '%s\n' "$file:rom-name" >&2
                result=1
            fi
            ;;
    esac
    for class in home-path email key; do
        pattern=$(class_pattern "$class")
        # A clean file makes grep exit 1, which is a pass, not a set -e exit.
        if matches=$(grep -nE -e "$pattern" -- "$file"); then
            while IFS= read -r match; do
                line=${match%%:*}
                if is_allowed "$file" "$class"; then
                    printf '%s\n' "allowed: $file:$line:$class"
                else
                    printf '%s\n' "$file:$line:$class" >&2
                    result=1
                fi
            done <<EOF_MATCHES
$matches
EOF_MATCHES
        else
            grep_status=$?
            if [ "$grep_status" -ne 1 ]; then
                printf '%s\n' "Could not scan: $file" >&2
                exit 2
            fi
        fi
    done
done

# An allowlist entry whose file is scanned must still match, or the gate would
# excuse a class the file no longer contains.
tab=$(printf '\t')
entries=$(awk '!/^[[:space:]]*#/ && NF >= 2 { print $1 "\t" $2 }' "$allow")
while IFS=$tab read -r entry_file entry_class; do
    [ -n "$entry_file" ] || continue
    for scanned in "$@"; do
        [ -f "$scanned" ] || continue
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
