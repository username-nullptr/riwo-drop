# Linux x86-64 兼容性与发布构建

[安装](usage.md#安装) · [开发](development.md) · [打包](packaging.md)

0.2.0 的最低兼容目标是 Ubuntu 18.04 amd64 的用户空间，系统 glibc 至少为 2.27。包内提供 libstdc++、libgcc_s、OpenSSL 3、nghttp2 和 FFmpeg 使用的 libbz2。主程序及更新助手从同目录的 `lib/` 查找私有库，主程序从 `ocr/` 加载 ONNX Runtime 和 PP-OCRv5 模型。系统提供动态加载器、glibc、根证书、字体、图形和音频等依赖。不要替换系统 libc。

## 发行版对照

下表记录 x86-64 的验证范围。实测环境共用 WSL2 内核，图形启动使用 Xvfb 或离屏后端。旧内核、原生 Wayland、实际显卡和声卡仍需单独验证。

| 发行版 | glibc | 验证范围或建议 |
| --- | --- | --- |
| Ubuntu 18.04.5 | 2.27 | 在此构建并全量回归。另在没有工具链 PPA 的 18.04 环境验证 TGZ、DEB 安装卸载、全部 ELF 依赖、X11 启动及 OCR |
| Ubuntu 24.04.5 | 2.39 | 验证 TGZ、X11 启动、OCR、DEB 全新安装、从 0.1.3 升级及卸载 |
| Ubuntu 26.04.1 | 2.43 | 验证同一份 TGZ 和解包后的 DEB、便携升级和故障处理。另用本机工具链完整回归 |
| Debian 12 | 2.36 | 验证 TGZ、X11 启动、OCR、DEB 安装及卸载 |
| [Debian 10、11](https://sources.debian.org/src/glibc/) | 2.28、2.31 | 达到 glibc 门槛，未实测。先用包管理器核对 DEB 依赖或测试 TGZ |
| [RHEL 8](https://docs.redhat.com/en/documentation/red_hat_enterprise_linux/8/pdf/8.0_release_notes/red_hat_enterprise_linux-8-8.0_release_notes-en-us.pdf#page=45)、[RHEL 9](https://docs.redhat.com/en/documentation/red_hat_enterprise_linux/9/html/9.2_release_notes/overview) | 2.28、2.34 | 达到 glibc 门槛，未实测。与其兼容的 Rocky、AlmaLinux 也建议先试 TGZ，核对 XCB、Wayland、OpenGL、PulseAudio 和 Kerberos |
| [RHEL 7](https://docs.redhat.com/en/documentation/red_hat_enterprise_linux/7/html/7.0_release_notes/sect-red_hat_enterprise_linux-7.0_release_notes-compiler_and_tools-glibc) | 2.17 | 低于门槛 |
| [Alpine](https://www.alpinelinux.org/about/) | musl | 不满足 glibc 包的原生运行条件 |

其他 Ubuntu 衍生版、Fedora、Arch、openSUSE、统信和深度等请按实际架构、libc 和桌面库判断。品牌或版本号不足以确定兼容性。ARM64、龙芯等架构需要单独构建。用可信来源的 TGZ，在解压后的顶层目录执行以下检查。

```sh
uname -m
getconf GNU_LIBC_VERSION
ldd ./lib/riwodrop/RiwoDrop
LD_BIND_NOW=1 ./bin/RiwoDrop --check-runtime --expect-version=0.2.0
```

`ldd` 中不应出现 `not found`，自检返回值应为 0。桌面上再检查启动、分享、预览和截图识别。DEB 的依赖可用 `dpkg-deb -f riwodrop_0.2.0_amd64.deb Depends` 查看。

## 准备 SDK

建议从独立的 [Ubuntu Base 18.04.5 amd64](https://cdimage.ubuntu.com/ubuntu-base/releases/18.04/release/) 或等价容器开始。下面用 `/work/app`、`/work/riwo` 分别表示应用和 Riwo 源码。构建机需要 GCC 14（本次使用 ubuntu-toolchain-r/test 的 Bionic 工具链）、CMake 3.31、Ninja、GNU binutils、dpkg-dev、Perl、Make、pkg-config、libbz2-dev 和 [Qt 所需开发库](development.md)。运行完整测试需可在 glibc 2.27 上运行的 Node.js 18.1 以上版本和中日韩字体。

原版 Qt 6.5.2 的几个文件引用 glibc 2.28 符号。本次使用 [polyfill-glibc](https://github.com/corsix/polyfill-glibc) 处理 SDK 副本中的四个文件。也可使用从源码针对 18.04 构建的 Qt。以下命令在较新的 Linux 主机上从本项目根目录执行，先将 `root` 换为已准备好的构建系统根目录。目标 `$root/opt/qt` 必须不存在。

```sh
set -eu
root=/path/to/bionic
rev=e8107d6b05aab7dfe1f52ff3d362c15909cb03ff
mkdir -p build-tools "$root/opt"
curl -fL "https://codeload.github.com/corsix/polyfill-glibc/tar.gz/$rev" -o build-tools/polyfill.tar.gz
echo 'ff6bd3be3f2fd919143150b49a9ab98d9370f0e37b110482a934e8bb79308e3c  build-tools/polyfill.tar.gz' | sha256sum -c -
tar xzf build-tools/polyfill.tar.gz -C build-tools
ninja -C "build-tools/polyfill-glibc-$rev" polyfill-glibc
bash tools/prepare-qt-1804.sh /opt/qt/6.5.2 "$root/opt/qt" "build-tools/polyfill-glibc-$rev/polyfill-glibc"
```

## 在 18.04 环境构建

准备与 SDK 匹配的 Qt Image Formats 源码，放在 `/work/qtimageformats`。把 [OpenSSL 3.5.10](https://github.com/openssl/openssl/releases/tag/openssl-3.5.10)、[nghttp2 1.72.0](https://github.com/nghttp2/nghttp2/releases/tag/v1.72.0) 和 [libwebp 1.6.0](https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.6.0.tar.gz) 的发行源码包放在 `/work`。建议提前在开发机生成[混合精度 OCR 缓存](development.md#离线文字识别)，将五个模型和 Linux 运行库压缩包按原目录结构复制到 `/work/cache`，这样 18.04 构建环境无需安装 Python 转换依赖。

```sh
set -eu
cd /work
export CC=gcc-14 CXX=g++-14
export PATH=/opt/cmake/bin:/opt/qt/bin:/opt/node/bin:$PATH
sha256sum -c <<'SUMS'
809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03  openssl-3.5.10.tar.gz
443b05d6cae9ffe934257d350c6fb93a68d0a082503f09030a08f4b32d798dcd  nghttp2-1.72.0.tar.gz
e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564  libwebp-1.6.0.tar.gz
SUMS
tar xzf openssl-3.5.10.tar.gz
tar xzf nghttp2-1.72.0.tar.gz
tar xzf libwebp-1.6.0.tar.gz
(
  cd openssl-3.5.10
  ./Configure linux-x86_64 shared no-tests no-zlib --prefix=/opt/deps --libdir=lib --openssldir=/etc/ssl
  make -j4
  make install_sw
)
cmake -S nghttp2-1.72.0 -B ng-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/opt/deps -DCMAKE_INSTALL_LIBDIR=lib -DENABLE_LIB_ONLY=ON \
  -DENABLE_SHARED_LIB=ON -DENABLE_STATIC_LIB=OFF -DBUILD_TESTING=OFF
cmake --build ng-build --parallel 4
cmake --install ng-build
cmake -S app/cmake/webp -B webp -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/opt/qt -DQT_IMAGEFORMATS_SOURCE=/work/qtimageformats \
  -DFETCHCONTENT_SOURCE_DIR_LIBWEBP=/work/libwebp-1.6.0
cmake --build webp --target qwebp --parallel 4
cp webp/libqwebp.so /opt/qt/plugins/imageformats/libqwebp.so
```

复制 WebP 插件到私有 SDK 后，预览测试和发行包使用相同实现。检查环境中的 `/usr/share/doc` 保留了 libgcc-s1、libstdc++6 和 libbz2-1.0 的版权文件。精简镜像可通过 `RIWODROP_RUNTIME_NOTICES` 指定另一个具有相同子目录结构的目录。

```sh
cd /work
export PKG_CONFIG_PATH=/opt/deps/lib/pkgconfig LD_LIBRARY_PATH=/opt/deps/lib
cmake -S app -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  '-DCMAKE_PREFIX_PATH=/opt/qt;/opt/deps' -DOPENSSL_ROOT_DIR=/opt/deps \
  -DRIWO_OPENSSL_INSTALL_PREFIX=/opt/deps -DRIWO_SOURCE=/work/riwo \
  -DRIWODROP_WEBP_PLUGIN=/work/webp/libqwebp.so -DRIWODROP_DETECT_CACHE=/work/cache \
  -DRIWODROP_BUNDLE_OCR=ON -DRIWODROP_TESTS=ON -DRIWODROP_UBUNTU_1804=ON
cmake --build build --parallel 4
QT_MEDIA_BACKEND=ffmpeg ctest --test-dir build -C Release -j 2 --output-on-failure --no-tests=error
unset LD_LIBRARY_PATH
cpack --config build/CPackConfig.cmake -C Release -B /work/packages
cd /work/packages
sha256sum -c *.sha256
```

[封包检查](../cmake/CheckLinuxAbi.cmake)读取 GNU objdump 的版本引用和定义，将 glibc 与 2.27 对照，将 GCC、GLIBCXX、CXXABI 与包内运行库对照。DEB 自动扫描其余依赖，兼容系统的 `libgcc1` 和 `libgcc-s1` 两种包名。在无编译工具链的干净 18.04 环境再完成安装、启动、识别及卸载，并按[测试指南](testing.md)检查便携更新。

