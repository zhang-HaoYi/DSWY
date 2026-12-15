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
//   · 【r2 支持范围（P-T1：2026-10-27 方案 T1「engine PMX 数据入库」落地）】
//     头 / 顶点（位置/法线/UV/边缩放 + 追加 UV + 蒙皮 deform）/ 面 /
//     材质 / 材质纹理路径，以及全部尾部块——骨骼（含 IK 链）/ morph
//     （11 类偏移）/ 显示帧 / 刚体 / 关节（2.1 另有软体）全部解析入库；
//     偏移推进规则与 r1「整体跳过」逐字节相同（D1 硬红线：块顺序与门控表达式
//     不动，5 真样本全量 EOF delta=0 双重验证）。pmxDocument 的 *_count
//     字段口径由「跳过计数」改为「条目数」——恒等于对应容器 size()，本层
//     不再有任何跳过计数残留。顶点追加 UV 存扁平容器 add_uv（每顶点
//     add_uv_count 组 ×4 float），蒙皮 deform 走平行数组 vertex_deforms
//     （长度恒 == vertices.size()；pmxVertex 保持 36 字节不动，D2）。
//     入库 ≠ 驱动动画：本层仍不做骨骼绑定姿态求解、morph 位移应用与
//     VMD 动画播放（层级三不在范围，见手册 §5.2/§7）。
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
//     自身开销）。P-T1 新入库容器（add_uv/vertex_deforms/bones/
//     morphs/display_frames/rigid_bodies/joints/soft_bodies）
//     全部计入，逐项计法与真样本手算式见手册 §5.5。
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
///
/// 【P-T1 口径】pmxVertex 保持 36 字节一字不动（D2：改结构体会连带
/// min_stride 预检公式）；顶点的追加 UV 与蒙皮 deform（BDEF1/2/4、SDEF、
/// QDEF）改存 pmxDocument 的 add_uv（扁平 float，顶点序）与
/// vertex_deforms（平行数组，长度恒 == vertices.size()）。
struct pmxVertex {
    std::array<float, 3> position{0.0f, 0.0f, 0.0f};  ///< 坐标 XYZ
    std::array<float, 3> normal{0.0f, 0.0f, 0.0f};    ///< 法线 XYZ
    std::array<float, 2> uv{0.0f, 0.0f};              ///< UV（贴图坐标）
    float edge_scale = 1.0f;                          ///< 描边缩放（1.0 ≈ 1 像素）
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

// ============================================================================
// P-T1 入库结构（2026-10-27 方案 T1：尾部块与顶点扩展由「跳过」改「入库」）
//   布局依据 felixjones PMX 2.0/2.1 规范逐字段拆分；解析侧偏移推进与 r1
//   「整体跳过」逐字节相同（D1 硬红线）。纯值布局（无 string/vector）的
//   结构按 sizeof 整块进 byte_size；含 string 的结构按 pmxMaterial 先例
//   逐成员计（string 按 size()、std::array 按 sizeof、行内标量不计）。
// ============================================================================

/// 顶点蒙皮 deform（pmxDocument::vertex_deforms 元素，与 vertices 等长；
/// 72 字节纯值布局 POD —— static_assert 钉死）
struct pmxVertexDeform {
    uint8_t type = 0;  ///< 0=BDEF1 1=BDEF2 2=BDEF4 3=SDEF 4=QDEF
    std::array<int32_t, 4> bones{-1, -1, -1, -1};  ///< 参与骨骼下标（-1=无；BDEF1 只用 [0]，BDEF2/SDEF 用 [0..1]，BDEF4/QDEF 用 [0..3]）
    std::array<float, 4> weights{0.0f, 0.0f, 0.0f, 0.0f};  ///< 权重（BDEF1 恒 [0]=1.0；BDEF2 只存文件中的 bone1 权重，bone2 = 1-w 由消费方推）
    std::array<float, 3> sdef_c{0.0f, 0.0f, 0.0f};   ///< SDEF 参数 C（仅 type==3 有效，其余恒 0）
    std::array<float, 3> sdef_r0{0.0f, 0.0f, 0.0f};  ///< SDEF 参数 R0（仅 type==3）
    std::array<float, 3> sdef_r1{0.0f, 0.0f, 0.0f};  ///< SDEF 参数 R1（仅 type==3）
};

/// IK 链单环（pmxBoneIk::links 元素；纯值布局 → byte_size 按 sizeof 整块计）
struct pmxBoneIkLink {
    int32_t bone_index = -1;   ///< 链内骨骼下标（-1 = 无）
    uint8_t limit_flag = 0;    ///< 1 = 下方 limits 有效（角度限制开）
    std::array<float, 6> limits{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};  ///< 下限 xyz + 上限 xyz（弧度；limit_flag==1 有效）
};

/// 骨骼 IK 块（骨骼 flags bit5 置位时读取；未置位时 links 为空）
struct pmxBoneIk {
    int32_t target_index = -1;   ///< IK 目标骨骼下标
    int32_t loop_count = 0;      ///< 迭代次数
    float limit_radian = 0.0f;   ///< 限制角度（弧度）
    std::vector<pmxBoneIkLink> links;  ///< 链表（长度可为 0）
};

/// PMX 骨骼（pmxDocument::bones 元素）
struct pmxBone {
    std::string name;              ///< 骨骼名（local，通常日文）
    std::string name_en;           ///< 骨骼名（universal，通常英文）
    std::array<float, 3> position{0.0f, 0.0f, 0.0f};  ///< 位置 XYZ
    int32_t parent_index = -1;     ///< 父骨骼下标（-1 = 无）
    int32_t layer = 0;             ///< 变形层级
    uint16_t flags = 0;            ///< 骨骼标志位（bit0 尾接点为骨骼 / bit5 IK / bit8|9 继承 / bit10 固定轴 / bit11 局部轴 / bit13 外部父，见手册 §5.2）
    int32_t tail_bone_index = -1;  ///< 尾接点骨骼下标（bit0 置位有效）
    std::array<float, 3> tail_offset{0.0f, 0.0f, 0.0f};  ///< 尾接点偏移（bit0 未置位有效）
    int32_t inherit_parent_index = -1;  ///< 继承父骨骼（bit8|bit9 任一置位有效）
    float inherit_influence = 0.0f;      ///< 继承影响率 0..1
    std::array<float, 3> fixed_axis{0.0f, 0.0f, 0.0f};    ///< 固定轴方向（bit10 有效）
    std::array<float, 3> local_axis_x{0.0f, 0.0f, 0.0f};  ///< 局部坐标轴 X（bit11 有效）
    std::array<float, 3> local_axis_z{0.0f, 0.0f, 0.0f};  ///< 局部坐标轴 Z（bit11 有效）
    uint32_t external_parent_key = 0;  ///< 外部父 key（bit13；mmd-parser 仲裁为 uint32 键而非骨骼索引）
    pmxBoneIk ik;                     ///< IK 块（flags bit5 未置位时为空）
};

/// morph 偏移：group（type=0）与 flip（type=9，PMX 2.1）共用（8 字节 POD）
struct pmxMorphGroupOffset {
    int32_t morph_index = -1;  ///< 目标 morph 下标（-1 = 无）
    float influence = 0.0f;    ///< 影响率
};

/// morph 偏移：vertex（type=1）——顶点下标 + 位移（16 字节 POD）
struct pmxMorphVertexOffset {
    uint32_t vertex_index = 0;                  ///< 顶点下标
    std::array<float, 3> offset{0.0f, 0.0f, 0.0f};  ///< 位移 XYZ
};

/// morph 偏移：bone（type=2）——骨骼下标 + 平移 + 旋转四元数（32 字节 POD）
struct pmxMorphBoneOffset {
    int32_t bone_index = -1;                     ///< 骨骼下标
    std::array<float, 3> translation{0.0f, 0.0f, 0.0f};  ///< 平移 XYZ
    std::array<float, 4> rotation{0.0f, 0.0f, 0.0f, 1.0f};  ///< 旋转四元数 xyzw
};

/// morph 偏移：UV / UV1..UV4（type=3..7）——顶点下标 + vec4 偏移（20 字节 POD）
struct pmxMorphUvOffset {
    uint32_t vertex_index = 0;                  ///< 顶点下标
    std::array<float, 4> offset{0.0f, 0.0f, 0.0f, 0.0f};  ///< UV/UV1..4 偏移 xyzw（语义按 type 区分）
};

/// morph 偏移：material（type=8）——材质下标 + 运算标志 + 112 字节参数
/// （D7：params 原样存 std::array<float,28> 不解释语义，与 meta 同口径）
struct pmxMorphMaterialOffset {
    int32_t material_index = -1;  ///< 材质下标（-1 = 全部材质）
    uint8_t op = 0;               ///< 运算标志（0=加算 1=乘算 2=置入）
    std::array<float, 28> params{0};  ///< 112 字节材质参数原文（diffuse/specular/…/toon tint，见手册 §5.2）
};

/// morph 偏移：impulse（type=10，PMX 2.1）——刚体下标 + 局部标志 + 冲量（32 字节 POD）
struct pmxMorphImpulseOffset {
    int32_t rigid_body_index = -1;  ///< 刚体下标
    uint8_t local_flag = 0;         ///< 局部坐标标志
    std::array<float, 6> impulse{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};  ///< 速度 xyz + 扭矩 xyz
};

/// PMX morph（pmxDocument::morphs 元素；11 种类型，偏移按类型分列、
/// 同一 morph 只用其一——避免单一胖结构的虚胖计量）
struct pmxMorph {
    std::string name;      ///< morph 名（local，通常日文）
    std::string name_en;   ///< morph 名（universal，通常英文）
    uint8_t panel = 0;     ///< 显示面板分类（0=眉 1=眼 2=口 3=颊 4=其他 5..7=英文面板，原文照存）
    uint8_t type = 0;      ///< 0=group 1=vertex 2=bone 3..7=UV(UV..UV4) 8=material 9=flip(2.1) 10=impulse(2.1)
    std::vector<pmxMorphGroupOffset> group_offsets;       ///< type 0 / 9（flip）
    std::vector<pmxMorphVertexOffset> vertex_offsets;     ///< type 1
    std::vector<pmxMorphBoneOffset> bone_offsets;         ///< type 2
    std::vector<pmxMorphUvOffset> uv_offsets;             ///< type 3..7
    std::vector<pmxMorphMaterialOffset> material_offsets; ///< type 8
    std::vector<pmxMorphImpulseOffset> impulse_offsets;   ///< type 10（2.1）
};

/// 显示帧元素（pmxDisplayFrame::elements 元素；8 字节 POD）
struct pmxDisplayElement {
    uint8_t type = 0;    ///< 0=骨骼 1=morph
    int32_t index = -1;  ///< 对应骨骼/morph 下标
};

/// PMX 显示帧（pmxDocument::display_frames 元素）
struct pmxDisplayFrame {
    std::string name;      ///< 显示帧名（local）
    std::string name_en;   ///< 显示帧名（universal）
    uint8_t special = 0;   ///< 1 = 特殊显示帧（根/全部/表情等系统帧）
    std::vector<pmxDisplayElement> elements;  ///< 帧内元素
};

/// PMX 刚体（pmxDocument::rigid_bodies 元素）
struct pmxRigidBody {
    std::string name;              ///< 刚体名（local）
    std::string name_en;           ///< 刚体名（universal）
    int32_t bone_index = -1;       ///< 关联骨骼下标（-1 = 无）
    uint8_t group_id = 0;          ///< 碰撞组 id
    uint16_t no_collision_mask = 0;  ///< 不碰撞组掩码
    uint8_t shape = 0;             ///< 形状：0=球 1=盒 2=胶囊
    std::array<float, 3> size{0.0f, 0.0f, 0.0f};        ///< 形状尺寸 XYZ
    std::array<float, 3> position{0.0f, 0.0f, 0.0f};    ///< 位置 XYZ
    std::array<float, 3> rotation{0.0f, 0.0f, 0.0f};    ///< 旋转 XYZ（弧度）
    float mass = 0.0f;              ///< 质量（行内标量，byte_size 不计）
    float move_attenuation = 0.0f;  ///< 移动衰减
    float rotation_damping = 0.0f;  ///< 旋转阻尼
    float repulsion = 0.0f;         ///< 弹力
    float friction = 0.0f;          ///< 摩擦力
    uint8_t physics_mode = 0;       ///< 0=骨骼跟随 1=物理 2=物理+骨骼
};

/// PMX 关节（pmxDocument::joints 元素；位姿/限位/弹簧共 8 组 vec3 = 96 字节）
struct pmxJoint {
    std::string name;      ///< 关节名（local）
    std::string name_en;   ///< 关节名（universal）
    uint8_t type = 0;      ///< 0=弹簧6DOF 1=6DOF(2.1) 2=P2P 3=ConeTwist 4=Slider 5=Hinge（2.1）
    int32_t rigid_body_a = -1;  ///< 刚体 A 下标
    int32_t rigid_body_b = -1;  ///< 刚体 B 下标
    std::array<float, 3> position{0.0f, 0.0f, 0.0f};
    std::array<float, 3> rotation{0.0f, 0.0f, 0.0f};
    std::array<float, 3> position_min{0.0f, 0.0f, 0.0f};
    std::array<float, 3> position_max{0.0f, 0.0f, 0.0f};
    std::array<float, 3> rotation_min{0.0f, 0.0f, 0.0f};
    std::array<float, 3> rotation_max{0.0f, 0.0f, 0.0f};
    std::array<float, 3> position_spring{0.0f, 0.0f, 0.0f};
    std::array<float, 3> rotation_spring{0.0f, 0.0f, 0.0f};
};

/// 软体锚定（pmxSoftBody::anchors 元素；12 字节 POD）
struct pmxSoftBodyAnchor {
    int32_t rigid_body_index = -1;  ///< 锚定刚体下标
    uint32_t vertex_index = 0;      ///< 锚定顶点下标
    uint8_t near_mode = 0;          ///< near 标志
};

/// PMX 软体（pmxDocument::soft_bodies 元素；仅 PMX 2.1，2.0 文件无此块）
///
/// 注意 步进差额（2026-11-17 P-T1 实测登记）：现行解析对「物理头」固定推进
/// 25 字节，而 felixjones 规范与独立实现 mmd-rs 的字段合计为 24 字节
/// （group1 + mask2 + flag1 + b_link4 + clusters4 + mass4 + margin4 + aero4）。
/// P-T1 硬红线要求「读同样 n 字节」⇒ 本结构按规范读 24 字节字段后再读
/// 1 字节 reserved 保持 25 字节推进不变；真实 2.1 文件下该 1 字节差额
/// 归属未裁定（全部 fixture 均为 2.0，软体块从未被执行验证 —— 方案风险 #6
/// 「未用真样本验证」），待取得 2.1 真样本后单独决策，本轮不改步进。
struct pmxSoftBody {
    std::string name;              ///< 软体名（local）
    std::string name_en;           ///< 软体名（universal）
    uint8_t shape = 0;             ///< 0=TriMesh 1=Rope
    int32_t material_index = -1;   ///< 关联材质下标
    uint8_t group_id = 0;          ///< 碰撞组 id
    uint16_t no_collision_mask = 0;  ///< 不碰撞组掩码
    uint8_t flags = 0;             ///< bit0 B-Link / bit1 Cluster creation / bit2 Link crossing
    int32_t b_link_create_distance = 0;  ///< B-Link 创建距离
    int32_t cluster_count = 0;     ///< 簇数量
    float total_mass = 0.0f;       ///< 总质量
    float collision_margin = 0.0f; ///< 碰撞边距
    int32_t aero_model = 0;        ///< 空气动力学模型 0..4（V_Point..F_OneSided）
    uint8_t reserved = 0;          ///< 重点 步进差额字节（见上方结构注：规范 24 + 本字节 = 现行 25）
    std::array<float, 18> config{};  ///< Bullet 配置 12 项 + Cluster 6 项（VCF/DP/DG/LF/PR/VC/DF/MT/CHR/KHR/SHR/AHR + SRHR/SKHR/SSHR/SR_SPLT/SK_SPLT/SS_SPLT）
    std::array<int32_t, 7> iterations_stiffness{};  ///< V_IT/P_IT/D_IT/C_IT + LST/AST/VST
    std::vector<pmxSoftBodyAnchor> anchors;  ///< 锚定刚体表
    std::vector<uint32_t> vertex_pins;       ///< 顶点针（顶点下标表）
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

