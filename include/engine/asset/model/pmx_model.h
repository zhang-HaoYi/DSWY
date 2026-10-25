#pragma once

// ==============================================================================
// engine/asset/model/pmx_model.h —— PMX 派生类与内容结构（engine 模型层 T3 后半）
//
// 模块用途：
//   · 定义 engine::asset 的 PMX 内容结构（pmxVertex / pmxMaterial /
//     pmxDocument）与两个派生类——单模型 `pmxModel`（D13）与目录模型组
//     `pmxGroupModel`（D14：目录=组），以及解析入口 `parse_pmx` /
//     `parse_pmx_group`——**engine 自研 PMX 2.0/2.1 二进制解析器**
//     （计划 D11：模型解析归 engine，不复用 rhi 任何加载器）。
//   · 内容结构为 engine 自有轻量布局（STL/POD 值成员，可安全放头文件）：
//     如实覆盖 D13 r1 子集 = 头（版本/模型名/注释）/ 顶点（位置/法线/UV/
//     边缩放）/ 面（三角索引）/ 材质（颜色因子与绘制标志）/ 材质纹理路径
//     （全局纹理路径表 + 材质下标引用）。
//   · `pmxModel` 持有解析产物 `pmxDocument`；`pmxGroupModel` 持有组内成员
//     `pmxModel`（目录 = 分发器的一个缓存条目，D14）。调用方拿 `model*` 后
//     按 `format()` 判别并 `dynamic_cast`（或先验已知 static_cast）向下转型。
//
// 语义要点：
//   · 【D13 r1 支持子集写死】头 / 顶点 / 面 / 材质 / 材质纹理路径。
//     **骨骼、IK、morph、显示帧、刚体、关节（2.1 另有软体）不实现**——
//     解析时这些块**整体跳过但偏移正确推进**（逐条目按规格步进到块尾，
//     不读崩、不越界），并把条目数如实记进 `pmxDocument` 的 `*_count`
//     扩展点字段（r2+ 在这些字段旁追加内容容器，解析侧由「跳过」改
//     「解析」——这就是本轮预留的接口形态）。顶点的追加 UV（0..4 组）与
//     蒙皮 deform 数据同样跳过不存（骨骼缺席时索引与权重无消费方）。
//   · 【D14 目录=模型组】`format=pmx` 且路径为**目录** →
//     `parse_pmx_group` 扫描目录**直接子项**中扩展名 `.pmx`（ASCII 大小写
//     不敏感，`.PMX` 同收）逐个解析装配成组；单文件 → `parse_pmx` 出
//     `pmxDocument`，由调用方构造 `pmxModel`。**目录存在但无任何 .pmx →
//     `unavailable`**（D14 写死）；成员按路径字节序升序（确定性装配）。
//   · 【D16 UTF-8 口径】PMX 字符串块按头部 encoding 标志读取（0=UTF-16LE、
//     1=UTF-8），**统一转成 UTF-8** 存入内容结构（UTF-16LE 含代理对处理，
//     非法序列 → U+FFFD 并 `_war`）；路径经 `file` 模块宽路径读取
//     （`std::u8string` → `fs::path`，中文目录/文件名安全，obj/gltf 同款）。
//   · 【宽松校验 + 错误恢复（2026-10-24 用户授权）】非规范但可恢复处打
//     `_war` 警告后**继续加载**：magic 首三字节 "PMX" 而第 4 字节异常、
//     2.x 未知小版本、globals>8、encoding 标志越界（回退 UTF-8）、追加
//     UV 数>4（按实际值推进偏移）、面索引越界（钳 0）、材质纹理引用越界
//     （置 -1）、尾部块跳不过去（停走保已解析内容）、文件尾多余字节等；
//     **只有完全错误才返回失败**：magic 不是 "PMX"、版本不在 [2,3)、
//     globals<8 或索引宽度非 1/2/4、核心块（头/顶点/面/纹理/材质）
//     截断或计数非法、未知顶点 deform 类型（无法推进偏移）。
//   · 【解析入口与错误语义】`parse_pmx` / `parse_pmx_group` 返回
//     `mylib::result<...>`，失败自带错误详情（invalid_argument / io_error /
//     parse_error / unsupported / unavailable，message 含块名与偏移定位）；
//     **公开接口不抛异常**（实现内捕获转失败值）。T4 分发器按计划 §5.6
//     映射：文件/目录不存在 → not_found（T4 存在性预检），解析失败 →
//     unavailable（message 带本层详情）。
//   · 【禁止回调 modelDispatcher 公开接口】本 TU 的解析/装配函数与派生类
//     构造由分发器在单 mutex **锁内**执行，回调 acquire/release/unload/
//     clear 等公开接口 = 锁内重入死锁（计划 §5.2 第 4 条、§7.6，头注与
//     手册逐字写死）。
//   · `byte_size()` 按计划 §5.4 公式：容器按 `size() * sizeof(element)`
//     （**非 capacity**）、`std::string` 按 `size()`（非 capacity）、行内
//     标量不计；**组 = 各成员 `byte_size()` 之和**（不含成员指针与容器
//     自身开销）。
//
// 线程口径：`parse_pmx` / `parse_pmx_group` 无共享全局态、无可变静态（每次
//   调用独立读文件、独立产出，组装配的目录扫描亦无缓存），可并发调用；
//   `pmxModel` / `pmxGroupModel` 实例构造后内容只读，`document()` /
//   `member*()` / `byte_size()` 只读查询可多线程并发；实例的构造与析构由
//   分发器在单 mutex 锁内管理（计划 D9，T4 落地）。本头无锁、无全局态。
//
// API 口径：查询返回裸值（`const pmxDocument&` / `size_t` / `const pmxModel*` /
//   `const std::vector<...>&`），操作类（解析/装配）返回 `mylib::result`；
//   不抛异常；`_war` 警告仅出现在实现 TU（`message/print.hpp`，宽松恢复
//   授权），失败日志归分发器。头依赖 = `model.h` + `mylib/result.hpp` +
//   标准库（`<array>`/`<cstdint>`/`<memory>`/`<string>`/`<vector>`）——
//   **零 rhi、零 nlohmann**（PMX 是二进制格式，无 JSON，D11/D12）。
// ==============================================================================

