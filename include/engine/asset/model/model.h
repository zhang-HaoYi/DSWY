#pragma once

// ==============================================================================
// engine/asset/model/model.h —— 模型抽象基类（格式 + 位置）（engine 模型层 T2）
//
// 模块用途：
//   · 定义 `engine::asset::model`：3D 模型类的抽象基类，**只管「这是什么格式、
//     在哪」**（format_ + path_），不持有任何格式内容——格式内容（glTF 场景树/
//     网格/材质、OBJ 顶点/面/mtllib 引用等）只存在于派生类（计划 §2 分工边界 1，
//     用户设计原话：基类存格式与位置、派生类存内容）。
//   · 提供三个通用查询：`format()`（谓词）、`path()`（规范化路径）、
//     `byte_size()`（纯虚：LRU 预算的计量单位，计量实现归派生类）。
//   · 调用方拿到分发器发出的 `model*` 后，按 `format()` 判别并向下转型
//     （dynamic_cast，或先验已知格式 static_cast）取格式内容；基类只承担
//     通用查询，不提供任何格式特有访问器。
//
// 语义要点：
//   · 【非拷贝非移动】拷贝/移动构造与赋值全部 = delete：实例的**内容地址被
//     缓存 key 与借出记账依赖**——分发器以 `unique_ptr<model>` 作缓存唯一
//     owner、对外只发非拥有裸指针，`release` 按裸指针反查条目做 borrow 增减
//     （计划 §4.2 注释、§3 cacheEntry、§5.3），地址一变记账即错乱；同时内容
//     本就只应由分发器构造一份，禁复制出第二份、禁移动换址。
//   · `format()` 谓词口径：返回裸 `modelFormat`（不返回 result）；构造后
//     `format_` 恒定不变，不做任何内容探测（显式格式 vs unknown 推断是分发器
//     职责，见 model_format.h 与计划 §5.1）。
//   · `path()` 返回**规范化后的路径**（`\`→`/`、`lexically_normal`、cwd 绝对化，
//     大小写不归一，计划 §5.1）——即缓存 key 的路径半区。规范化在分发器
//     `acquire` 时现场完成、以构造参数传入；**本类不自行归一**，只原样持有。
//   · `byte_size()` 纯虚：LRU 预算（`enforce_budget()`，计划 §5.4）的计量
//     单位；计量公式（内容容器按 `size() * sizeof(element)`、`std::string` 按
//     `size()`，均非 capacity；不含对象自身开销、指针与对齐填充）与具体计量
//     实现**全部归派生类**，基类不提供默认实现。
//   · 【失效与借出铺垫（计划 §5.3，不越权）】本类实例的创建与销毁归分发器
//     （T4，本轮未建），对外只发非拥有裸指针；「acquire/release 配对契约」
//     与「borrow 归零的 release / unload / clear / 分发器析构 / LRU 淘汰」
//     的失效口径**以分发器头注与手册为准**，本头只约定基类侧前提：地址稳定
//     （非拷贝非移动）+ 构造后只读。
//
// 线程口径：基类实例构造后进入只读状态（format_/path_ 不再变化）；只读查询
//   （`format()` / `path()`，及派生类实现的 `byte_size()`）可被多线程并发
//   调用，安全。实例的构造与析构由分发器（T4）在单 mutex 锁内管理（计划
//   D9 锁粒度裁决的预告措辞，细节归分发器手册）；本类自身不加锁、无共享
//   可变状态、无全局态。
//
// API 口径：谓词/查询返回裸值（modelFormat / const std::string& / size_t），
//   不返回 mylib::result、不抛异常；`byte_size()` 为纯虚函数、无实现体。
//   仅依赖同目录 model_format.h 与标准库 <cstddef>/<string>，**零 rhi 依赖**
//   （D11：模型层任何文件不 include 任何 rhi 头）。
// ==============================================================================

#include "model_format.h"

#include <cstddef>
#include <string>

namespace engine::asset {

/// 模型抽象基类：只存格式与规范化位置，格式内容在派生类（非拷贝非移动）
class model {
public:
    model(modelFormat format, std::string path);
    virtual ~model();

    model(const model&) = delete;                    // 内容地址被缓存 key 与借出记账依赖，禁移动
    model& operator=(const model&) = delete;
    model(model&&) = delete;
    model& operator=(model&&) = delete;

    /// 谓词口径：返回裸格式值（构造后恒定；不返回 result）
    modelFormat format() const noexcept;

    /// 规范化后的路径（缓存 key 的路径半区；由分发器构造时传入，本类不归一）
    const std::string& path() const noexcept;

    /// 内容字节估算（纯虚）：LRU 预算的计量单位，公式与计量归派生类（计划 §5.4）
    virtual size_t byte_size() const noexcept = 0;

protected:
    modelFormat format_;   ///< 格式（构造后只读）
    std::string path_;     ///< 规范化路径（构造后只读）
};

} // namespace engine::asset
