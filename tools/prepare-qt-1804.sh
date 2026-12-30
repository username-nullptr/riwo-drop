#!/usr/bin/env bash
# Run on the build host before entering the Ubuntu 18.04 build root.
set -euo pipefail
if [[ $# != 3 ]]; then
    echo "Usage: bash $0 QT_6_5_2 NEW_SDK_DIRECTORY POLYFILL_GLIBC" >&2
    exit 2
fi
src=$(realpath -e "$1")
dest=$(realpath -m "$2")
tool=$(realpath -e "$3")
[[ -x "$tool" && -d "$src" && ! -e "$2" && ! -L "$2" && "$dest/" != "$src/"* ]] || {
    echo "Expected an executable tool, an SDK, and a new destination outside that SDK" >&2
    exit 2
}
files=(lib/libQt6Core.so.6.5.2 lib/libQt6Pdf.so.6.5.2
       plugins/multimedia/libffmpegmediaplugin.so libexec/moc)
for file in "${files[@]}"; do
    [[ -f "$src/$file" && $(realpath -e "$src/$file") == "$src/$file" ]] || {
        echo "Expected a regular Qt 6.5.2 file at $src/$file" >&2
        exit 1
    }
done
mkdir "$dest"
cp -a "$src/." "$dest/"
for file in "${files[@]}"; do
    "$tool" --target-glibc=2.27 "$dest/$file"
done
echo "Prepared $dest. Rebuild and install the WebP plugin in this copy before testing."
