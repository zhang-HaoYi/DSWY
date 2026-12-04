# communication / adb ui_inspector 开发手册

> 模块文件：声明 `include/communication/adb/ui_inspector.hpp`，实现 `src/communication/adb/ui_inspector.cpp`（采集/解析在 `detail/ui_xml.cpp`）
> 命名空间：`comm::adb`
> 职责：`uiautomator dump` → 自包含最小 XML 解析 → `ui_node` 布局树与查询。
> 交叉：XML 解析层 [detail/ui_xml.md](./detail/ui_xml.md)、会话 [adb_session.md](./adb_session.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [类型定义](#2-类型定义)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [完整示例](#5-完整示例)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`ui_inspector`（PIMPL）采集一次设备布局树并缓存，`find_by_*` 查最近一次成功 dump。可离线 `parse()/parse_dump()` 纯函数解析（不碰设备）。

## 2. 类型定义

### 2.1 ui_rect

`left/top/right/bottom`（int，默认 0），**半开区间** `x∈[left,right)`、`y∈[top,bottom)`。方法 `width()/height()/empty()/contains(x,y)`。与 uiautomator `bounds="[x1,y1][x2,y2]"` 一一对应，不做坐标变换（与 T4 触控逻辑坐标同一系）。

### 2.2 ui_node

| 字段 | 来源 | 说明 |
|---|---|---|
| `tag` | 元素名 | uiautomator 为 `node`，根为 `hierarchy` |
| `attrs` | 全部属性（实体已解码） | clickable/enabled/... 从这里取 |
| `text` | `text` 属性 | 空则退到元素直接文本（trim） |
| `resource_id/class_name/package` | `resource-id`/`class`/`package` | |
| `bounds` | `bounds` 属性 | 缺省属性=全 0；属性存在但格式非法→`parse_error` |
| `depth/index` | 树深度 / `index` 属性（缺失=兄弟序号） | |
| `children` | 子节点（`unique_ptr`，按 XML 顺序） | |

方法 `find_first(pred)`（先序 DFS，含自身，命中返回指针，未命中 nullptr；空 pred 返回 nullptr）。

> ⚠️ **`ui_node` 深拷贝**：`children` 是 `unique_ptr`，故显式实现拷贝构造/赋值（递归复制，空子指针丢弃）；移动为默认。命中节点是**副本**，可随意保存/修改。

### 2.3 ui_dump / ui_stats / ui_options

`ui_dump`：`root`（tag="hierarchy"）、`raw_xml`、`rotation`、`rotation_source`、`captured_at_us`、`node_count`（含根）、`max_depth`。

`ui_stats`：`dumps/retries/failures/node_count/rotation/last_duration_us`。

`ui_options`：`device_tmp_path`（默认 `/data/local/tmp/mylib_ui.xml`）、`default_timeout_ms`（8000）、`retries`（1）、`retry_delay_ms`（200）、`max_nodes`（100000）、`max_depth`（200）、`probe_rotation`（true）、`cache_rotation`（**false**）、`log_throttle_ms`（1000）。

## 3. API 参考

```cpp
ui_inspector();  explicit ui_inspector(adb_config);  ui_inspector(adb_config, ui_options);
adb_result<ui_dump> dump(int timeout_ms = 8000);
adb_result<ui_node> find_by_text(std::string_view needle, bool exact = false);
adb_result<ui_node> find_by_resource_id(std::string_view resource_id);
adb_result<ui_node> find_by_class(std::string_view class_name);
static adb_result<ui_node> parse(std::string_view xml, std::string* error = nullptr);
static adb_result<ui_dump> parse_dump(std::string_view xml, std::string* error = nullptr);
ui_stats stats() const;  std::string last_error() const;  void clear_cache();
```

| API | 说明（与实现一致） |
|---|---|
| `dump(timeout_ms)` | `rm -f` 预清理 → `uiautomator dump <file>` → `exec-out cat <file>` → `rm -f` 清理；失败按 `retries` 重试；成功更新缓存与 stats |
| `find_by_text(needle, exact)` | 候选文本 = `ui_node::text` 非空取它，**否则取 `content-desc` 属性**；exact=完全相等，默认子串（大小写敏感） |
| `find_by_resource_id/class` | 完全相等，非空 |
| `parse/parse_dump` | 离线纯函数，不碰设备（单测用）；rotation 只来自 `<hierarchy rotation>`，取不到=0 且 source="default" |
| `clear_cache()` | 清最近 dump 与缓存 rotation |

> ⚠️ **未 dump 就 find → `invalid_state`；未命中 → `node_not_found`**（message 带查询条件与已 dump 节点数）。find 查的是缓存，不是设备。
>
> ⚠️ **`find_by_text` 的 content-desc 兜底**：图标按钮的文本常在 `content-desc` 里；text 为空时自动以它匹配。

## 4. 行为详解

### 4.1 fail-closed 预清理（与实现一致）

`rm -f <device_tmp_path>` **失败即整次尝试失败**（不执行 dump/cat），避免读到上一轮残留文件而假成功。dump 命令非零退出（参考模拟器实测 139=SIGSEGV）时仍继续取文件，只要内容能解析成 XML 就算成功。

### 4.2 rotation 探测

`probe_rotation=true` 时用 dumpsys 探测设备 rotation（复用 T4 touch_device 口径，与触控一致）；`cache_rotation=false` 默认每次 dump 重探（屏幕会旋转时不要开缓存）。

## 5. 完整示例

```cpp
#include <communication/adb/ui_inspector.hpp>

int main() {
    comm::adb::adb_config adb; adb.serial = "127.0.0.1:16480";
    comm::adb::ui_inspector insp(adb);
    auto dumped = insp.dump(8000);
    if (!dumped.ok()) return 1;
    // std::cout << dumped->node_count;
    auto hit = insp.find_by_text("设置");          // text 空则看 content-desc
    if (hit.ok()) { /* hit->bounds ... */ }
    else if (hit.error() == comm::adb::adb_error::node_not_found) { /* 未命中 */ }
    return 0;
}
```

## 6. 常见问题

- **`ui_dump_failed`**：uiautomator 无输出/空/非 XML/命令失败（且文件取不到）。检查设备是否前台可 dump。
- **`parse_error`**：bounds 非法、节点/深度超限、XML 语法错（detail/ui_xml.md 的 `xml_parse_error` 带行列定位）。
- **find 报 `invalid_state`**：还没 `dump()`，或 `clear_cache()` 后未重新 dump。
