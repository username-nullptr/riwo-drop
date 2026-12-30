# Rebuilding the Windows multimedia plugin

Riwo Drop ships the unmodified Qt 6.5.2 MSVC x64 plugin
`multimedia/ffmpegmediaplugin.dll`. This Qt kit links the FFmpeg
libraries into the plugin. You can replace the plugin independently
of Riwo Drop. The Windows Media Foundation plugin is also included.

## Source archives

- [Qt Multimedia 6.5.2](https://download.qt.io/archive/qt/6.5/6.5.2/submodules/qtmultimedia-everywhere-src-6.5.2.tar.xz)
  (SHA-256 `948f00aa679e92839a2a71bd07245a92cc849af486607417ee4c334b2b998975`).
- [FFmpeg n6.0](https://github.com/FFmpeg/FFmpeg/archive/refs/tags/n6.0.zip).
  The Qt 6.5.2 source tree identifies this ZIP by SHA-1
  `5ddde739ff966a7eee810d65d7290860a52709d7` in
  `coin/provisioning/common/windows/install-ffmpeg.ps1`. That script and
  `coin/provisioning/common/shared/ffmpeg_config_options.txt` describe
  the MSVC build used by the kit.

## Windows Media Foundation

Packages containing `licenses/windowsmedia/CMakeLists.txt` ship a modified
`multimedia/windowsmediaplugin.dll`. Riwo Drop's change to Qt 6.5.2
in `evr/evrcustompresenter.cpp` gives an early, requeued video sample a
minimum wait of one millisecond after playback-rate scaling. Otherwise a
paused presentation clock can keep the scheduler from servicing flush
requests. The build script contains the complete change and applies it
to a build-directory copy of the file. The plugin remains replaceable.

Use Qt Multimedia 6.5.2 from the archive above and the matching MSVC kit
with private headers. In a VS x64 developer PowerShell, from the unpacked
application directory, run the following with your local paths.

```powershell
$qt = "C:/Qt/6.5.2/msvc2019_64"
$src = "C:/work/qtmultimedia-everywhere-src-6.5.2"
cmake -S licenses/windowsmedia -B build-wmf -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$qt" "-DRIWODROP_QTMULTIMEDIA_SOURCE=$src"
cmake --build build-wmf --parallel 4
```

Close the application and copy the rebuilt
`build-wmf/qtmedia/Release/multimedia/windowsmediaplugin.dll` into
`multimedia/` in a test copy. Set `QT_MEDIA_BACKEND=windows`, run
`RiwoDrop.exe --check-runtime`, then test paused seeking. Packages
without the build script use the original SDK plugin.

## FFmpeg

Use a compatible Qt 6.5.2 x64 kit with private development headers,
MSVC, CMake, Ninja, MSYS2, Make and NASM. Start an MSYS2 shell that
inherits an x64 Visual Studio developer environment. From the extracted
FFmpeg source directory, use the Qt build options below.

```sh
mkdir -p build/msvc
cd build/msvc
../../configure --prefix=installed --disable-programs --disable-doc \
  --disable-debug --enable-network --disable-lzma --enable-pic --toolchain=msvc
make install -j4
```

In the installed lib directory, give the MSVC archives names such as
`avcodec.lib` for `libavcodec.a`, as in the Qt provisioning script.
In an x64 developer PowerShell, set the kit and FFmpeg prefix to your
paths. Run the following from the parent of the Qt Multimedia sources.

```powershell
$qt = "C:/Qt/6.5.2/msvc2019_64"
$ff = "C:/work/FFmpeg-n6.0/build/msvc/installed"
& "$qt/bin/qt-cmake.bat" -S qtmultimedia-everywhere-src-6.5.2 -B build-media `
  -G Ninja -DCMAKE_BUILD_TYPE=Release "-DFFMPEG_DIR=$ff" `
  -DQT_FEATURE_ffmpeg=ON -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF
cmake --build build-media --target QFFmpegMediaPlugin --parallel 4
Get-ChildItem build-media -Recurse -Filter ffmpegmediaplugin.dll
```

Check the CMake configuration summary for the selected libraries.
Stop the application and replace the plugin in a copy of the application
directory, keeping its name and relative path. Include any new runtime
dependencies of your build. Set `QT_MEDIA_BACKEND=ffmpeg` for the test
process and run `RiwoDrop.exe --check-runtime`, then test playback.
Use `QT_MEDIA_BACKEND=windows` to select the native backend on startup.
