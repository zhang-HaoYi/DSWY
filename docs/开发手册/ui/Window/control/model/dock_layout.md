# dock_layout 手册

> 模块文件：`include/UI/Window/control/model/dock_layout.h`（声明与实现同文件，全部内联）
> 职责：提供停靠布局的持久化系统 dock_layout，含布局数据结构（JSON 序列化）与布局管理器 dock_layout_manager（方案管理、捕获/应用、文件读写、自动保存）
> 交叉链接：[dock_system.md §4](./dock_system.md)、[base.md §4](../base.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

dock_layout 把 dock_system 的当前布局保存为可序列化的方案（scheme），支持多方案并存、从运行中的 dock_system 捕获、把方案应用回去、存盘与读盘、按间隔自动保存。保存内容包括面板位置尺寸、停靠区域、浮动状态、可见性、折叠状态与区域内排序。本头文件不含控件，是布局数据与管理器的集合。实现全部在头文件内。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/dock_layout.h>
```

依赖 `dock_system.h`（dock_system、dock_region、dock_panel）、`parser/json/json_value.h`（JSON 序列化与解析）以及标准库 fstream、sstream、chrono。JSON 读写走 parser::json::json_value，文件读写走 std::ofstream 与 std::ifstream。经 `mylib_ui_core` 目标使用，链接时需要 `mylib_parser`（json_value 的实现方）。

## 3 类型定义

`ui::control::dock_panel_layout_data`，单面板布局数据：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| id | std::string | 空 | 面板 ID |
| title | std::string | 空 | 标题 |
| region | dock_region | left | 停靠区域 |
| panel_rect | rect | 默认 rect | 浮动时的位置尺寸 |
| visible | bool | true | 是否可见 |
| floating | bool | false | 是否浮动 |
| collapsed | bool | false | 是否折叠 |
| order | int | 0 | 区域内排序 |

提供 to_json / from_json（走 parser::json）与三个公有静态解析工具 escape_json、extract_json_string、extract_json_int、extract_json_bool（手写字符串查找式解析）。

`ui::control::dock_region_layout_data`：region、size（默认 260）、visible、panels 向量，同样带 to_json / from_json。

`ui::control::dock_layout_scheme`，完整方案：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| name | std::string | 空 | 方案名，manager 内唯一 |
| description | std::string | 空 | 描述 |
| regions | std::vector<dock_region_layout_data> | 空 | 四个区域的布局 |
| floating_panels | std::vector<dock_panel_layout_data> | 空 | 浮动面板 |
| splitter_width | int | 4 | 分隔条宽度 |
| active_panel_count | int | 0 | 捕获时写入的计数 |

format_json_pretty(indent = 2) 当前直接返回 to_json() 的紧凑输出。

## 4 API 参考

### class ui::control::dock_layout_manager

方案管理：

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 添加/更新方案 | `void add_scheme(const dock_layout_scheme& scheme)` | 同名替换 |
| 删除方案 | `bool remove_scheme(const std::string& name)` | 找到返回 true |
| 查找 | `dock_layout_scheme* find_scheme(const std::string&)` 及 const 版本 | 找不到返回 nullptr |
| 方案列表 | `const std::vector<dock_layout_scheme>& get_schemes() const` / `size_t get_scheme_count() const` |  |
| 清空 | `void clear_schemes()` |  |

捕获与应用：

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 捕获 | `dock_layout_scheme capture_layout(dock_system* system, const std::string& name, const std::string& description = "")` | 从运行时状态生成方案并 add_scheme |
| 应用 | `void apply_layout(dock_system* system, const dock_layout_scheme& scheme)` | 恢复布局并 recalc_layout |

文件与自动保存：

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 存盘 | `bool save_to_file(const std::string& filepath, const std::string& scheme_name)` | 写单个方案的 JSON |
| 读盘 | `bool load_from_file(const std::string& filepath)` | 解析并 add_scheme |
| 启动自动保存 | `void start_auto_save(dock_system* system, const std::string& scheme_name, int interval_ms = 30000)` | 间隔下限 1000 毫秒 |
| 停止 | `void stop_auto_save()` | 析构时也会调用 |
| 状态 | `bool is_auto_save_enabled() const` |  |
| 推进 | `void update_auto_save()` | 到点则 capture_layout，需外部周期调用 |
| 间隔 | `void set_auto_save_interval(int interval_ms)` / `int get_auto_save_interval() const` |  |

快捷方式与回调：

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 手动保存 | `bool manual_save(dock_system* system, const std::string& name)` | capture_layout + on_layout_saved |
| 手动加载 | `bool manual_load(dock_system* system, const std::string& name)` | apply_layout + on_layout_loaded |
| 回调 | `set_on_layout_saved` / `set_on_layout_loaded` / `set_on_layout_applied` / `set_on_auto_save` | 参数都是方案名 |

## 5 行为详解

capture_layout 逐个区域（left、right、top、bottom）读取 dock_system 的区域尺寸、可见性与面板列表，面板数据取自 dock_panel 的 get_panel_info、get_bounds、is_visible、is_floating、is_collapsed，order 记录面板在区域向量中的下标。浮动面板从 get_floating_windows 取 window_rect 作为 panel_rect，region 记为 dock_region::floating。生成的方案经 add_scheme 进列表（同名替换）并返回。

apply_layout 先 set_splitter_width，再恢复区域尺寸与可见性；随后遍历方案里的面板，先 show_panel 再按数据 set_visible、set_floating、set_collapsed；浮动面板额外 set_bounds 恢复矩形。最后 recalc_layout 并触发 on_layout_applied。

自动保存是纯内存动作。update_auto_save 用 steady_clock 计时，到间隔后 capture_layout 刷新内存里的方案并触发 on_auto_save，不写文件。要落盘需要在 on_auto_save 回调里调 save_to_file。

JSON 方案的持久化格式为单个方案对象（name、description、splitter_width、regions 数组、floating_panels 数组），save_to_file 只写一个方案，load_from_file 一次读一个方案。

> ⚠️ apply_layout 不使用 panel_data.order 与 panel_data.region 恢复面板归属。面板回到它当前所在区域，区域内的排列顺序也不会按保存的 order 重排。order 与 region 只是序列化记录，跨会话重建面板位置需要调用方自行按这两个字段挂载。

> ⚠️ 自动保存不会写磁盘。start_auto_save 与 update_auto_save 只维护内存方案；文件落盘要走 save_to_file。

> ⚠️ update_auto_save 必须由外部周期调用（例如窗口主循环每帧一次），dock_layout_manager 自己没有线程或定时器。

> ⚠️ format_json_pretty 的 indent 参数未生效，输出就是 to_json 的紧凑格式。需要缩进可自行后处理。

## 6 旧版兼容接口

dock_panel_layout_data 的静态工具 escape_json、extract_json_string、extract_json_int、extract_json_bool 是早期手写 JSON 解析的遗留，现序列化已统一走 parser::json::json_value，这些函数只在个别工具路径使用。新代码不要依赖它们解析 JSON，用 from_json。

## 7 完整示例

```cpp
#include <UI/Window/control/model/dock_layout.h>

ui::control::dock_layout_manager mgr;

// 捕获当前布局为方案并存盘
mgr.capture_layout(dock, "coding", "写代码用的布局");
mgr.save_to_file("layout_coding.json", "coding");

// 换一套布局
mgr.manual_load(dock, "debug");

// 自动保存：每 30 秒刷新一次内存方案，落盘放在回调里
mgr.set_on_auto_save([&](const std::string& name) {
    mgr.save_to_file("layout_auto.json", name);
});
mgr.start_auto_save(dock, "coding", 30000);

// 主循环中
mgr.update_auto_save();
```

示例未编译运行。

## 8 常见问题

**保存的布局下次启动能自动恢复吗？**
load_from_file 读回方案后要用 manual_load 或 apply_layout 应用。恢复面板到区域的挂载顺序需要调用方按 order 与 region 字段处理（见 ⚠️）。

**方案名重复会怎样？**
add_scheme 对同名方案整体替换，不会合并。

**自动保存能直接写文件吗？**
不能。它只更新内存方案。把 save_to_file 挂到 set_on_auto_save 的回调里即可实现落盘。

**JSON 格式是什么？**
单方案对象，含 name、description、splitter_width、regions 数组与 floating_panels 数组，面板字段为 id、title、region、x、y、w、h、visible、floating、collapsed、order。
