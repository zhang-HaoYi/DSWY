# communication / adb detail/ui_xml 开发手册

> 模块文件：声明 `include/communication/adb/detail/ui_xml.hpp`，实现 `src/communication/adb/detail/ui_xml.cpp`
> 命名空间：`comm::adb::detail`（detail 符号跨 TU/单测使用，以 `DSWY_API` 导出，非对外承诺 API）
> 职责：UI 布局树采集与自包含最小 XML 解析（仅 `comm::adb` 内部与 tests 使用）。
> 交叉：公共门面 [../ui_inspector.md](../ui_inspector.md)、rotation 口径 [touch_device.md](./touch_device.md)。

## 1. 模块定位

T5 的采集/解析层，分三块：最小 XML 解析器（`parse_xml`）、元素树→公共节点树（`build_ui_tree`）、采集层（`capture_ui_xml`）。设备访问经可注入的函数式接口，采集/解析可完全离线单测。detail 符号跨 TU（含单测）使用，以 `DSWY_API` 导出（非对外承诺 API）；不 include process_pipe/thread_pool/memory_token。

## 2. 类型定义

### 2.1 xml_element（解析器输出）

`tag`、`attrs`（实体已解码）、`text`（元素内直接文本，已解码未 trim）、`children`（`unique_ptr`，按文档顺序）。与公共 `ui_node` 分离，便于单测解析器本身。

### 2.2 xml_parse_options（防爆上限）

| 字段 | 默认 | 说明 |
|---|---|---|
| `max_nodes` | 100000 | 元素总数上限 |
| `max_depth` | 200 | 嵌套深度上限（根=0） |
| `max_input_bytes` | 32 MiB | 输入字节上限 |

### 2.3 xml_parse_error（带定位）

`message`（中文，不含定位前缀）、`line/column`（1 基，0=未知）、`offset`（0 基字节）。`to_string()`→`行 L 列 C（偏移 O）：message`。

### 2.4 ui_tree_stat

`nodes`（含根）、`max_depth`（根=0）。

## 3. API 参考

```cpp
bool parse_xml(std::string_view xml, const xml_parse_options& options, xml_element& root, xml_parse_error& error);
adb_result<ui_node> build_ui_tree(const xml_element& root, ui_tree_stat& stat);
bool decode_bounds(std::string_view text, int& left, int& top, int& right, int& bottom);
int  rotation_from_hierarchy_value(std::string_view value);
int  rotation_from_hierarchy(const xml_element& root);
```

### 3.1 parse_xml 容错与失败（与实现一致）

支持元素/属性/实体/自闭合/注释/声明/CDATA；容忍前导日志行（`UI hierchary dumped to: ...`）、CRLF、根元素之后的垃圾。输入按 UTF-8，不做编码转换。全部失败返回 false + error，**不抛异常、不崩溃**。失败情形：输入为空/超限、找不到根元素、根未闭合、标签不匹配、注释/CDATA 未闭合、属性缺 `=` 或缺引号、非法/未知实体、节点数或深度超限。

### 3.2 build_ui_tree

填 `ui_node` 的 text/resource_id/class/package/bounds/depth/index，统计节点数与最大深度（失败时也写已处理部分）。**bounds 属性存在但格式非法 → `parse_error`**（message 含节点 tag 与原始值）；缺省 bounds 属性时为全 0。

### 3.3 decode_bounds

严格 `[x1,y1][x2,y2]`（允许空白与负号）；多余字符/缺括号/非整数返回 false。

### 3.4 rotation 归一

`rotation_from_hierarchy_value`：`<hierarchy rotation="N">` 的 N——AOSP Surface 枚举 `0/1/2/3`→`0/90/180/270`，度数 `90/180/270` 原样，其它 -1。`rotation_from_hierarchy(root)`：读根元素 `rotation` 属性同上。

> ⚠️ **bounds 非法是 parse_error 而非忽略**：节点带 bounds 属性但解析不出四个整数，会让整次 dump 失败（见 ../ui_inspector.md find/dump 语义）。

## 4. 采集层（capture_ui_xml，与头注释一致）

`rm -f` 预清理 → `uiautomator dump <file>` → `exec-out cat <file>` → `rm -f` 清理。**预清理失败即 fail-closed**（本次直接失败，不 dump/cat，避免读到残留假成功）；dump 命令非零退出（模拟器实测 139=SIGSEGV）仍继续取文件，内容能解析成 XML 即成功；失败按 `retries` 重试并留每次错误与清理状态。collect 层只做逻辑，不打日志、除 sleep 外无副作用（间隔 `retry_delay_ms`），日志由调用方打。`probe_device_rotation` 复用 touch_device 解析（`dumpsys input` SurfaceOrientation，退路 `wm size`+`dumpsys window displays` cur=WxH），与触控口径一致。

## 5. 完整示例（离线）

```cpp
comm::adb::detail::xml_element root; comm::adb::detail::xml_parse_error err;
comm::adb::detail::xml_parse_options opt;
if (comm::adb::detail::parse_xml(xml_text, opt, root, err)) {
    comm::adb::detail::ui_tree_stat stat;
    auto tree = comm::adb::detail::build_ui_tree(root, stat);   // adb_result<ui_node>
    // stat.nodes / stat.max_depth
} else {
    std::cerr << err.to_string() << "\n";   // 行列定位
}
```
