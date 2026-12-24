#!/usr/bin/env bash
# Collect MSYS2 UCRT64 runtime DLLs and GTK data for a self-contained Windows archive.
# Usage (inside an MSYS2 UCRT64 shell): bundle_windows_runtime.sh <out-dir> <binary>...
set -euo pipefail

if [ "$#" -lt 2 ]; then
    echo "usage: $0 <out-dir> <binary>..." >&2
    exit 2
fi

OUT=$1
shift
PREFIX=${MINGW_PREFIX:-/ucrt64}
PREFIX_LOWER=${PREFIX,,}
mkdir -p "$OUT/bin" "$OUT/share" "$OUT/lib"

declare -A SEEN=()
QUEUE=("$@")
while [ "${#QUEUE[@]}" -gt 0 ]; do
    NEXT=()
    for file in "${QUEUE[@]}"; do
        while IFS= read -r line; do
            line=${line%$'\r'}
            path=$(printf '%s\n' "$line" | sed -nE 's/.*=> (\/[^ ]+\.dll).*/\1/Ip')
            if [ -z "$path" ]; then
                path=$(printf '%s\n' "$line" | sed -nE 's/^[[:space:]]*(\/[^ ]+\.dll).*/\1/Ip')
            fi
            [ -n "$path" ] || continue
            path_lower=${path,,}
            case "$path_lower" in
                "${PREFIX_LOWER}/bin/"*)
                    key=$(basename "$path_lower")
                    if [ -z "${SEEN[$key]:-}" ]; then
                        SEEN[$key]="$path"
                        NEXT+=("$path")
                    fi
                    ;;
            esac
        done < <(ldd "$file" 2>/dev/null || true)
    done
    QUEUE=("${NEXT[@]}")
done

for key in "${!SEEN[@]}"; do
    path=${SEEN[$key]}
    if [ -f "$path" ]; then
        cp -f "$path" "$OUT/bin/$(basename "$path")"
    else
        echo "bundle_windows_runtime: missing dependency: $path" >&2
        exit 1
    fi
done

copy_if_present() {
    local rel=$1
    if [ -d "$PREFIX/$rel" ]; then
        mkdir -p "$OUT/$(dirname "$rel")"
        cp -R "$PREFIX/$rel" "$OUT/$rel"
    fi
}

copy_if_present share/glib-2.0/schemas
copy_if_present share/icons/Adwaita
copy_if_present share/icons/hicolor
copy_if_present etc/gtk-4.0
copy_if_present lib/gdk-pixbuf-2.0

echo "bundle_windows_runtime: bundled ${#SEEN[@]} DLLs into $OUT/bin"