#include "model.h"

#include "../../../mylib/result.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace engine::asset {

/// PMX 单顶点（r1 子集：位置/法线/UV/边缩放；36 字节 = 9 个 float，无对齐填充）
struct pmxVertex {
    std::array<float, 3> position{0.0f, 0.0f, 0.0f};  ///< 坐标 XYZ
    std::array<float, 3> normal{0.0f, 0.0f, 0.0f};    ///< 法线 XYZ
    std::array<float, 2> uv{0.0f, 0.0f};              ///< UV（贴图坐标）
    float edge_scale = 1.0f;                          ///< 描边缩放（1.0 ≈ 1 像素）
    // 扩展点（D13）：追加 UV（0..4 组 vec4）与蒙皮 deform（BDEF/SDEF 权重）
    // r1 解析时按头部标志跳过不存；r2+ 骨骼轮在此追加字段（byte_size 同步改）。
};

/// PMX 材质（r1 子集：颜色因子 + 绘制标志 + 纹理/球面/卡通引用下标）
struct pmxMaterial {
    std::string name;                        ///< 材质名（local，通常日文）
    std::string name_en;                     ///< 材质名（universal，通常英文）
    std::array<float, 4> diffuse{1, 1, 1, 1};      ///< RGBA（A < 1 = 半透明）
    std::array<float, 3> specular{0, 0, 0};        ///< 高光 RGB
    float specular_strength = 0.0f;                ///< 高光强度
    std::array<float, 3> ambient{0, 0, 0};         ///< 环境色 RGB
    uint8_t flags = 0;                        ///< 绘制标志位（bit0 双面 / bit4 描边…，见手册）
    std::array<float, 4> edge_color{0, 0, 0, 1};   ///< 描边 RGBA
    float edge_scale = 1.0f;                  ///< 描边缩放
    int32_t texture_index = -1;               ///< → pmxDocument.textures；-1 = 无
    int32_t sphere_index = -1;                ///< 球面贴图 → textures；-1 = 无
    uint8_t sphere_mode = 0;                  ///< 0=关 1=乘算 2=加算 3=追加UV
    uint8_t toon_flag = 0;                    ///< 0 = 引用纹理表，1 = 内置卡通（0..9）
    int32_t toon_index = -1;                  ///< 按 toon_flag 解读的统一整数；-1 = 无
    std::string meta;                         ///< 脚本用附加数据（原文，不解释）
    int32_t surface_count = 0;                ///< 本材质覆盖的面顶点数（= 索引数，3 的倍数）
};

