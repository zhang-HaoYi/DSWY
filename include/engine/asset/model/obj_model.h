#pragma once

// ==============================================================================
// engine/asset/model/obj_model.h —— OBJ 派生类与内容结构（engine 模型层 T3 前半）
//
// 模块用途：
//   · 定义 engine::asset 的 OBJ 内容结构（objVertex / objDocument）与派生类
//     `objModel`（final，继承 model），以及解析入口 `parse_obj`——
//     **engine 自写最小 OBJ 解析器**（计划 D11/§6：rhi 无 OBJ 解析通路，
//     T3 由 engine 自写，不复用、不改 rhi 任何代码）。
//   · 内容结构为 engine 自有轻量布局（STL/POD 值成员，可安全放头文件）：
//     `objDocument` 持展开后的顶点数组、三角形索引与 mtl/usemtl 名称引用。
//   · `objModel` 持有解析产物 `objDocument`（派生类存内容，基类只存格式与
//     位置，计划 §2 分工边界 1）；调用方拿 `model*` 后按 `format()` 判别并
//     `dynamic_cast<objModel*>`（或 static_cast）取 `document()`。
//
// 语义要点：
//   · 【r1 支持子集写死】`v` / `vn` / `vt` / `f`（多边形**扇形三角化** +
//     **负索引**按当前表长解析）+ `mtllib` / `usemtl` **名称引用**
//     （`mtllib` 文件名列表、`usemtl` 材质名去重登记）；
//     **不解析 mtl 内容**（材质留扩展点）；`o`/`g`/`s`/`l`/`p` 等其余
//     指令**跳过不报错**（OBJ 宽容惯例），注释 `#` 行内截断。
//   · 【错误语义】文件读取失败 → io_error（含 not_found 语义，详情进
//     message）；指令语法损坏（v/vn/vt 数值非法、f 角标索引越界/为 0、
//     f 不足 3 角）→ parse_error + **行号定位**。**公开接口不抛异常**。
//     T4 分发器按计划 §5.6 映射：文件不存在 → not_found（T4 存在性预检），
//     解析失败 → unavailable（message 带本层详情）。
//   · 【UTF-8 / 宽路径口径】路径按 UTF-8 解释、经 `file` 模块以
//     `std::filesystem::path`（宽字符）打开（中文路径安全，onnx_parser 先例）；
//     文件内容按 UTF-8 读取（自动剥离 UTF-8 BOM）；非 UTF-8 编码内容不转换。
//   · 【禁止回调 modelDispatcher 公开接口】loader（即本 TU 的解析函数与
//     派生类构造）在分发器单 mutex **锁内**执行，回调
//     `acquire`/`release`/`unload`/`clear` 等公开接口 = 锁内重入死锁
//     （计划 §5.2 第 4 条、§7.6，头注与手册逐字写死）。
//   · `byte_size()` 按计划 §5.4 公式：各内容容器按 `size() * sizeof(element)`
//     （**非 capacity**）、`std::string` 按 `size()`（非 capacity）、不含对象
//     自身开销、指针与对齐填充（objVertex 为 32 字节 = 8 个 float 的无填充 POD，可整块计）。
//
// 线程口径：`parse_obj` 无共享全局态、无可变静态（每次调用独立读文件、
//   独立产出），可并发调用；`objModel` 实例构造后内容只读，
//   `document()` / `byte_size()` 只读查询可多线程并发；实例的构造与析构由
//   分发器在单 mutex 锁内管理（计划 D9，T4 落地）。本头无锁、无全局态。
//
// API 口径：查询返回裸值（`const objDocument&` / `size_t`），操作类（解析）
//   返回 `mylib::result`；不抛异常、不打日志（错误日志归分发器）。
//   头依赖 = `model.h` + `mylib/result.hpp` + 标准库；实现 TU 另引
//   `file/file.hpp`——**零 rhi、零 nlohmann、零第三方 OBJ 库**（D11/D12）。
// ==============================================================================

#include "model.h"

#include "../../../mylib/result.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace engine::asset {

/// OBJ 展开后的单顶点（v/vt/vn 角标组合去重后的 POD 行；32 字节 = 8 个 float，无对齐填充）
struct objVertex {
    std::array<float, 3> position{0.0f, 0.0f, 0.0f};  ///< v（必有）
    std::array<float, 3> normal{0.0f, 0.0f, 0.0f};    ///< vn；该角无 vn 时为零（r1 口径，不做 has-flag）
    std::array<float, 2> uv{0.0f, 0.0f};              ///< vt；该角无 vt 时为零（同上）
};

/// OBJ 文档内容（parse_obj 的产出；构造进 objModel 后只读）
struct objDocument {
    std::vector<objVertex> vertices;           ///< 展开去重后的顶点（按 f 角标出现顺序）
    std::vector<uint32_t> indices;             ///< 扇形三角化后的三角形索引（每 3 个一角）
    std::vector<std::string> material_libs;    ///< mtllib 引用的 .mtl 文件名（**不解析 mtl 内容**）
    std::vector<std::string> material_names;   ///< usemtl 材质名（按首次出现去重登记；材质分派为扩展点）
};

/// OBJ 派生类：持有解析产物 objDocument（格式内容；非拷贝非移动由基类钉死）
class objModel final : public model {
public:
    /// 按值接管路径与文档内容；format_ 恒为 modelFormat::obj
    objModel(std::string path, objDocument doc);

    /// 内容字节估算（计划 §5.4 公式：容器 size()*sizeof、string 按 size()）
    size_t byte_size() const noexcept override;

    /// 格式特有内容：解析产物文档（只读；实例构造后不变，可并发读）
    const objDocument& document() const noexcept;

private:
    objDocument document_;
};

/// 解析 OBJ 文本文件（UTF-8 内容 + UTF-8 路径经 file 模块宽路径打开）。
/// 成功返回文档（空文件 = 成功的空文档）；失败返回自带详情的失败值
/// （io_error=读取失败 / parse_error=语法损坏含行号 / invalid_argument=空路径）。
/// 公开接口不抛异常；禁止回调 modelDispatcher 公开接口（锁内重入死锁）。
mylib::result<objDocument> parse_obj(const std::string& path);

} // namespace engine::asset
