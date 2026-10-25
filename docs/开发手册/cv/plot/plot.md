# plot 模块手册

> 模块文件：声明 `include/CV/plot/plot.h`；实现 `src/CV/plot/plot.cpp`
> 职责：基于 OpenCV 绘图原语的轻量图表绘制——折线图、混淆矩阵、标签分布柱状图、多图拼版。
> 交叉链接：[../io/stb_image.md](../io/stb_image.md)（结果落盘）、[../error.md](../error.md)、[../README.md](../README.md) §4

目录：
1. [模块定位](#1)
2. [引入方式与依赖](#2)
3. [类型定义](#3)
4. [API 参考](#4)
5. [行为详解](#5)
6. [完整示例](#6)
7. [常见问题](#7)

<a id="1"></a>
## 1. 模块定位

| 项 | 说明 |
|---|---|
| 职责边界 | 只输出 `cv::Mat` 画布；不负责显示与写文件（配 `CV::io::save_image` 使用） |
| 无第三方依赖 | 纯 OpenCV `line/rectangle/putText/polylines/circle`，不引 matplotlib/matplotlib-like 库 |
| 设计要点 1 | 单图公开函数与 `draw_charts` 拼版共用同一套匿名命名空间渲染核心（`render_line_chart` 等），保证单图与拼版布局一致 |
| 设计要点 2 | 字体统一 `cv::FONT_HERSHEY_SIMPLEX` + `LINE_AA`；Hershey 字体不支持非 ASCII，含中文时 `sanitize_text` 清洗 |
| 设计要点 3 | 内置 10 色 BGR 调色板；单序列固定用主色（蓝），多序列按序号循环取色 |
| 设计要点 4 | 所有校验拆成 `validate_config`（画布）与 `validate_xxx`（数据）两级，先校验配置再校验数据 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/plot/plot.h"    // "CV/cv.h" 已含
```

```text
plot.h
├── <string> / <vector> / <variant> / <opencv2/core.hpp>
├── #include "CV/error.h"
└── #include "mylib/result.hpp"
```

实现文件额外依赖：`<opencv2/imgproc.hpp>`、`message/print.hpp`、`<iomanip>`、`<sstream>`、`<map>`、`<cmath>`、`<type_traits>`。

<a id="3"></a>
## 3. 类型定义

### 3.1 `struct line_series`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | "" | 空则不进图例（非 ASCII 时以序号代替） |
| `x` | `std::vector<double>` | 空 | 空则自动取 `0..n-1` |
| `y` | `std::vector<double>` | 空 | 必填，不能为空 |

### 3.2 `struct line_chart`

| 字段 | 类型 | 说明 |
|---|---|---|
| `title` / `x_label` / `y_label` | `std::string` | 全部可空（空则不绘制；非 ASCII 清洗后为空亦不绘制） |
| `series` | `std::vector<line_series>` | 多条序列叠加同一坐标系，不能为空 |

### 3.3 `struct confusion_matrix_chart`

| 字段 | 类型 | 说明 |
|---|---|---|
| `title` | `std::string` | 可空 |
| `matrix` | `std::vector<std::vector<int>>` | 行 = 真实类，列 = 预测类；必须方阵、不得含负值 |
| `class_names` | `std::vector<std::string>` | 空则用 `0..n-1`；非 ASCII 时该类名以序号代替 |

### 3.4 `struct distribution_chart`

| 字段 | 类型 | 说明 |
|---|---|---|
| `title` / `x_label` / `y_label` | `std::string` | 可空 |
| `labels` | `std::vector<int>` | 类别 id 列表，内部自动统计计数；不能为空 |
| `class_names` | `std::vector<std::string>` | 空则用 id 数字 |

### 3.5 `struct plot_config`

| 字段 | 类型 | 默认值 | 约束（`validate_config`） |
|---|---|---|---|
| `width` | `int` | `800` | `> 0` 且 `>= 2*margin + 50` |
| `height` | `int` | `600` | `> 0` 且 `>= 2*margin + 50` |
| `margin` | `int` | `60` | `> 0`（实际绘图区按 `min(margin, min(w,h)/4)` 收敛，下限 8） |

### 3.6 内置配色常量

| 名称 | 值（BGR） | 用途 |
|---|---|---|
| `k_palette[0]` | (220,80,60) 蓝 | 主色，单序列固定使用 |
| `k_palette[1..9]` | 红、绿、橙、紫、青、褐、粉、黄、灰蓝 | 多序列循环 |
| `k_grid_color` | (230,230,230) | 网格线 |
| `k_axis_color` | (60,60,60) | 边框轴/图例外框 |
| `k_text_color` | (40,40,40) | 文字 |
| `k_white` | (255,255,255) | 画布底色 |
| `k_matrix_blue` | (200,80,20) | 混淆矩阵渐变深端 |
| `k_cell_border` | (200,200,200) | 混淆矩阵格子边框 |
| `k_separator_gray` | 150 | 拼版子图分隔线灰度 |

字体缩放：刻度 0.4 / 轴标签与图例 0.5 / 标题 0.6（均为常量，配置不可改）。

<a id="4"></a>
## 4. API 参考

### 4.1 `draw_line_chart`

```cpp
mylib::result<cv::Mat, cv_error> draw_line_chart(
    const line_chart& chart, const plot_config& config = {});
```

成功：`config.height × config.width` 的 `CV_8UC3` 白底画布。

| 失败点 | 返回 | message |
|---|---|---|
| `margin <= 0` | `invalid_param` | "绘图配置非法: margin 必须为正数, 实际 N" |
| `width <= 0 \|\| height <= 0` | `invalid_param` | "绘图配置非法: width/height 必须为正数, 实际 WxH" |
| `width < 2*margin+50 \|\| height < 2*margin+50` | `invalid_param` | "绘图配置非法: width/height 不得小于 2*margin+50=N, 实际 WxH" |
| `series` 为空 | `empty_input` | "绘制折线图失败: series 为空" |
| 某序列 `y` 为空 | `empty_input` | "绘制折线图失败: series[i] 的 y 为空" |
| 某序列 `x` 非空且 `x.size()!=y.size()` | `invalid_param` | "绘制折线图失败: series[i] 的 x/y 数量不匹配 (a vs b)" |

流程（与实现一致）：

1. `validate_config` → 失败即透传（`failure(cfg.error(), cfg.message())`）。
2. `validate_line_chart` → 同上。
3. 建白底画布，`render_line_chart(canvas, Rect(0,0,w,h), chart, config)`。
4. 返回画布。

渲染细节（`render_line_chart`）：

1. `plot_area_of(area, margin)` 求绘图区；该区宽或高 `< 10` 时直接 return（画布返回但图未绘制）。
2. 汇总所有序列的 x/y 极值（`x` 空的序列按索引取 `0..n-1`）；`pad_range` 两端各扩 5% 量程（`min==max` 时上下各扩 1）。
3. `nice_ticks` 生成 x/y 刻度（候选步长 `{1,2,5}×10^n`，取刻度数落在 4..8 的首个）。
4. `draw_grid_and_ticks` 画网格、刻度标签与深灰边框。
5. 标题（顶部水平居中）、x 轴标签（底部居中）、y 轴标签（左侧竖排旋转）。
6. 逐序列 `polylines`（线宽 2）；点数 `<= 50` 时叠加半径 3 的实心圆点。
7. 序列数 `>= 2` 且图例总宽 > 0 时，在绘图区右上角画图例框；框高受子区限制，序列过多按框高截断（`visible` 条）。

### 4.2 `draw_confusion_matrix`

```cpp
mylib::result<cv::Mat, cv_error> draw_confusion_matrix(
    const confusion_matrix_chart& chart, const plot_config& config = {});
```

失败：`validate_config` 同上；`matrix` 为空 → `empty_input`（"绘制混淆矩阵失败: matrix 为空"）；行长度不等于行数 → `invalid_param`（"matrix 不是方阵 (第 i 行长度 L != N)"）；含负值 → `invalid_param`（"matrix 含负值 (第 i 行出现 v)"）。

### 4.3 `draw_dataset_distribution`

```cpp
mylib::result<cv::Mat, cv_error> draw_dataset_distribution(
    const distribution_chart& chart, const plot_config& config = {});
```

失败：`validate_config` 同上；`labels` 为空 → `empty_input`（"绘制分布图失败: labels 为空"）。

### 4.4 `draw_charts`

```cpp
mylib::result<cv::Mat, cv_error> draw_charts(
    const std::vector<std::variant<line_chart, confusion_matrix_chart, distribution_chart>>& charts,
    int cols = 0,
    const plot_config& config = {});
```

| 参数 | 默认值 | 说明 |
|---|---|---|
| `charts` | — | 三种图表任意混合；空 vector → `empty_input`（"多图拼版失败: charts 为空"） |
| `cols` | `0` | `<= 0` 时自动取 `ceil(sqrt(n))`，再夹取到 `[1, n]` |

成功：单张 `config.height × config.width` 画布，子图按行优先填入等分网格，网格间画 1px 分隔线。

失败：

| 失败点 | 返回 | message |
|---|---|---|
| `charts` 为空 | `empty_input` | "多图拼版失败: charts 为空" |
| `validate_config` 失败 | 透传 | 同上 |
| 第 i 个子图数据校验失败 | 该子图对应的错误码 | `"多图拼版失败: charts[i] " + 子校验 message` |

流程（与实现一致）：

1. 两项前置校验。
2. `cols_eff = cols > 0 ? cols : ceil(sqrt(n))`，夹到 `[1, n]`；`rows = ceil(n / cols_eff)`。
3. 白底画布；逐格算 `cell` 矩形（最后一列/行取满边界，避免累积误差）。
4. `std::visit` 按类型选择 `validate_xxx` + `render_xxx`，直接绘制到同一张 canvas 的 `cell` 区域；校验失败记录 `err` 与 `err_msg` 并中断返回。
5. 全部子图成功后画分隔线（纵向 `cols_eff-1` 条、横向 `rows-1` 条）。

> ⚠️ 校验失败发生在**绘制过程中**：前面若干子图已经画进画布，但函数返回 failure，画布被丢弃。拼版前请自行逐个校验各 chart（或先单图渲染确认）。

> ⚠️ 每个子图内的序列配色按"该子图内序号"独立取（`palette_color(si, series_count)`），不同子图之间不共享色序。

<a id="5"></a>
## 5. 行为详解

非 ASCII 文本处理（`sanitize_text`）：

| 调用位置 | `fallback_index` | 含中文等行为 | 日志 |
|---|---|---|---|
| 标题 / x_label / y_label | 默认 `-1` | 置空（该文字不绘制） | `_war`："文本 "..." 含非 ASCII 字符，Hershey 字体无法渲染，已忽略" |
| 图例序列名 | 序列序号 `si` | 以序号字符串代替（如 `"0"`） | `_war`（同上，动作部分为"以序号 N 代替"） |
| 混淆矩阵类名 / 分布图类名 | 类别序号 | 以序号代替 | `_war` |

其他渲染细节：

| 主题 | 行为 |
|---|---|
| 数据点只有一个 | `polylines` 需 `size >= 2` 才画线；点数 `<= 50` 的圆点分支仍会画出一个点 |
| 序列名全部为空 | `max_w == 0` → 不画图例框（即使序列数 >= 2） |
| `margin` 过大 | `plot_area_of` 收敛到 `min(margin, min(w,h)/4)`（且不小于 8），不报错 |
| 极端配置 | `width == 2*margin+50` 时通过校验，但绘图区只剩 50px 宽；`render_xxx` 内 `area_plot < 10` 才静默跳过 |
| 混淆矩阵数值 | 蓝白单色渐变（`k_matrix_blue` → 白），按矩阵最大值归一 |
| 输出图像 | 恒 `CV_8UC3`、BGR 语义、白底 |
| 无文字换行 | `truncate_text` 会把过长文本裁到 `max_px` 并加 `".."` 结尾（用于刻度/类名等宽度受限场景） |

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

### 6.1 典型用法：训练损失折线 + 保存

```cpp
#include "CV/plot/plot.h"
#include "CV/io/stb_image.h"
#include <cstdio>

int main() {
    CV::plot::line_chart chart;
    chart.title = "training loss";        // ASCII；中文会被忽略并打警告
    chart.x_label = "epoch";
    chart.y_label = "loss";
    chart.series.push_back({"train", {0,1,2,3,4,5}, {2.30,1.42,0.95,0.61,0.44,0.35}});
    chart.series.push_back({"val",   {0,1,2,3,4,5}, {2.55,1.80,1.30,1.05,0.92,0.88}});

    auto img = CV::plot::draw_line_chart(chart);
    if (!img.ok()) { std::printf("%s\n", img.message().c_str()); return 1; }

    auto saved = CV::io::save_image(img.value(), "out/loss.png");
    std::printf("saved=%d %dx%d\n", static_cast<int>(saved.ok()),
                img.value().cols, img.value().rows);   // 预期输出：saved=1 800x600
    return 0;
}
```

画布为 `CV_8UC3`，满 `save_image` 的 3 通道要求；扩展名决定编码格式（此处 png）。

### 6.2 进阶用法：混淆矩阵 + 分布图拼版

```cpp
#include "CV/plot/plot.h"
#include "CV/io/stb_image.h"
#include <cstdio>
#include <random>

int main() {
    CV::plot::confusion_matrix_chart cm;
    cm.title = "confusion";
    cm.class_names = {"cat", "dog", "bird"};
    cm.matrix = {{42, 5, 3}, {4, 51, 5}, {2, 6, 47}};

    std::mt19937 rng(7);
    CV::plot::distribution_chart dist;
    dist.title = "label distribution";
    dist.x_label = "class";
    dist.y_label = "count";
    dist.class_names = {"cat", "dog", "bird"};
    for (int i = 0; i < 900; ++i) dist.labels.push_back(rng() % 3);

    CV::plot::line_chart loss;
    loss.title = "acc";
    loss.series.push_back({"acc", {}, {0.5, 0.62, 0.71, 0.8, 0.86}});

    // ① 三图拼版，cols=0 自动 ceil(sqrt(3))=2 → 2 列 2 行
    CV::plot::plot_config cfg;
    cfg.width = 1600; cfg.height = 900; cfg.margin = 70;
    auto sheet = CV::plot::draw_charts({loss, cm, dist}, 0, cfg);
    if (!sheet.ok()) { std::printf("拼版失败: %s\n", sheet.message().c_str()); return 1; }
    CV::io::save_image(sheet.value(), "out/report.png");     // 无第三参数

    // ② 单图亦可
    auto one = CV::plot::draw_confusion_matrix(cm);
    std::printf("one ok=%d ch=%d\n", static_cast<int>(one.ok()), one.value().channels());
    // 预期输出：one ok=1 ch=3
    return 0;
}
```

### 6.3 错误处理范式

```cpp
#include "CV/plot/plot.h"
#include <cstdio>

int main() {
    CV::plot::line_series s;
    s.y = {1, 2, 3};
    s.x = {1, 2};                        // 数量不匹配
    CV::plot::line_chart c;
    c.series.push_back(s);

    auto r = CV::plot::draw_line_chart(c);
    if (!r.ok()) {
        using CV::cv_error;
        switch (r.error()) {
            case cv_error::empty_input:   std::puts("数据为空"); break;
            case cv_error::invalid_param: std::printf("参数非法: %s\n", r.message().c_str()); break;
            default: std::puts(CV::cv_error_message(r.error()));
        }
        // 预期输出：参数非法: 绘制折线图失败: series[0] 的 x/y 数量不匹配 (2 vs 3)
    }

    CV::plot::plot_config bad;
    bad.margin = 0;                       // 先校验配置，数据合法也不看
    auto r2 = CV::plot::draw_line_chart(c, bad);
    std::printf("code=%d\n", static_cast<int>(r2.error()));   // 预期输出：code=2
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**图里中文全都不见了？**
Hershey 字体限制。标题/轴标签被置空，图例名与类名被替换成序号，同时有 `_war` 日志。要中文请改用系统字体渲染（本模块不提供）或在外部贴图。

**画布尺寸能任意设吗？**
有下限：`width`、`height` 都必须 `>= 2*margin + 50`。默认 `margin=60` 时下限 170。

**混淆矩阵能画非方阵吗？**
不能，`validate_confusion_matrix` 直接返回 `invalid_param`。多分类 vs 二分类的对比矩阵请拆成两张图或用折线/柱状表达。

**拼版能混合三种图表吗？**
可以，`draw_charts` 接受 `std::variant<line_chart, confusion_matrix_chart, distribution_chart>` 的任意序列，逐格按类型走对应渲染核心。

**为什么某个子图整块空白但没有报错？**
两种情况：`render_xxx` 的 `area_plot` 宽或高 `< 10`（子格太小，静默跳过）；或数据全部落在同一值（`pad_range` 已处理 min==max，通常仍会绘制）。先加大画布或减少 `cols`。