    // ── P-T1 入库容器（2026-10-27 方案 T1；原 r1「跳过计数」扩展点全部转正）──
    int32_t add_uv_count = 0;                  ///< 每顶点追加 vec4 组数（globals[1]；规范 0..4，越界按实际值推进/入库）
    std::vector<float> add_uv;                 ///< 追加 UV 扁平表（顶点序 × add_uv_count 组 ×4 float；add_uv_count==0 时为空）
    std::vector<pmxVertexDeform> vertex_deforms;  ///< 蒙皮 deform 平行数组（恒 == vertices.size()）
    std::vector<pmxBone> bones;                ///< 骨骼表（含 IK 链）
    std::vector<pmxMorph> morphs;              ///< morph 表（11 类偏移）
    std::vector<pmxDisplayFrame> display_frames;  ///< 显示帧表
    std::vector<pmxRigidBody> rigid_bodies;     ///< 刚体表
    std::vector<pmxJoint> joints;              ///< 关节表
    std::vector<pmxSoftBody> soft_bodies;      ///< 软体表（仅 PMX 2.1；2.0 恒空）

    // ── 条目数（r1 为「跳过计数」；P-T1 起恒 == 对应容器 size()，截断停走时
    //    为已入库条目数——本解析器不再有任何跳过计数残留）──
    uint32_t bone_count = 0;           ///< 骨骼块条目数（== bones.size()）
    uint32_t ik_bone_count = 0;        ///< 其中带 IK 标志的骨骼数（== bones 中 flags bit5 置位者）
    uint32_t morph_count = 0;          ///< morph 块条目数（== morphs.size()）
    uint32_t display_frame_count = 0;  ///< 显示帧块条目数（== display_frames.size()）
    uint32_t rigid_body_count = 0;     ///< 刚体块条目数（== rigid_bodies.size()）
    uint32_t joint_count = 0;          ///< 关节块条目数（== joints.size()）
    uint32_t soft_body_count = 0;      ///< 软体块条目数（== soft_bodies.size()；仅 PMX 2.1，2.0 恒 0）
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