/// PMX 文档内容（parse_pmx 的产出；构造进 pmxModel / 组成员后只读）
struct pmxDocument {
    float version = 2.0f;               ///< 源文件版本（2.0f / 2.1f）
    std::string name;                   ///< 模型名（local，通常日文）
    std::string name_en;                ///< 模型名（universal，通常英文）
    std::string comment;                ///< 注释（local）
    std::string comment_en;             ///< 注释（universal）
    std::vector<pmxVertex> vertices;    ///< 顶点表
    std::vector<uint32_t> indices;      ///< 三角面索引（每 3 个一角；顺时针为正面，DirectX 口径）
    std::vector<std::string> textures;  ///< 纹理路径表（UTF-8，通常相对 PMX 文件所在目录）
    std::vector<pmxMaterial> materials; ///< 材质表（经下标引用 textures）

    // ── 扩展点占位（D13 r1 不实现；解析已正确跳过对应块并记录条目数）──
    //    r2+ 骨骼/morph 轮在此旁追加内容容器（如 std::vector<pmxBone> bones），
    //    解析侧同步由「跳过推进」改为「解析入库」——本字段即预留接口的锚点。
    uint32_t bone_count = 0;           ///< 骨骼块条目数（r1 跳过；仅计数）
    uint32_t ik_bone_count = 0;        ///< 其中带 IK 标志的骨骼数（r1 跳过；仅计数）
    uint32_t morph_count = 0;          ///< morph 块条目数（r1 跳过；仅计数）
    uint32_t display_frame_count = 0;  ///< 显示帧块条目数（r1 跳过；仅计数）
    uint32_t rigid_body_count = 0;     ///< 刚体块条目数（r1 跳过；仅计数）
    uint32_t joint_count = 0;          ///< 关节块条目数（r1 跳过；仅计数）
    uint32_t soft_body_count = 0;      ///< 软体块条目数（仅 PMX 2.1；2.0 恒 0）
};

/// PMX 单模型派生类：持有解析产物 pmxDocument（非拷贝非移动由基类钉死）
class pmxModel final : public model {
public:
    /// 按值接管路径与文档内容；format_ 恒为 modelFormat::pmx（无扩展名推断）
    pmxModel(std::string path, pmxDocument doc);

    /// 内容字节估算（计划 §5.4 公式：容器 size()*sizeof、string 按 size()）
    size_t byte_size() const noexcept override;

    /// 格式特有内容：解析产物文档（只读；实例构造后不变，可并发读）
    const pmxDocument& document() const noexcept;

    /// 【T9】纹理基目录 = 本 PMX 文件所在目录（纯路径运算，无 IO；不含尾分隔符）
    /// 用于把 document().textures[i] 的相对路径解析为可打开的实际路径。
    /// 目录路径为空（模型路径无父目录）时返回空串。
    std::string texture_base_dir() const noexcept;

private:
    pmxDocument document_;
};

/// PMX 目录模型组派生类（D14）：目录 = 分发器的一个缓存条目，成员按序持有
class pmxGroupModel final : public model {
public:
    /// 按值接管目录路径与成员（model 禁拷贝禁移动 ⇒ 成员以 unique_ptr 持有、
    /// 本类自身由 parse_pmx_group 就地构造后经 unique_ptr 传递，不走拷贝/移动）
    pmxGroupModel(std::string path, std::vector<std::unique_ptr<pmxModel>> members);

    /// 组字节估算 = 各成员 byte_size() 之和（计划 §5.4：不含成员指针与容器开销）
    size_t byte_size() const noexcept override;

    /// 成员数
    size_t member_count() const noexcept;

    /// 按序取成员：index 越界返回 nullptr（不抛异常）
    const pmxModel* member(size_t index) const noexcept;

    /// 成员表（只读引用；有效期 = 实例生命周期）
    const std::vector<std::unique_ptr<pmxModel>>& members() const noexcept;

private:
    std::vector<std::unique_ptr<pmxModel>> members_;
};

