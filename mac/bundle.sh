#!/bin/bash
set -euo pipefail
binary=$1
shift
contents="$(cd "$(dirname "$binary")/.." && pwd)"
mkdir -p "$contents/Frameworks"
for lib in "$@"; do
    name=$(basename "$lib")
    target="$contents/Frameworks/$name"
    id=$(otool -D "$lib" | tail -1)
    cp -fL "$lib" "$target"
    chmod u+w "$target"
    install_name_tool -id "@rpath/$name" "$target"
    if [[ $id != "@rpath/$name" ]]; then
        install_name_tool -change "$id" "@rpath/$name" "$binary"
    fi
    codesign --force --sign - "$target"
done
for file in "$contents/Frameworks/"*.dylib "$binary"; do
    if otool -L "$file" | tail -n +2 | grep -Ev '^[[:space:]]*(@rpath/|/System/Library/|/usr/lib/)' ; then
        echo "Unbundled library in $file" >&2
        exit 1
    fi
done
if [[ $contents == */Contents ]]; then
    codesign --force --sign - "$(dirname "$contents")"
    codesign --verify --deep --strict "$(dirname "$contents")"
else
    codesign --force --sign - "$binary"
fi
