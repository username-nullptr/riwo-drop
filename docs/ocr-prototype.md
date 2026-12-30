# Riwo Drop 截图文字检测初版

本文记录首轮对照。引擎复用与显卡实验见[第二轮优化](ocr-optimization.md)。最新数据和构建说明见[多语言 CPU 实验](ocr-multilingual.md)。

在 Windows x64 的 Release 版中，PP-OCRv5 先找文字区域，Tesseract 5.5.6 再识别文字。原型保留了原有 12 种语言、离线处理和重试逻辑。构建选项默认关闭。

## 测试结论

菜单和设置页的改善最明显。两张模拟菜单中，原来混入结果的 10 个图标全部消失，中英文菜单文字完整保留。单独选中同一列图标时，原型仍输出 5 个字符。适合继续试用，暂不建议默认启用。

| 按整张样本计，忽略空白 | 样本数 | 原版完全匹配 | 原型完全匹配 |
| --- | ---: | ---: | ---: |
| 模拟图标菜单 | 2 | 0 | 2 |
| 只有图案的选区 | 4 | 0 | 2 |
| 中英混排、韩文、单字、数字、算式和快捷键 | 6 | 5 | 5 |
| 中文和英文界面选区 | 10 | 1 | 8 |
| 额外复核的英文和俄文界面选区 | 10 | 1 | 6 |
| 合计 | 32 | 7 | 23 |

- 4 张纯图案样本的非空白输出共从 19 个字符降至 6 个。二维码和横幅插画返回空结果。窗口控制按钮仍然输出 `4`。
- 28 张含文字的样本共有 387 个参考字符。去掉全部空白，保留标点、大小写和简繁差异，按图计算 Levenshtein 编辑距离后求和。总编辑次数从 98 降至 11，字符错误率从 25.3% 降至 2.8%。额外复核的 10 张样本从 34/175 降至 7/175。
- 俄文标签页丢失计数 `2`。部分紧贴文字的图标仍被读为字母，算式中的 `O` 在两版中均被读成 `0`。整页首页截图还有漏字、乱码和阅读顺序问题，仅测耗时。
- 前 22 张用于开发。初版只按模型检测框遮罩，完全匹配由 6 张增至 13 张，两张模拟菜单仍混入图标。加入行内位置判断及局部对比度处理后达到 17 张。另 10 张在规则确定后复核。样本主要来自同一应用，无法据此估计其他软件、照片或任意截图的准确率。

## 速度和体积

测试机为 Intel Core i7-13700KF，Windows x64，Qt 6.5.2，MSVC 19.44。测试程序在实际解压的原型 ZIP 中运行，按图交替开关检测，每种模式各 4 次，共 264 次，同模式匹配结果在各轮一致。计时覆盖 `recognizeText()`、子进程、重试和结果整理，不含图像文件读取、面板显示或绘制。首次检测 340 × 190 的菜单用时 121.8 ms，包含加载 DLL、创建模型会话及首次推理，单独记录。

| 预热后每次调用的均值 | 原版 | 原型 |
| --- | ---: | ---: |
| 32 张选区 | 337.7 ms | 299.7 ms |
| 其中 6 张纯文字对照 | 289.4 ms | 307.5 ms |
| 其中 10 张额外复核选区 | 312.8 ms | 318.3 ms |
| 另测 1 张完整首页，916 × 654 | 2712.2 ms | 1901.4 ms |

少数复杂截图节省的时间拉低了均值。按每张图的四次均值比较，32 张选区中有 18 张原型耗时更长，配对耗时差的中位数为增加 1.9 ms。中文开关样本从 166 ms 变为 294 ms，横幅插画从 362 ms 变为 15 ms。

| 同一构建目录生成的 CPack 产物 | 原版 | 原型 | 增量 |
| --- | ---: | ---: | ---: |
| Windows NSIS 安装程序 | 41.46 MiB | 48.99 MiB | +7.53 MiB |
| Windows ZIP 便携包 | 51.35 MiB | 60.21 MiB | +8.86 MiB |
| ZIP 解压后文件合计 | 114.71 MiB | 131.48 MiB | +16.77 MiB |

DLL 为 12,418,080 字节，ONNX 模型为 4,819,576 字节。其余增量包括主程序和许可说明。安装包和 ZIP 均通过 CPack 运行时自检和 SHA-256 核验。未安装到系统，未测试 Linux。

## 实现与复现

[构建脚本](../cmake/OcrDetection.cmake)下载并校验 [Microsoft ONNX Runtime 1.22.0](https://github.com/microsoft/onnxruntime/releases/tag/v1.22.0) 和 [RapidOCR 提供的 PP-OCRv5 移动端检测模型](https://github.com/RapidAI/RapidOCR/blob/main/python/rapidocr/default_models.yaml)。可设置 `RIWODROP_DETECT_CACHE` 复用下载缓存。运行时只读本地文件。

[检测器](../src/capture/textdetector.cpp)首次使用时加载 CPU 会话，输入最长边限制为 1280，按概率图的连通区域生成水平矩形。对同行有较宽文字的独立方形区域做筛选。[识别流程](../src/capture/ocr.cpp)在白底上保留文字区域，必要时单独处理按钮背景。模型不可用时回退到原路径，模型成功但没有检测框时返回空文本。低分辨率单个符号、被排除的小字和旋转文字仍有风险。

按[开发指南](development.md#windows)配置 Windows x64 Ninja Release 构建目录，再在开发者 PowerShell 执行下列命令。比较体积时，分别用 `OFF`、`ON` 构建并指定不同的 CPack 输出目录。

```powershell
cmake -S . -B build -DRIWODROP_BUNDLE_OCR=ON -DRIWODROP_TESTS=ON -DRIWODROP_OCR_DETECTION=ON
cmake --build build --target RiwoDrop window_test ocr_benchmark --parallel 8
ctest --test-dir build -C Release -R "^(screenshot|ocr|ocr_bundled)$" --output-on-failure
cpack --config build/CPackConfig.cmake -C Release -B build/prototype
$env:QT_QPA_FONTDIR = "$env:SystemRoot\Fonts"
.\build\ocr_benchmark.exe -platform offscreen test build/results 4
```

[对照工具](../test/ocr_benchmark.cpp)默认使用 9 张模拟或固定样本。追加界面截图目录作为末尾参数可跑完整的 33 张。该目录应包含 916 × 654 的 `qml-home-zh_CN.png`、`qml-home-en.png`、`qml-home-ru.png`、`qml-general-english.png` 及 1180 × 800 的 `qml-general.png`。本次使用本机已有的 `build-banner` 目录。更换截图时应先核对裁剪坐标和参考文字。

输出包括输入 PNG 和 `results.json`，其中 `baseline`、`detected` 为实际文本，对应的 `Ms` 数组单位为毫秒。`expected` 缺失表示仅计时，空字符串表示无文字。`boxes` 为最终保留区域的左上角横坐标、纵坐标、宽和高。

原型包内检测默认启用。完全退出 Riwo Drop 后，在启动进程的环境中设置 `RIWODROP_OCR_DETECTION=0` 可临时关闭检测进行对照。