/// 解析单个 PMX 文件（2.0/2.1 二进制；UTF-8 路径经 file 模块宽路径读取）。
/// 成功返回文档（空文件/损坏 → 失败，PMX 无「空文档」语义）；失败返回自带
/// 详情的失败值（invalid_argument=空路径 / io_error=读取失败 /
/// parse_error=核心块截断或格式损坏（message 含块名+偏移） /
/// unsupported=版本不在 [2,3)）；可恢复的不规范处打 `_war` 后继续（见头注）。
/// 公开接口不抛异常；禁止回调 modelDispatcher 公开接口（锁内重入死锁）。
mylib::result<pmxDocument> parse_pmx(const std::string& path);

/// 目录 → 模型组装配（D14）：扫描 dir_path **直接子项**中 `.pmx` 文件
/// （扩展名 ASCII 大小写不敏感），按路径字节序升序逐个 parse_pmx 并构造
/// 组内成员。目录不存在/非目录 → io_error（T4 预检 not_found）；
/// 目录存在但无任何 .pmx → **unavailable**（D14）；单个成员解析失败 →
/// `_war` 警告后**抛弃该成员继续**（宽松恢复），全部失败 → unavailable。
/// 成功返回就地构造的组（model 禁移动 ⇒ 经 unique_ptr 传递）。
/// 公开接口不抛异常；禁止回调 modelDispatcher 公开接口（锁内重入死锁）。
mylib::result<std::unique_ptr<pmxGroupModel>> parse_pmx_group(const std::string& dir_path);

// ============================================================================
// T9：PMX 贴图（路径解析 + 图像解码）——归 engine 的 pmx 加载器
// ============================================================================

/// PMX 主贴图像素（RGBA8 紧密打包，**top-first / 不翻转**）
///
/// 方向口径（D10）：首行 = 图像**顶**行。PMX 的 v 向下（v=0 = 图像顶），
/// 而 DX12 `Texture2D(0,0)` 与 GL `glTexImage2D` 的首个 texel 都对应图像左上
/// ⇒ 两后端上传 top-first 即**天然同向，零翻转**（与 `rhi_ui_texture_impl.cpp`
/// 的 `flip=false` 一致）。若实测发现某一侧上下颠倒，修法为单侧着色器
/// `1.0 - v`（不改 CPU 数据、不改 engine 契约）。
struct pmxImage {
    uint32_t width = 0;   ///< 宽（像素）
    uint32_t height = 0;  ///< 高（像素）
    std::vector<uint8_t> rgba8;  ///< RGBA8 紧密打包，大小 = width*height*4
};

/// 解析 PMX 主贴图路径（**不读文件、不解码**）
///
/// 口径（D11）：`doc.textures[index]` 原样存储、可能带 `\` 分隔符、可能相对
/// PMX 所在目录 ⇒ 本函数做 `\`→`/` 归一 + 与 `model_path` 父目录拼接 +
/// UTF-8 合法性校验，产出可交给 `file::read_bytes` 的 UTF-8 路径。
/// 存在性**不校验**（读取失败归 `load_pmx_texture` 报 io_error）。
///
/// 失败错误码：`invalid_argument`（index 越界 / 路径为空 / 非 UTF-8）。
/// 不抛异常。
mylib::result<std::string> resolve_pmx_texture_path(const pmxDocument& doc,
                                                     const std::string& model_path,
                                                     int32_t index);

/// 读取并解码 PMX 主贴图（路径解析 + 字节读取 + 图像解码，三合一）
///
/// 口径（D7）：**禁止** `stbi_load(filename)`（内部 fopen，MSVC 下 UTF-8 窄串
/// 对中文/日文路径必然失败）⇒ 必须 `file::read_bytes`（宽路径）+
/// `stbi_load_from_memory`。解码恒定 4 通道 RGBA8、**不翻转**。
///
/// 失败错误码：`invalid_argument`（index 越界）；`io_error`（读取失败/不存在）；
/// `parse_error`（解码失败 / 非图像数据）。不抛异常。
/// 不驻留 `pmxDocument`（D9）：按需加载，缓存责任在调用方。
mylib::result<pmxImage> load_pmx_texture(const pmxDocument& doc,
                                          const std::string& model_path,
                                          int32_t index);

} // namespace engine::asset
