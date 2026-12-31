# 混合精度 OCR 在第三方界面上的表现

固定[上一轮的 compact 权重](ocr-quantization.md)，用 Windows x64 CPU 跑了 12 款软件的 16 张公开截图。**最值得先改的是近方形框过滤。** 它删掉了 28 个原先能读对的短文本框，其中 19 个来自同一张表格。上一轮新增的图标模板又消除了 13 个独立误报，本批未发现模板额外误删正常文字。模型、安装包和产品代码均保持不变。

## 过滤的收益和代价

每一列按原图检测框计数，数字越小越好。每次识别都从原始 PNG 开始，保留相同的检测阈值、包含框去重、阅读顺序处理、识别模型和输出置信度门槛。

| 过滤配置 | 独立图标误报 | 图标混入文字 | 正确短文本消失 |
| --- | ---: | ---: | ---: |
| 关闭图标过滤 | 196 | 45 | 0 |
| 只开近方形框规则 | 133 | 45 | 28 |
| 原有规则，含菜单和前缀裁切 | 133 | 42 | 28 |
| 当前混合精度版，含新增图标模板 | 120 | 42 | 28 |
| 当前版只关闭近方形框规则 | 175 | 42 | 0 |

- 当前版消除原有 77 个独立误报，又新增 1 个，净减少 76 个（38.8%）。Writer 中，相邻的展开按钮被删除后，图片图标的实际裁切边界随之改变，开始输出 `M`。只数删除的检测框会漏掉这类问题。
- 在 45 个有图标干扰的混合框中，只有 3 个消除了图标字符。Gwenview 的 `回 Properties` 恢复为 `Properties`，Okular 和 Writer 分别恢复了 `Show Sidebar`、`Sections`。Dolphin 的 `田split`、`奋 Home` 和 Pot 的 `刘翻译` 仍然存在。
- 174 个关闭过滤时可正确读出的短文本框中，当前版保留 146 个，误删 28 个（16.1%）。去掉 Calc 后为 9/140（6.4%）。剩余 146 个短框输出未改变。当前版仅停用近方形框规则能恢复全部 28 个，但独立误报会增加 55 个。这个对照只在测试程序运行。

## 逐图复核

截图链接指向软件项目页面。[回放清单](../test/ocr-real-screens.json)记录原始 PNG 地址、尺寸和 SHA-256。箭头左侧关闭图标过滤，右侧为当前版本。最后一列是被删数量与原先读对的短文本数量，破折号代表没有符合统计条件的短框。

