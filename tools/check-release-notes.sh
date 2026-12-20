#!/bin/sh
set -eu
export LC_ALL=C

if [ "$#" -ne 2 ]; then
    printf '%s\n' 'usage: tools/check-release-notes.sh SOURCE NOTES' >&2
    exit 2
fi
source=$1
notes=$2

if [ ! -f "$source" ] || [ ! -r "$source" ]; then
    printf '%s\n' 'Could not read the core source' >&2
    exit 2
fi
if [ ! -f "$notes" ] || [ ! -r "$notes" ]; then
    printf '%s\n' 'Could not read the release notes' >&2
    exit 2
fi

version=$(sed -n 's/^#define CORE_VERSION "\(.*\)"$/\1/p' "$source")
count=$(printf '%s\n' "$version" | sed '/^$/d' | wc -l | tr -d ' ')
if [ "$count" -ne 1 ]; then
    printf '%s\n' 'Could not read one CORE_VERSION' >&2
    exit 2
fi

heading=$(awk '/^# / { print; exit }' "$notes")
if [ -z "$heading" ]; then
    printf '%s\n' 'Release notes have no heading' >&2
    exit 1
fi
if [ "$heading" != "# CrimsonLad $version" ]; then
    printf '%s\n' "Release notes heading does not match CORE_VERSION $version" >&2
    exit 1
fi

if ! awk '/^# / { seen = 1; next } seen && NF && !/^#/ { found = 1 }
          END { exit(found ? 0 : 1) }' "$notes"; then
    printf '%s\n' 'Release notes body is empty' >&2
    exit 1
fi

printf '%s\n' 'Release notes match CORE_VERSION'
