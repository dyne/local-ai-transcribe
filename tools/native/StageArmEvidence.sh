#!/usr/bin/env bash
set -Eeuo pipefail
if [[ $# != 2 && $# != 3 ]]; then
    printf '%s\n' 'Usage: StageArmEvidence.sh ABS_RAW_DIRECTORY NEW_UPLOAD_DIRECTORY [--same-user-fixture]' >&2
    exit 2
fi
raw=$1
upload=$2
if [[ $raw != /* || $upload != /* || -e $upload || $upload == "$raw" || $upload == "$raw/"* ]]; then
    printf '%s\n' 'Supply absolute raw and fresh separate upload directories.' >&2
    exit 2
fi
reader=(sudo)
if [[ $# == 3 ]]; then
    if [[ $3 != --same-user-fixture || ! -O $raw ]]; then
        printf '%s\n' 'Same-user fixture mode requires an owned source directory.' >&2
        exit 2
    fi
    reader=()
fi
script_directory=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
version=$(sed -nE 's/^set\(TRANSCRIBE_FFMPEG_VERSION ([0-9]+\.[0-9]+\.[0-9]+)\)$/\1/p' "$script_directory/../../cmake/FFmpegVersion.cmake")
if [[ ! $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    printf '%s\n' 'Cannot identify the pinned FFmpeg metadata path.' >&2
    exit 2
fi
mkdir -m 755 -- "$upload"
printf 'stagingStartedAt=%s\nownerUid=%s\nffmpegVersion=%s\n' "$(date -u +%FT%TZ)" "$(id -u)" "$version" > "$upload/export-status.txt"
# Only the reader needs container-file privileges. Extraction/redirection is
# performed by the runner, so no raw-tree chown or source chmod is needed.
# Set owner access in the archive itself, before extraction can restore private
# directory modes. This changes only copy metadata, never source permissions.
for name in evidence profile; do
    if "${reader[@]}" test -d "$raw/$name"; then
        "${reader[@]}" tar --mode=u+rwX -C "$raw" -cf - -- "$name" | tar --no-same-owner --no-same-permissions -C "$upload" -xf -
        printf 'copied=%s/\n' "$name" >> "$upload/export-status.txt"
    else
        printf 'missing=%s/\n' "$name" >> "$upload/export-status.txt"
    fi
done
metadata=(system.txt cpuinfo.txt execution-scope.txt packages.txt arm-baseline.json
    build/CMakeCache.txt build/compile_commands.json build/CMakeFiles/CMakeConfigureLog.yaml
    build/whisper-sources.txt build/desktop-sources.txt build/hub-download-versions.txt build/preprocessing-versions.txt
    ffmpeg/install/build-options.txt "ffmpeg/ffmpeg-$version/ffbuild/config.log")
for relative in "${metadata[@]}"; do
    if "${reader[@]}" test -f "$raw/$relative"; then
        mkdir -p -- "$upload/$(dirname -- "$relative")"
        "${reader[@]}" cat -- "$raw/$relative" > "$upload/$relative"
        printf 'copied=%s\n' "$relative" >> "$upload/export-status.txt"
    else
        printf 'missing=%s\n' "$relative" >> "$upload/export-status.txt"
    fi
done
# Retain generated compiler identification without globbing the raw work tree.
if "${reader[@]}" test -d "$raw/build/CMakeFiles"; then
    "${reader[@]}" find "$raw/build/CMakeFiles" -mindepth 2 -maxdepth 2 -type f -name CMakeCXXCompiler.cmake -print0 |
        while IFS= read -r -d '' compiler_file; do
            relative=${compiler_file#"$raw/"}
            mkdir -p -- "$upload/$(dirname -- "$relative")"
            "${reader[@]}" cat -- "$compiler_file" > "$upload/$relative"
            printf 'copied=%s\n' "$relative" >> "$upload/export-status.txt"
        done
fi
# Normalize only retained copies. Even source directories/files with private
# modes become readable to this runner without granting source-tree access.
find "$upload" -type d -exec chmod u+rx {} +
find "$upload" -type f -exec chmod u+r {} +
printf 'stagingCompletedAt=%s\n' "$(date -u +%FT%TZ)" >> "$upload/export-status.txt"
