#!/bin/sh
set -eu

root=$(git rev-parse --show-toplevel)
cd "$root"

usage() {
    printf '%s\n' "Usage: $0 --index | --history <commit>" >&2
    exit 2
}

case "${1:-}" in
    --index) [ "$#" -eq 1 ] || usage ;;
    --history)
        [ "$#" -eq 2 ] || usage
        revision=$(git rev-parse --verify --end-of-options "$2^{commit}" 2>/dev/null) || {
            printf '%s\n' "Unknown revision: $2" >&2
            exit 2
        }
        if [ "$(git rev-parse --is-shallow-repository)" != false ]; then
            printf '%s\n' 'The public history check requires a full checkout.' >&2
            exit 1
        fi
        ;;
    *) usage ;;
esac

set -- "$@" ':(top,icase).planning' ':(top,icase).local' ':(top,icase).gsd'
mode=$1
shift
if [ "$mode" = --index ]; then
    blocked=$(git ls-files -- "$@")
else
    shift
    blocked=$(git log --full-history -1 --format=%H "$revision" -- "$@")
fi

if [ -n "$blocked" ]; then
    printf '%s\n' 'Public Git contains a reserved private path (.planning, .local or .gsd).' >&2
    exit 1
fi
