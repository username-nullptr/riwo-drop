# 截图 OCR 第二轮优化

本文记录第二轮 Windows x64 对照。当前代码已移除 DirectML 分支。最新方案、数据及跨平台构建见[多语言 CPU 实验](ocr-multilingual.md)。

## 实测结果

硬件为 i7-13700KF 和 RTX 4060 Ti 8 GB，驱动 576.88。使用 Qt 6.5.2、MSVC 19.44、Release。对解压出的 ZIP 加入基准程序后，在不含开发工具的 PATH 下运行。每个样本预热模型后计时 4 次。一次计时覆盖检测、遮罩、识别、重试、排版，不含磁盘读取或界面显示。[初版](ocr-prototype.md)数据取自此前同机、同图、同轮数的记录。

| 方案 | 32 张选区完全匹配 | 纯图案误出字符 | 选区均值 | 选区 P95 | 916 × 654 首页均值 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 初版 CPU | 23 | 6 | 299.7 ms | 427.8 ms | 1901 ms |
| 优化版 CPU | 30 | 0 | 50.0 ms | 125.8 ms | 812 ms |
| 优化版 DirectML | 30 | 0 | 64.2 ms | 140.2 ms | 734 ms |
| PP-OCRv5 检测和移动端识别，CPU 对照 | 26 | 0 | 37.7 ms | 81.7 ms | 465 ms |

- 去掉空白后逐张比较，保留大小写、符号和简繁差异。P95 对 128 次选区计时排序，取第 122 个值。首页只测速度，仍有乱码、计数遗漏和阅读顺序错误。
- 两个优化包的 33 张输出全部一致。4 张无文字样本均返回空文本。其余 28 张共 387 个参考字符，逐图编辑距离总和从 11 降到 3。算式 `X + O = 10` 的 O 仍被识别为零。中文横幅的“文字便签”出现错字和多余引号。
- 新增的 16 张边界样本从 14 张完全匹配升到 15 张。编号、数字列、单个字母和快捷键均保留，单独的“口”仍读成 A。开发中使用了上述样本调整规则，不能把这个小样本的结果外推到其他应用。
- GPU 仅加速检测。首次检测含会话初始化，单次测得 CPU 155 ms、DirectML 1068 ms。预热后的时间不代表首次点击。用 Windows GPU Process Memory 计数器每秒采样，测试进程独占显存使用量在小选区阶段约 185 MiB，整页时最高观察到约 537 MiB。
- 首次执行另测固定中英混排样本，CPU 版完整调用 339 ms，再次 138 ms。工作进程约占 102 MiB 工作集，约 60 秒空闲后退出，66 秒时再次调用成功并创建新进程。该计时不包含程序启动。检测会话继续留在主进程。
- Paddle 对照使用相同的截图检测和区域筛选，逐框运行单个 PP-OCRv5 中文移动端识别模型及 CTC 解码。该模型在英文、中文上较好，但无法完整覆盖韩文和俄文，不能直接替代当前的多语言方案。本次未训练新权重，也没有打包此对照模型。

| Windows x64 | NSIS 安装包 | ZIP | ZIP 展开文件合计 |
| --- | ---: | ---: | ---: |
| 初版 CPU | 48.99 MiB | 60.21 MiB | 131.48 MiB |
| 优化版 CPU | 49.94 MiB | 61.40 MiB | 133.87 MiB |
| 优化版 DirectML | 59.19 MiB | 71.55 MiB | 155.43 MiB |

两版均通过封包自检和校验值核对。CPU 版通过 screenshot、ocr、ocr_bundled、ocr_optimized，DirectML 版通过后三项。没有运行安装向导或在 Linux 上验证。

## 实现和限制

- [检测器](../src/capture/textdetector.cpp)对可疑短工具栏做第二次缩放检测，补回标签旁的小计数。以实际笔画尺寸保护列表编号，并检查成组的几何形状和按钮前的图标。形状与单字符相近的图案仍会混淆。
- [识别入口](../src/capture/ocr.cpp)对密集小字直接从放大图开始，空结果再读原图。普通截图首轮仍启用全部语言。重试按已识别的文字选择中日韩或俄语模型，证据不足时保留多语言模式。
- [本地客户端](../src/capture/ocrclient.cpp)用独立线程串行传递灰度像素和模型名。[工作进程](../src/capture/ocrworker.cpp)复用已加载的 Tesseract 引擎，每次清空本页结果。工作进程缺失时回退到原来的命令行引擎，已实测。检测模型缺失时直接识别整图。
- 当时用 DirectML 1.15.4 验证显卡加速。Windows 混合版仍可用 `RIWODROP_OCR_DETECTION=0` 临时切回原始路径。

## 复现

先按[开发指南](development.md#windows)配置 Ninja Release。以下命令构建保留的 Windows CPU 混合方案。依赖由 [CMake](../cmake/OcrDetection.cmake) 获取并校验。

```powershell
cmake -S . -B build -DRIWODROP_BUNDLE_OCR=ON -DRIWODROP_TESTS=ON -DRIWODROP_OCR_DETECTION=ON -DRIWODROP_OCR_PADDLE=OFF
cmake --build build --target RiwoDrop window_test ocr_benchmark --parallel 8
ctest --test-dir build -C Release -R "^(screenshot|ocr|ocr_bundled|ocr_optimized)$" --output-on-failure
cpack --config build/CPackConfig.cmake -C Release -B build/fastcpu
$env:QT_QPA_FONTDIR = "$env:SystemRoot\Fonts"
$env:RIWODROP_BENCH_ONLY = "1"
.\build\ocr_benchmark.exe -platform offscreen test build/results 4 build-banner
$env:RIWODROP_BENCH_GUARDS = "1"
.\build\ocr_benchmark.exe -platform offscreen test build/guards 4
```

[基准程序](../test/ocr_benchmark.cpp)最后一个参数为界面样图目录，测试附件中的 `screens` 可替换 `build-banner`。不提供时只跑 9 张基础样本。清除 `RIWODROP_BENCH_GUARDS` 后恢复常规样本。清除 `RIWODROP_BENCH_ONLY` 后会交替运行原始流程和候选流程。

第二轮单模型对照已由[多语言识别器](../src/capture/ocrpaddle.cpp)取代，单模型数据仅作历史参考。
