# 截图 OCR 第三轮多语言 CPU 实验

后续的模型体积、识别回归和图标过滤对照见[第四轮量化实验](ocr-quantization.md)。

本轮记录 Windows 和 Linux x64 的 PP-OCRv5 原精度实验。后续正式构建采用[混合精度 CPU 方案](development.md#离线文字识别)，保留原版 Tesseract 构建和 Windows 混合构建。本轮移除了 DirectML 分支及其下载和打包逻辑，未训练或量化模型。

## 结果

按整张选区去掉空白后逐字比较。大小写、简繁、重音和标点均计入错误。韩语分词和排版质量需要另行检查。各组有重复素材，避免相加后解读成通用准确率。

| 样本 | CPU 混合版 | 多语言 CPU 版 |
| --- | ---: | ---: |
| 原有选区，包含 4 张无文字图片 | 30/32 | 32/32 |
| 边界样本，包含编号、单字、快捷键 | 15/16 | 16/16 |
| 字母 O 和数字 0 专项 | 31/48 | 46/48 |
| 韩文固定样图及界面 | 2/5 | 5/5 |
| 俄文界面 | 5/5 | 5/5 |
| 追加的日文、繁体、编号和路径 | 15/24 | 15/24 |

- 前五组与[第二轮](ocr-optimization.md)的 CPU 方案对照。新增 24 张用本轮改进检测框后的 Tesseract 混合方案对照。原有组和专项参与了开发调试，追加组在调试识别规则后才加入。数据来自项目界面与合成测试，规模较小。
- 原有 28 张含文字的选区共 387 个参考字符，编辑距离合计从 3 降到 0。另 4 张图案均输出空文本。单字「口」和算式 `X + O = 10` 均恢复正确。独立的 Consolas 大写 O 在 16、24 像素下仍读作 0。
- 追加组两版各有 17 个字符编辑错误。日文小假名、繁体转简体、遗漏计数、`O0O0` 读成 `0000` 仍有问题。新版还把一张 `DOC_001.pdf` 中的下划线读成空格。复制文件名、链接和编号时需核对原图。
- 整页截图只测性能。菜单按钮和停止按钮的图案不再多出「三」「口」，但某些图标仍读成「日」「①」，还有漏字、误读和跨栏阅读顺序问题。不能用选区得分代表整页效果。

## Windows 实测

i7-13700KF，Qt 6.5.2，MSVC Release。将基准工具放入各自解压的 ZIP，PATH 限于系统目录。预热后对 32 张选区和 1 张首页各测四次。计时含检测、识别、复核和排版，不含磁盘读图、界面操作和进程启动。P95 取 128 次选区计时的第 122 个值。按需加载的专用模型首次调用计入对应样本。

| 指标 | 第二轮 CPU 混合版 | 多语言 CPU 版 |
| --- | ---: | ---: |
| 选区平均 | 49.8 ms | 51.0 ms |
| 选区中位数 | 32.1 ms | 42.1 ms |
| 选区 P95 | 124.0 ms | 120.9 ms |
| 首页 916 × 654 平均 | 813 ms | 674 ms |
| 另测进程工作集最高采样值 | 561 MiB | 376 MiB |
| NSIS 安装包 | 49.94 MiB | 68.69 MiB |
| ZIP | 61.40 MiB | 78.03 MiB |
| ZIP 展开文件合计 | 133.87 MiB | 142.47 MiB |

- 首次调用单独用固定的中英样图测试，多语言版首读 205 ms，后两次各 62 ms。实际耗时随机器和首次使用的语言变化。基准结果里的首次检测和预热读取有重复检测，不应相加作为首次点击延迟。
- 内存另跑两轮，约每 50 ms 取样一次，混合版按同一时间基准进程与 OCR 子进程工作集之和计，可能重复计入共享页。多语言版在进程内执行。采样不能覆盖所有瞬时峰值，也不等同于整个桌面应用的常驻内存。
- 多语言版保留内存池时观察到约 541 MiB。完全关闭会使整页均值升至约 897 ms。最终选择大图推理后回收空闲块。专用识别会话按需创建，加载后仍驻留。
- 安装包多出 18.76 MiB。内置检测模型、四个识别模型及 CPU 运行库，不再同时打包 Tesseract、工作进程或显卡依赖。原版配置仍可单独构建。尚未运行 NSIS 安装向导。

## 实现与验证

[检测器](../src/capture/textdetector.cpp)去掉包含在大框内的重复框，在工具栏第二次检测时保留文字旁的小计数。识别前拆分相邻文字框重叠的边缘，避免把词尾再读一遍。

[识别器](../src/capture/ocrpaddle.cpp)按文字框先读通用模型。结合 CTC 位置范围、置信度和文字所属书写系统复核韩文、俄文和拉丁字母。只读出后半段数字时仍可能触发韩文复核。模型分数未经跨语言校准，专用模型也可能遗漏或误判。含多个零的短文本只有在逐字笔画能对齐、轮廓尺寸接近且存在带内部笔画和空心两种形状时，才利用同一行的字形差异复核。该方法不能消除字体本身的歧义。

[运行库](../src/capture/ocrmodel.cpp)从应用的 `ocr` 子目录加载。打包时检查运行库与[模型清单](../cmake/OcrModels.cmake)的 SHA-256。多语言构建缺少运行库或所需模型时返回识别失败，无文字时返回有效空串。Windows 已用缺失运行库、缺失通用识别模型分别验证。

- Windows x64 和 WSL2 Ubuntu 26.04.1 x86-64 的 `screenshot`、`ocr`、`ocr_bundled`、`ocr_optimized` 均通过。Windows 另验证默认 Tesseract 和混合版的 OCR 测试。没有运行全项目测试套件。
- Ubuntu 主机缺韩文字体，动态样例只检查数字和文件，固定韩文和中英韩混排仍检查文字。Linux TGZ 解包后复测相同的 131 张 PNG，逐张与 Windows 输出完全一致，含空白与整页。两端均通过封包自检和文件校验。
- Linux 试用包约 93.84 MiB，在本机 Ubuntu 26.04 环境编译，关闭了 `RIWODROP_UBUNTU_1804`。单独检查 ONNX Runtime 导入符号最高为 GLIBC_2.27。整包未做 Ubuntu 18.04 兼容性验证，不能替代正式 Linux 发行包。

## 复现

按[开发指南](development.md)先配置 Qt、Riwo 等依赖，建议每个引擎使用独立构建目录。在 Linux 新系统本地调试时可追加 `-DRIWODROP_UBUNTU_1804=OFF`，正式发布仍需遵循[兼容性指南](linux-1804.md)。

```sh
cmake -S . -B build -DRIWODROP_BUNDLE_OCR=ON -DRIWODROP_OCR_PADDLE=ON -DRIWODROP_TESTS=ON -DRIWODROP_OCR_WEIGHTS=fp32
cmake --build build --target RiwoDrop RiwoUpdater window_test ocr_benchmark --parallel 8
ctest --test-dir build -C Release -R "^(screenshot|ocr|ocr_bundled|ocr_optimized)$" --output-on-failure
cpack --config build/CPackConfig.cmake -C Release
```

[基准工具](../test/ocr_benchmark.cpp)可直接复测附件里的 `final3-main`、`final3-lang`、`final3-guard` 和 `final3-extra`。在项目根目录运行，替换样图目录即可。无需再安装生成样图时使用的字体。

```powershell
$env:RIWODROP_BENCH_REPLAY = "build-det/final3-main"
.\build\ocr_benchmark.exe -platform offscreen test build/replay 4
```

清除 `RIWODROP_BENCH_REPLAY` 后可用原有界面样图目录作为第 4 个参数重新生成样本。分别单独设置 `RIWODROP_BENCH_LANGUAGES=1`、`RIWODROP_BENCH_GUARDS=1`、`RIWODROP_BENCH_EXTRA=1` 切换专项、边界、追加样本。常规样本不带这些变量。混合构建设 `RIWODROP_BENCH_ONLY=1` 可跳过纯 Tesseract 计时。