| 应用与场景 | 独立图标 | 图标混入文字 | 短文本误删 |
| --- | ---: | ---: | ---: |
| [LibreOffice Calc](https://www.libreoffice.org/) 表格 | 8 → 7 | 0 → 0 | 19/34 |
| [LibreOffice Writer](https://www.libreoffice.org/) 导航 | 13 → 10 | 4 → 3 | — |
| [Kate](https://apps.kde.org/kate/) 深色代码编辑器 | 19 → 5 | 8 → 8 | 3/34 |
| [KCalc](https://apps.kde.org/kcalc/) 标准 | 2 → 1 | 0 → 0 | 0/18 |
| [KCalc](https://apps.kde.org/kcalc/) 进制 | 4 → 2 | 0 → 0 | 3/39 |
| [Okular](https://apps.kde.org/okular/) PDF 批注 | 18 → 13 | 3 → 2 | 2/22 |
| [Dolphin](https://apps.kde.org/dolphin/) 文件管理器 | 13 → 9 | 8 → 8 | 0/1 |
| [Gwenview](https://apps.kde.org/gwenview/) 图片查看器 | 3 → 2 | 7 → 6 | — |
| [KeePassXC](https://keepassxc.org/screenshots/) 列表 | 23 → 8 | 1 → 1 | — |
| [洛雪音乐助手](https://github.com/lyswhut/lx-music-desktop) 歌单 | 2 → 1 | 2 → 2 | 0/12 |
| [Pot](https://github.com/pot-app/pot-desktop) 深色翻译窗 | 14 → 13 | 1 → 1 | 0/1 |
| [Pot](https://github.com/pot-app/pot-desktop) 浅色翻译窗 | 17 → 14 | 1 → 1 | 0/1 |
| [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) 皮肤 | 1 → 0 | 0 → 0 | 0/3 |
| [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) 菜单及设置 | 17 → 10 | 2 → 2 | 1/8 |
| [WinSCP](https://winscp.net/eng/docs/screenshots) 浅色双栏 | 19 → 11 | 6 → 6 | 0/1 |
| [WinSCP](https://winscp.net/eng/docs/screenshots) 深色双栏 | 23 → 14 | 2 → 2 | — |

### 28 个可确认的误删

| 应用 | 过滤前正确，过滤后消失 |
| --- | --- |
| Calc | 单元格地址 `C9` 和行号 `2` 至 `19` |
| Kate | 行号 `40`、`41`、`54` |
| KCalc 进制 | 二进制位 `0`、百分号 `%` 和阶乘键 `x!` |
| Okular | 工具栏 `13` 和正文段落编号 `3` |
| TrafficMonitor | 任务栏输入法状态 `中` |

[检测器](../src/capture/textdetector.cpp)在同一行存在较宽标签时，可能丢弃接近正方形且笔画较宽的框。标签即便离得很远也能触发条件。Calc 的行号与单元格内容、Kate 的行号与代码均满足这一条件。对比之下，KCalc 标准界面 10 个数字键全部保留。

另有可见文字在检测时已被截断或原先就读错，随后框被丢弃。包括 Calc 右侧被截断的菜单、KCalc 的平方根和幂运算键、Okular 目录的罗马数字页码。这些情况未计入 28 个。Writer 工具栏的粗体字母 B 也被前缀裁切，按字母式按钮图标单列。长文本也有局部变化，例如 Kate 截断文件名末尾少了一个点。未观察到原本正确的长标签整框消失。

## 统计边界

1. 逐图复核未过滤的 1,405 个原始框，记录检测框、消除邻框重叠后的实际裁切和达到输出门槛的文字。按原图的包含关系映射裁切或删除后的框，所有保留框均能唯一对应。校验测试程序当前配置与原版 `ocr_benchmark` 的最终全文和检测坐标，16/16 完全相同。五个模型文件的 SHA-256 与上一轮解包目录一致。
2. 独立图标统计 299 个仅含图形控件的候选框里实际输出文字的框数，包括窗口按钮、下拉箭头、勾选控件、滚动条和文件图形。一个框可包含多个控件，单个图标也可能分裂成多个框。混合误报按人工确认有图标多余字符的文字框计，每框最多计一次。字母式标志、格式按钮和难判定的图片内容不计入这两项。
3. 短文本按去空白后 1 至 2 个字符、过滤前人工确认读对的完整文本框统计，包括数字、运算符、中文标签和状态。原本就漏检、输出为空、读错、被截断或图标与文字混读的框不作分母。只统计过滤后输出整个消失的情况，未计算全页字符准确率。
4. 使用项目公开展示图，按原始尺寸整图输入，保留引擎内部的缩放逻辑。素材有重复布局和深浅配色，表格、代码行号的占比高，未覆盖高度小于 100 像素的窄选区、更多操作系统和缩放比例。此处比例只描述这批样本。

## 复测当前版

按[混合精度构建说明](ocr-quantization.md)编译基准程序。在项目根目录运行以下命令可下载原图，核实文件并生成当前版全文、坐标和耗时。来源内容若改变，校验会中止。清单仅用于回放，无整页标准答案。原版基准程序不含实验分组开关。

```powershell
$ErrorActionPreference = "Stop"
$inputDir = New-Item -ItemType Directory -Force build/ocr-real-input
$manifest = Get-Content -Raw -Encoding UTF8 test/ocr-real-screens.json | ConvertFrom-Json
foreach ($case in $manifest.cases) {
    $path = Join-Path $inputDir.FullName ($case.name + ".png")
    if (!(Test-Path -LiteralPath $path)) {
        Invoke-WebRequest -Uri $case.source -OutFile $path
    }
    if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $case.sha256) {
        throw "Screenshot changed: $($case.name)"
    }
}
Copy-Item test/ocr-real-screens.json (Join-Path $inputDir.FullName "results.json")
$env:RIWODROP_BENCH_REPLAY = $inputDir.FullName
.\build\ocr_benchmark.exe -platform offscreen test build/ocr-real-output 1
```

## 后续优先级

保留新增[图标模板](../src/capture/ocricons.cpp)。优先验证行号列、表格地址、成组按键的上下文保护，再对重复出现的图标加标签组合做局部重读。用新的软件截图检验改动，同时回放本批图和上一轮本应用截图，分别跟踪文字误删、独立误报和混合误报。
