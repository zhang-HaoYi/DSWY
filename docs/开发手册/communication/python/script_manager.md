# communication / python script_manager 开发手册

> 模块文件：`include/communication/python/script_manager.hpp`（header-only，全部实现内联，无对应 `.cpp`）
> 命名空间：`python`
> 职责：递归扫描目录中的 `.py` 脚本，建立"规范化名称→路径列表"索引并提供查找。
> 交叉：返回类型用 `mylib::result<T, script_manager_error>`（自带错误枚举，非 `comm_result`）；分支总览 [../README.md](../README.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [类型定义](#2-类型定义)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [完整示例](#5-完整示例)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`ScriptManager` 是独立的小工具，与 python 环境管理解耦：只做"扫描 + 按名查找"。注意它定义了自己的错误枚举 `script_manager_error`，返回 `mylib::result<T, script_manager_error>`，不复用 `comm::communication_error`。

## 2. 类型定义

### 2.1 script_manager_error

| 枚举值 | 中文描述 | 触发 |
|---|---|---|
| `success` | 成功 | 正常 |
| `directory_not_found` | 目录不存在 | 定义于枚举（当前 `initialize` 走"不存在则创建"分支，未直接返回此值） |
| `create_directory_failed` | 创建目录失败 | 目录不存在且 `create_directories` 失败 |
| `not_a_directory` | 路径不是目录 | 目标存在但非目录 |
| `scan_failed` | 扫描目录失败 | `recursive_directory_iterator` 出错 |
| `invalid_script_name` | 无效脚本名称 | 定义于枚举（当前实现路径未返回） |
| `internal_error` | 内部错误 | 定义于枚举 |

### 2.2 ScriptManager 内部状态

| 字段 | 类型 | 说明 |
|---|---|---|
| `script_map_` | `unordered_map<string, vector<path>>` | 规范化名→相对路径列表 |
| `base_dir_` | `filesystem::path` | 基础目录（用于算相对路径） |

## 3. API 参考

```cpp
mylib::result<void, script_manager_error> initialize(const std::filesystem::path& directory);
mylib::result<PathList, script_manager_error> find_script(const std::string& script_name) const;   // PathList=vector<path>
const std::unordered_map<std::string, PathList>& get_all_scripts() const noexcept;
```

| API | 行为（与实现一致） |
|---|---|
| `initialize(dir)` | ① 存 `base_dir_=dir`、清 map；② `dir` 不存在→`create_directories`，失败→`create_directory_failed`；③ 存在但非目录→`not_a_directory`；④ `scan_directory`；⑤ 成功 success |
| `find_script(name)` | 规范化名查 map；**未命中→返回空列表 + success（不是 error）** |
| `get_all_scripts()` | 返回整张 map 只读引用 |

`scan_directory`：`recursive_directory_iterator`；仅收 `is_regular_file && extension()==".py"`；`normalize_script_name(filename)` 作键；值存 `relative(entry.path(), base_dir_)`（算不出相对路径时退回绝对路径）。

`normalize_script_name`：去 `.py` 后缀 + 转小写。

> ⚠️ **未找到脚本是"成功 + 空列表"，不是错误**：`find_script("不存在")` 返回 `ok()==true` 且 `value()` 为空。判断有无命中要查 `result.value().empty()`，而非 `result.ok()`。
>
> ⚠️ **同名脚本可对应多条路径**：map 的 value 是 vector。多个子目录下的同名 `.py` 会都进列表，`find_script` 返回全部。

## 4. 行为详解

### 4.1 规范化键

`.py` 判定用 `substr(size-3)==".py"`（大小写敏感），随后整体转小写。故 `Script.PY` 不会被当扩展名剥（`.PY`≠`.py`），但 `Script.py`→`script`。`find_script` 与建索引两侧都 `normalize_script_name`，匹配忽略大小写。

### 4.2 相对路径

索引存的是相对 `base_dir_` 的路径；`std::filesystem::relative` 失败（`ec`）时退回绝对路径，避免空路径。

## 5. 完整示例

```cpp
#include <communication/python/script_manager.hpp>
#include <iostream>

int main() {
    python::ScriptManager mgr;
    if (auto r = mgr.initialize("scripts"); !r.ok()) {
        std::cerr << "初始化失败: " << r.error_string() << "\n";
        return 1;
    }
    auto found = mgr.find_script("main");
    if (found.ok() && !found.value().empty()) {     // 注意：未命中也是 ok，要判 empty
        for (const auto& p : found.value()) std::cout << p.string() << "\n";
    } else {
        std::cout << "没有名为 main 的脚本\n";
    }
    return 0;
}
```

## 6. 常见问题

- **find_script 总返回空**：① 没先 `initialize`；② 脚本在别处（map 只含本次扫描结果）；③ 名字规范化不符（见 §4.1）。
- **改目录后没刷新**：`initialize` 会 `clear()` 重扫；重复调用即重建索引。
