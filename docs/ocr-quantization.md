# 第四轮截图 OCR 实验

**正式构建采用混合精度 CPU 方案。** Windows 和 Linux x64 的[默认配置](development.md#离线文字识别)使用 `RIWODROP_OCR_PADDLE=ON` 和 `RIWODROP_OCR_WEIGHTS=compact`。本轮 Windows 安装包比原精度版减少 24.51 MiB，平均选区识别时间几乎相同。

## 权重和安装包

三种 Windows x64 Release 包使用相同的识别、图标过滤和 CPU 运行库，只有模型文件不同。下表单位为 MiB，1 MiB 等于 1,048,576 字节。实际生成了 ZIP 和 NSIS 安装包，检查了 SHA-256 和封包运行环境，未执行安装向导。

| 配置 | 五个模型合计 | NSIS | ZIP | ZIP 展开后 |
| --- | ---: | ---: | ---: | ---: |
| 原精度 fp32 | 48.40 | 68.70 | 78.04 | 142.48 |
| 五个模型 INT8 权重 int8 | 13.21 | 39.17 | 48.34 | 107.28 |
| 混合精度 compact | 18.02 | 44.19 | 53.36 | 112.10 |

[转换工具](../tools/quantize-ocr.py)对常量卷积核和线性层做对称逐输出通道量化。保留小张量、偏置、字典和浮点激活。compact 使用原精度检测器，通用识别器的卷积权重存为 FP16、矩阵权重存为 INT8，其余三个识别器的大权重存为 INT8。以 ONNX Cast 和 Mul 常量表达式还原浮点权重，便于运行库在加载时折叠计算。此处 INT8 指模型权重的存储精度，推理仍以浮点运算为主。安装体积的下降不代表常驻内存或推理时间同比下降。

另外试过直接使用 [DequantizeLinear](https://onnx.ai/onnx/operators/onnx__DequantizeLinear.html) 以及对常量矩阵乘法输入做[动态量化](https://onnxruntime.ai/docs/performance/model-optimizations/quantization.html)。这两组在首轮选区筛选中均明显慢于原精度版，没有用于试用包。转换过程无需上传截图、训练或校准，Python 依赖只在构建机上使用。

## 识别回归

按选区逐张移除空白，再严格比较剩余文字、简繁、标点和大小写。专项和普通选区有少量重复素材，计数反映这组回归用例的通过情况，不能外推为通用准确率。整页不计入以下统计。

| 组别 | fp32 | int8 | compact |
| --- | ---: | ---: | ---: |
| 常规选区，含 4 张无文字图案 | 32/32 | 31/32 | 32/32 |
| O 与 0 | 46/48 | 44/48 | 46/48 |
| 韩文 | 5/5 | 4/5 | 5/5 |
| 俄文 | 5/5 | 5/5 | 5/5 |
| 单字、列表、编号、快捷键等 | 16/16 | 15/16 | 16/16 |
| 日文、繁体、标识符、路径等 | 15/24 | 17/24 | 16/24 |
| 总计 | 119/130 | 116/130 | 120/130 |
| 编辑距离之和，参考字符共 1,130 个 | 19 | 27 | 18 |

- 混合精度比原精度多对的 1 张是 Courier New 的 `C:/Logs/O0.txt`。其他 129 项按上述规则均无变化。该差异不足以证明量化能提升准确率。
- 五个模型都压成 INT8 后，出现下拉箭头多读成 7、韩文计数丢失、单字「口」漏读等问题。独立的同图中英韩回归也失败，该配置仅作对照。
- 两张独立的 Consolas 大写 O 仍然误读。日文小假名、简繁混用、链接和连续易混字符仍需核对。

## 速度

Windows x64，i7-13700KF，Qt 6.5.2，ONNX Runtime 1.22.0 CPU。基准程序放进每个 ZIP 的解压目录中，PATH 仅保留系统目录。先后按 fp32、int8、compact 和相反的顺序启动六个进程，每次预热后逐图重复两次。每种配置有 128 次选区计时、4 次首页计时。计时包含检测、裁剪、逐框识别和复核，排除磁盘读取与界面显示。专用模型按需首次加载的成本计入触发该模型的样本。

| 配置 | 32 张选区平均 | 中位数 | P95 | 916 × 654 中文首页平均 |
| --- | ---: | ---: | ---: | ---: |
| fp32 | 51.8 ms | 41.7 ms | 121.5 ms | 542 ms |
| int8 | 60.5 ms | 54.1 ms | 172.9 ms | 690 ms |
| compact | 51.5 ms | 41.5 ms | 116.6 ms | 537 ms |

[上一轮](ocr-multilingual.md)同一张首页平均 674 ms。这轮原精度版已经降到 542 ms。图标过滤能减少送给识别器的区域，不能将整个变化归因于量化。小于 1 ms 的选区均值差异按持平看待。

## 复杂界面

[图标过滤器](../src/capture/ocricons.cpp)只在检测到至少 8 个区域时启用。按相对背景的笔画强度匹配时钟、刷新、复制、菜单、便签等常见图形，也检查连续三个小点和成组的窗口控制按钮。匹配模板由[项目图形代码](../src/ui/art.cpp)在内存中绘制。标题栏图标与计数同框时保留计数。相邻文字框共享边缘时保留原裁剪边界，降低删掉首字或引入残余笔画的风险。俄文复核只参考当前截图已读到的西里尔字母。

先对比 12 张整窗界面，每次输入整张图。人工核对其中 24 个指定位置，不要求同一行的其他文字也正确。标题栏右侧的正确结果只有一个 0，刷新按钮和时钟不应输出任何字符。

| 指定位置正确数 | 上轮 CPU | 本轮 fp32 | 本轮 compact |
| --- | ---: | ---: | ---: |
| 12 张右上角人数及窗口按钮 | 0/12 | 11/12 | 11/12 |
| 6 种语言首页的刷新按钮 | 1/6 | 6/6 | 6/6 |
| 同 6 张首页的有效期时钟 | 2/6 | 6/6 | 6/6 |
| 合计 | 3/24 | 23/24 | 23/24 |

原先的 `83 0`、`0 三 □ ×` 等多余内容显著减少，刷新图标对应的 C、时钟对应的 ① 和多余数字也消失了。截图设置页的人数仍读成小写 o。中文首页仍漏掉一个标签计数，部分主题的背景插画仍产生标点。

另选未参与调整的 8 张界面，保持同样的标题栏判据，正确数从 0/8 升至 6/8。Aurora 和 Violet 主题的右侧计数变成了句号。20 张图都来自本项目，主题和语言间有相同的布局与图形。此结果只能说明这些控件上的变化，其他软件的自定义图标仍需实测。

## 构建与复测

在[开发环境](development.md)已配置的前提下，使用独立 Python 环境安装转换工具依赖。本轮使用 Python 3.9。首次构建会校验原模型及转换结果，已存在校验通过的转换缓存时直接复用。[模型清单](../cmake/OcrModels.cmake)在 CPack 封包时再次检查实际发出的文件。若只用 fp32，可跳过 Python。

```sh
python -m pip install -r tools/ocr-requirements.txt
cmake -S . -B build -DRIWODROP_BUNDLE_OCR=ON -DRIWODROP_OCR_PADDLE=ON -DRIWODROP_OCR_WEIGHTS=compact -DRIWODROP_TESTS=ON
cmake --build build --target RiwoDrop RiwoUpdater window_test ocr_benchmark --parallel 8
ctest --test-dir build -C Release -R "^(screenshot|ocr|ocr_bundled|ocr_optimized)$" --output-on-failure
cpack --config build/CPackConfig.cmake -C Release
```

可加 `-DPython3_EXECUTABLE=...` 指定安装依赖的解释器。将 `compact` 换成 `fp32` 或 `int8` 重建即可对照。试用包没有 Python、显卡依赖或备用 Tesseract。

Windows 和 WSL2 Ubuntu 26.04.1 x86-64 的 compact 构建均通过上述四项测试。Linux TGZ 约 69.16 MiB，使用本机工具链和 `RIWODROP_UBUNTU_1804=OFF` 构建，未验证 Ubuntu 18.04。Linux 解包后回放相同的 131 个样本和 12 张整窗图，输出与 Windows 完全相同，包括空白和错误。

使用[基准工具](../test/ocr_benchmark.cpp)复测数据附件。把 `RIWODROP_BENCH_REPLAY` 依次指向解压后的 `main`、`guard`、`lang`、`extra`、`ui` 或 `hold`。例如在 Windows 项目根目录运行以下命令。

```powershell
$env:RIWODROP_BENCH_REPLAY = "build-det/ocr-eval-v4/main"
.\build\ocr_benchmark.exe -platform offscreen test build/replay 4
```

也可以清除回放变量并指定 `RIWODROP_BENCH_UI=1`，将原有界面截图目录作为第四个参数传入，生成 12 张整窗组。附件保留了每种配置的逐图 JSON、坐标、输出、计时和人工核对表。
