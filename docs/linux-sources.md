# Rebuilding the Linux multimedia plugin

Upstream sources for the Riwo Drop Linux x86-64 build are available
from [Qt 6.5.2](https://download.qt.io/archive/qt/6.5/6.5.2/submodules/),
[FFmpeg n6.0](https://github.com/FFmpeg/FFmpeg/tree/n6.0) and
[ICU4C 56.1](https://github.com/unicode-org/icu/releases/tag/release-56-1).

## Build inputs

- Qt Multimedia 6.5.2, revision `ca330332aae05023983dcf445f0b388070289c51`
- Qt Wayland 6.5.2, revision `8df7c0e96a010807fab3bb7a9d63948f59995e5c`
- FFmpeg tag `n6.0`. The Qt 6.5.2 SDK provisioning files
  `coin/provisioning/common/unix/install-ffmpeg.sh` and
  `coin/provisioning/common/shared/ffmpeg_config_options.txt` specify
  this archive and the configure options below. Its SHA-1 identifier
  in the Qt script is `78435ec71cc2227017a99c030e858719b8c7c74d`.
- ICU4C 56.1. The Qt kit supplies libicuuc, libicui18n and libicudata
  with SONAME 56. See the source archive's `icu/readme.html`.
- The Ubuntu 18.04 build uses a private copy of the Qt kit. The source
  is unchanged. We run [polyfill-glibc](https://github.com/corsix/polyfill-glibc/tree/e8107d6b05aab7dfe1f52ff3d362c15909cb03ff)
  with `--target-glibc=2.27` on Qt Core, Qt PDF, the FFmpeg plugin
  and the build tool moc. See `tools/prepare-qt-1804.sh` in the source tree.
  The WebP plugin is rebuilt from Qt Image Formats and libwebp 1.6.0.
- Private runtime libraries include [OpenSSL 3.5.10](https://github.com/openssl/openssl/releases/tag/openssl-3.5.10),
  [nghttp2 1.72.0](https://github.com/nghttp2/nghttp2/releases/tag/v1.72.0),
  libstdc++, libgcc_s and libbz2 from the build environment. See the
  accompanying copyright notices and `docs/linux-1804.md` in the source tree.

## Replacing FFmpeg

The Linux Qt kit links FFmpeg into the loadable Qt multimedia plugin.
You can rebuild this plugin independently of Riwo Drop. Use a compatible
Qt 6.5.2 development kit with private headers, CMake, Ninja, pkg-config,
a C/C++ toolchain, Make, NASM or Yasm and the development dependencies
of your chosen Linux multimedia backends.

Start in a writable directory. Adjust the Qt kit path for your system.

```sh
set -eu
qt=/opt/qt/6.5.2
work="$PWD"
curl -fL https://codeload.github.com/FFmpeg/FFmpeg/tar.gz/refs/tags/n6.0 -o FFmpeg-n6.0.tar.gz
curl -fLO https://download.qt.io/archive/qt/6.5/6.5.2/submodules/qtmultimedia-everywhere-src-6.5.2.tar.xz
sha256sum -c <<'SUMS'
9a1fa94608300e835bf89bdfcd7d77deceba67bff3494f609816f84bd69a459e  FFmpeg-n6.0.tar.gz
948f00aa679e92839a2a71bd07245a92cc849af486607417ee4c334b2b998975  qtmultimedia-everywhere-src-6.5.2.tar.xz
SUMS
tar -xf FFmpeg-n6.0.tar.gz
tar -xf qtmultimedia-everywhere-src-6.5.2.tar.xz
mkdir -p build-ffmpeg
(
  cd build-ffmpeg
  ../FFmpeg-n6.0/configure --prefix="$work/ffmpeg" \
    --disable-programs --disable-doc --disable-debug --enable-network \
    --disable-lzma --enable-pic
  make -j4
  make install
)
"$qt/bin/qt-cmake" -S qtmultimedia-everywhere-src-6.5.2 -B build-media \
  -G Ninja -DCMAKE_BUILD_TYPE=Release -DFFMPEG_DIR="$work/ffmpeg" \
  -DQT_FEATURE_ffmpeg=ON -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF
cmake --build build-media --target QFFmpegMediaPlugin --parallel 4
find build-media -name libffmpegmediaplugin.so
```

Check the configuration summary for the chosen backend and library paths.
These steps use a private staging prefix in place of the Qt build machine's
`/usr/local/FFmpeg-n6.0`. Autodetected components depend on your build host.

Stop Riwo Drop. In a copy of the extracted Linux package, replace
`lib/riwodrop/plugins/multimedia/libffmpegmediaplugin.so` with the rebuilt
plugin. For an extracted DEB the same path is under `usr/`. Keep the other
shared libraries ABI-compatible. Run `bin/RiwoDrop --check-runtime` from
the package prefix and test playback. The original package remains usable
if you need to restore the plugin.
