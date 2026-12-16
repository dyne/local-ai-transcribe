#!/usr/bin/env bash
set -Eeuo pipefail
if [[ $# != 4 || ${CI-} != true || ${GITHUB_ACTIONS-} != true ]]; then
    printf '%s\n' 'CI only: BuildMuslRelease.sh NEW_ABSOLUTE_WORK REVISION ACTION_CC ACTION_CXX' >&2
    exit 2
fi
work=$1
revision=$2
compiler_c=$3
compiler_cxx=$4
if [[ $work != /* || -e $work || ! $revision =~ ^[a-f0-9]{40}$ || $compiler_c != /* ]]; then
    printf '%s\n' 'Require a fresh absolute work directory, exact revision and action compiler outputs.' >&2
    exit 2
fi
source_directory=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ $(git -C "$source_directory" rev-parse HEAD) != "$revision" ]]; then
    printf '%s\n' 'The requested source revision does not match the checkout.' >&2
    exit 2
fi
sdk=${compiler_c%/gcc-musl/bin/x86_64-linux-musl-gcc}
if [[ $compiler_c != "$sdk/gcc-musl/bin/x86_64-linux-musl-gcc" || $compiler_cxx != "$sdk/gcc-musl/bin/x86_64-linux-musl-g++" ]]; then
    printf '%s\n' 'Compiler outputs must identify the same x86-64 musl SDK.' >&2
    exit 2
fi
for tool in cmake ctest ninja pkg-config ccache pwsh readelf Xvfb timeout; do
    command -v "$tool" >/dev/null
done
mkdir -p -- "$work/evidence"
curl --fail --silent --show-error --location --max-time 60 \
    https://github.com/dyne/musl/releases/download/v4.0.0/SOURCE-ARCHIVES.tsv \
    -o "$work/sdk-source-archives.tsv"
printf '5b2143da8047c611640b6ba04481c5843fe4e76f8319de0db69ea4d8dfea5e52  %s\n' "$work/sdk-source-archives.tsv" | sha256sum --check
cmake -DWORK="$work/elf-contract" -P "$source_directory/tests/native/MuslContracts.cmake"
cmake -DWORK="$work/ffmpeg-link-contract" -P "$source_directory/tests/native/FFmpegStaticLink.cmake"
cmake -DWORK="$work/ffmpeg-header-contract" -P "$source_directory/tests/native/FFmpegHeaders.cmake"
"$compiler_c" --version > "$work/evidence/compiler.txt"
"$compiler_c" -dumpmachine >> "$work/evidence/compiler.txt"
cmake -DDESTINATION="$work/ffmpeg" -DTRANSCRIBE_FFMPEG_STATIC=ON \
    -DCC="$compiler_c" -DCCACHE="$(command -v ccache)" -DAR="$sdk/gcc-musl/bin/x86_64-linux-musl-ar" \
    -DRANLIB="$sdk/gcc-musl/bin/x86_64-linux-musl-ranlib" -P "$source_directory/cmake/BuildFFmpeg.cmake"
cmake -S "$source_directory" -B "$work/build" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$sdk/gcc-musl/settings.cmake" \
    -DTOOLCHAIN_PREFIX="$sdk/gcc-musl" -DTARGET_PREFIX="$sdk/x86_64-linux-musl" \
    -DCMAKE_C_COMPILER="$compiler_c" -DCMAKE_CXX_COMPILER="$compiler_cxx" \
    -DCMAKE_CROSSCOMPILING_EMULATOR=/usr/bin/env -DFORCE_STATIC=ON \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
    -DTRANSCRIBE_MUSL_SDK="$sdk" -DTRANSCRIBE_PROFILE=production -DTRANSCRIBE_BUILD_GUI=ON \
    -DTRANSCRIBE_MUSL_SOURCE_MANIFEST="$work/sdk-source-archives.tsv" \
    -DBUILD_TESTING=ON -DTRANSCRIBE_FFMPEG_ROOT="$work/ffmpeg/install" \
    -DTRANSCRIBE_RELEASE_VERSION="${TRANSCRIBE_RELEASE_VERSION-}" \
    -DTRANSCRIBE_SOURCE_REVISION="$revision"
cmake -DBUILD="$work/build" -DFFMPEG_ROOT="$work/ffmpeg/install" \
    -DEVIDENCE="$work/evidence/ffmpeg-header-audit.txt" -P "$source_directory/tests/native/AuditFFmpegHeaders.cmake"
cmake --build "$work/build" --parallel 2 --verbose
cmake -DSOURCE="$source_directory" -DBUILD="$work/build" -DWORK="$work/profile" \
    -DPROFILE=production -P "$source_directory/tests/native/BuildProfile.cmake"
env -u LD_LIBRARY_PATH PATH=/usr/bin:/bin:/usr/local/bin pwsh -NoProfile -File "$source_directory/tools/native/InvokeModelFreeTests.ps1" \
    -Build "$work/build" -Evidence "$work/evidence/ctest" -Gui ON -Revision "$revision"
cmake --build "$work/build" --target native-package --parallel 2
archive="$work/build/local-ai-transcribe-linux-x86_64-musl.tar.gz"
cmake -DARCHIVE="$archive" -DWORK="$work/installed" -DPROBE="$work/build/installed-process-probe" \
    -P "$source_directory/tests/native/InstalledPackage.cmake"
# Keep the injection-enabled executable outside the delivery archive. It uses
# the production SDL/app code and only the extracted package's font assets.
mkdir -- "$work/package-render"
cp -- "$work/build/desktop-application-test" "$work/package-render/desktop-application-test"
cp -R -- "$work/installed/extracted/fonts" "$work/package-render/fonts"
env -i HOME="$work/package-render" PATH=/usr/bin:/bin LANG=C.UTF-8 \
    XLOCALEDIR="$work/installed/extracted/share/X11/locale" \
    bash "$source_directory/tools/native/RunDesktopSession.sh" \
    "$work/package-render/desktop-application-test" "$work/evidence/package-native" \
    "$work/installed/extracted/local-ai-transcribe"
printf '1\n00:00:00,000 --> 00:00:01,000\ncaffè 世界\n\n' > "$work/installed/companion.srt"
env -i PATH=/nonexistent "$work/installed/extracted/srt2txt" "$work/installed/companion.srt" \
    --output "$work/installed/companion.txt"
printf 'caffè 世界\n' > "$work/installed/expected.txt"
cmp -- "$work/installed/expected.txt" "$work/installed/companion.txt"
printf '%s\n' 'GUI ON production musl: exact suite, packaged entrypoints, UTF-8 companion and package-asset native rendering passed.' > "$work/evidence/result.txt"
