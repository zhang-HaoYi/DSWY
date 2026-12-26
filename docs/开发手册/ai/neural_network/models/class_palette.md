# class_palette

> 模块文件：`include/AI/neural_network/models/class_palette.h`（声明与类型）＋ `src/AI/neural_network/models/class_palette.cpp`（实现）
> 职责：按类别条目数派生确定性的每类颜色（RGB），供 model 侧 v1/v2/v3 推理绘制共用；颜色不写入 class_name.txt、不从文件回读。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[model_manager.md](./model_manager.md)、[class_entries.md](./class_entries.md)、[../v3/demo.md](../v3/demo.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 颜色派生规则](#5-颜色派生规则)
- [6. T4 使用说明](#6-t4-使用说明)
- [7. 测试与验收](#7-测试与验收)
- [8. 易错点](#8-易错点)

## 1. 模块定位

T3/C5 的用户裁定：颜色不入文件，由程序按条目数量自行推导。本模块是这条判定的唯一落点：只依赖「类 id」与「条目数」两个输入，同一 count 恒返回同序同色，不同 count 的调色板长度随 count 变化，颜色两两不同。v1/v2 与 v3 的框绘制、标签底色共用同一份颜色；关键点绘制（T4）按条目槽位取用同一调色板。

| 与相邻模块的关系 | 说明 |
|---|---|
| [class_entries.md](./class_entries.md) | 条目数 = `ClassEntries::entries.size()`；颜色不写入条目文件 |
| [model_manager.md](./model_manager.md) | 模型目录读取类名/条目，绘制方据此取 count 与 class_id |
| [../v3/demo.md](../v3/demo.md) | model 交付程序推理绘制（inference_v1v2.cpp / inference_v3_stage.cpp）在 T4 接入本调色板 |

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/models/class_palette.h"
```

命名空间：`AI::neural_network`。头文件依赖标准库 `<cstddef>`、`<cstdint>`、`<vector>`（类型与常量），实现位于 `src/AI/neural_network/models/class_palette.cpp`，链接目标为静态库 `mylib_ai_neural_network`；不依赖 OpenCV。

## 3. 类型定义

### 3.1 ClassColor

| 字段 | 类型 | 含义 |
|---|---|---|
| r | std::uint8_t | 红通道 0..255 |
| g | std::uint8_t | 绿通道 0..255 |
| b | std::uint8_t | 蓝通道 0..255 |

`operator==` / `operator!=` 按三通道逐值比较；`ClassColor{60, 80, 220}` 是 RGB 序，OpenCV 的 `cv::Scalar` 是 BGR 序，绘制处需写 `cv::Scalar(c.b, c.g, c.r)`。

### 3.2 常量

| 常量 | 值 | 含义 |
|---|---|---|
| kClassPaletteBaseCount | 10 | 基表色数 |
| kClassPaletteBase | 10 项 ClassColor | 高区分度基表（RGB；与 src/CV/plot/plot.cpp 的 10 色 BGR 基表同色值） |

基表（RGB）：蓝 {60,80,220}、红 {220,60,60}、绿 {60,180,80}、橙 {255,150,0}、紫 {180,60,160}、青 {60,200,200}、褐 {120,90,60}、粉 {220,100,140}、黄 {0,220,220}、灰蓝 {110,130,150}。

## 4. API 参考

```cpp
std::vector<ClassColor> make_class_palette(std::size_t count);
ClassColor class_color_at(std::size_t class_id, std::size_t count);
```

| 函数 | 行为 |
|---|---|
| make_class_palette(count) | 返回长度恰好为 count 的调色板；count==0 返回空表；同一 count 重复调用返回同序同色；结果颜色两两不同 |
| class_color_at(class_id, count) | class_id < count 时等于 make_class_palette(count)[class_id]；class_id >= count 时按 class_id 索引确定性兜底（与调色板前缀稳定一致） |

## 5. 颜色派生规则

1. 第 0..min(count,10)-1 类：依次取基表前 count 项（蓝、红、绿、橙、紫、青、褐、粉、黄、灰蓝）。条目数 <= 10 时调色板即基表前缀；同一个类 id 在 count 不同的调色板里颜色相同（前缀稳定）。
2. 第 11 类起（i >= 10）：按索引固定黄金角步进生成 HSV（hue = (i*137 + attempt*29 + 17) % 360，sat = 180/204/228，val = 220/184 按 attempt 轮换），整数 HSV 转 RGB，遇已出现颜色则 attempt 递增顺延直到不重复。
3. 单色尝试上限：attempt 递增到大于 4096 仍未找到不重复色时接受当前色（不再保证两两不同）。该上限只对超大类别数（约 2160 色以上）可能触发；当前测试覆盖到 64 类且全部两两不同。
4. 颜色只依赖类 id 与条目数，不读文件、不写文件、不依赖当前时间/随机数/帧状态。

## 6. T4 使用说明

```cpp
#include "AI/neural_network/models/class_entries.h"
#include "AI/neural_network/models/class_palette.h"
#include "AI/neural_network/models/model_manager.h"

using namespace AI::neural_network;

// 读取条目（缺失/非法时回退空表，count 用模型 num_classes 兜底）
auto entries_r = mgr.load_class_entries(model_name);
const ClassEntries entries = entries_r.ok() ? entries_r.value() : ClassEntries{};
const std::size_t count = entries.entries.empty()
    ? static_cast<std::size_t>(num_classes)
    : entries.entries.size();
const std::vector<ClassColor> palette = make_class_palette(count);

// 绘制处（每个 class_id 一次）
// const ClassColor c = palette[class_id];   // 越界时用 class_color_at(class_id, count)
// cv::rectangle(frame, p1, p2, cv::Scalar(c.b, c.g, c.r), 2);
// 标签底色用同一颜色（cv::Scalar(c.b, c.g, c.r), cv::FILLED）
// 关键点：entries.entries[class_id].keypoint_slot >= 0 且非 protected 才画，
// 槽位 s 对应 pose 输出通道 [3s, 3s+3)，K = entries.keypoint_count()
```

- 调色板只在开始时派生一次，绘制循环里按 class_id 索引，不逐框重新派生。
- 旧纯类名文件（无 kpt_shape）只影响关键点绘制开关；框颜色仍由条目数派生。
- 仓库真实 pose 资产（examples/model/res/models/yolov8n-pose-关键点-框选/class_name.txt 及其 examples/yolov8_demo 数据副本）已为扩展格式（kpt_shape=3,3、asparagus protected、grass_a/b/c slot=0/1/2），颜色仍只按 4 个条目派生；旧纯类名文件仍兼容解析但不画关键点，且模型有 kp 输出时 v3 推理打一次缺少槽位元数据的 WARN（不改绘制门禁 fail-closed）。
- 缺失 class_name.txt 时按模型 nc 派生颜色，标签按 `cls<id>` 回退。

T4 实现落点（2026-12-26）：examples/model/run/visual_style.cpp 的 make_display_palette / display_color_for 是 v1/v2 与 v3 绘制共用的取色入口（v1 inference_v1v2.cpp:1049/1257，v3 inference_v3_run.cpp:1155 与 inference_v3_stage.cpp:1091/1113）；条目为空时以模型 nc 兜底，越界 class_id 走 class_color_at。单测 tests/ai/neural_network/test_model_linkage.cpp 的 display_palette_and_color 钉住派生/兜底/越界/负 id 行为（real_pose_asset_slot_metadata 钉住真实 pose 资产的 4 类槽位与绘制资格）；用法与取证见 [v3/demo.md](../v3/demo.md) §18。

## 7. 测试与验收

tests/ai/neural_network/test_class_entries.cpp 的 `class_palette.deterministic_and_unique` 用例钉住：count==0 空表；同一 count 两次结果相等；count=5/10/12/20/40/64 颜色两两不同；10 色基表逐项与预期 RGB 值一致；class_color_at 与整表一致；class_name.txt 序列化文本不含 color/rgb 字段且解析往返不变。CTest 目标 `test_class_entries`。

## 8. 易错点

| 易错点 | 后果 | 规避 |
|---|---|---|
| 直接把 RGB 传给 cv::Scalar | 红蓝颠倒 | 转成 cv::Scalar(c.b, c.g, c.r) |
| 每帧重新 make_class_palette | 重复分配且无必要 | 启动时派生一次 |
| 用条目数为 0 的调色板索引 | 越界 | count 兜底模型 nc；越界用 class_color_at |
| 把颜色写进 class_name.txt 或 config | 违反 C5 裁定 | 颜色只在内存派生 |
