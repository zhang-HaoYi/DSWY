// schema.h - V3 T8 数据层（P1/P3）：声明式类别-槽位 schema、确定性错误码、类条件 mask
//
// 唯一真源：E:\文档\work_space\python\除草机-框选-关键点模型\src\keypoint_schema.py
//   （转写见同目录 docs/数据集格式要求.md §2/§4/§8）。C++ 侧**不硬编码**类别索引与草种数：
//   nc / 类别名 / class→slot 映射 / KPT_SHAPE 全部来自声明式配置（JSON 或 T5 HeadSpec），
//   改配置零代码 —— 与 T5 multitask.h 的「改表零代码」同口径。
//
// 本项目 schema 口径（真源）：
//   YOLO-Pose 14 字段/行 = class_id cx cy w h + 3×slot(x,y,vis)
//   nc=4：0 asparagus（作物，只框、无关键点，slot=-1）
//         1/2/3 grass_a/b/c（各独占 1 个 slot：0/1/2）
//   KPT_SHAPE=(3,3)（3 个 slot × (x,y,vis)），vis 只用 0/1（2 是 COCO 语义对照，YOLO 侧收 FAIL）
//   跨种串通道（A 的点写进 B 的 slot）是本项目最大危险源 ⇒ V3D3003 硬拒。
//
// 错误码（确定性前缀 V3D3）：
//   V3D3001 行字段数不符          V3D3002 class_id 越界
//   V3D3003 跨种串通道            V3D3004 vis 非 0/1（或非整数）
//   V3D3005 作物类带关键点（结构性违规，红线）
//   V3D3006 关键点数 != KPT_SHAPE V3D3007 框非法（w/h<=0 / 越界）
//   V3D3008 坐标越界 / vis=0 但坐标未写 0
//   V3D3009 声明式配置非法        V3D3010 JSON/IO 解析失败
//   V3D3011 slot 被多个类别占用（配置级）  V3D3012 几何参数非法
//
// 与 T7 的对齐口径（mask 索引语义，见 data.md §4）：
//   - 数据层按**全局 slot**索引：[nc, 3*maxK] 中类 c 只在本类 slot 的三元组上为 1（作物整行 0）；
//   - T7 LossSpec::kpt_class_mask 按**类内点序号**索引（j = 0..ch/3-1）；
//   - 真 schema 下每草种 1 点 ⇒ 类内点序号恒 0；两者由 class_relative_index() 显式换算，
//     用例断言 LossSpec 派生结果与 MaskIndex::class_relative 逐元素相等（不改 T7 语义）。

#pragma once

#include <cstdint>
#include <string>
#include <tuple>
#include <vector>

#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::data {

enum class DataError {
    success = 0,
    line_field_count,       // V3D3001
    class_id_out_of_range,  // V3D3002
    cross_species_channel,  // V3D3003
    vis_invalid,            // V3D3004
    crop_with_keypoints,    // V3D3005
    kpt_count_mismatch,     // V3D3006
    box_invalid,            // V3D3007
    coord_invalid,          // V3D3008
    config_invalid,         // V3D3009
    parse_error,            // V3D3010
    duplicate_slot,         // V3D3011
    geometry_invalid        // V3D3012
};

// "V3D3001"（确定性前缀 + 三位序号）
std::string data_error_code(DataError e);
// 错误码的短说明（不含前缀）
std::string data_error_text(DataError e);
// ADL 重载：mylib::error_message(DataError) 也走这里
std::string error_message(DataError e);

// 一条诊断：错误码 + 类别/行号/实例索引（可缺省 -1 ⇒ 不适用）
struct DataDiagnostic {
    DataError code = DataError::success;
    std::string detail;
    int line = -1;      // 1-based 行号（NDJSON / YOLO-Pose txt）；-1 = 不适用
    int instance = -1;  // 实例下标（0-based）
    int class_id = -1;  // 行内 class_id；-1 = 未知
    std::string to_string() const;
};

// ── 声明式类别-槽位 schema ─────────────────────────────────────────────────
struct KptSchemaConfig {
    std::int64_t nc = 0;
    std::int64_t num_keypoints = 0;  // = KPT_SHAPE[0]（每实例 slot 数）
    std::int64_t keypoint_dim = 3;   // = KPT_SHAPE[1]；数据层只支持 (x,y,vis) ⇒ 必须 3
    std::vector<std::string> class_names;      // [nc]
    std::vector<std::int64_t> class_slot;      // [nc]：slot 下标；-1 = 该类别无关键点（作物）
    std::vector<std::int64_t> coco_category_ids;  // [nc] 或空（空 ⇒ COCO category_id == 类别下标）
    std::int64_t vis_absent = 0;
    std::int64_t vis_present = 1;

    bool has_keypoints(std::int64_t cls) const;      // false ⇒ 作物/无关键点
    std::int64_t slot_of(std::int64_t cls) const;    // -1 = 无关键点
    std::int64_t class_for_slot(std::int64_t slot) const;  // -1 = 该 slot 不属于任何类别
    std::int64_t class_for_coco_category(std::int64_t category_id) const;  // -1 = 未映射

    // 每类关键点通道数（作物 0；草种 = keypoint_dim×本类 slot 数 = 3×1）
    std::vector<std::int64_t> class_kpt_channels() const;
    // 每类通道起点（稀疏槽位口径：slot*keypoint_dim；作物/无槽位 = -1。未占用 slot
    // 保留为 padding，不压缩到前部）
    std::vector<std::int64_t> class_kpt_offset() const;
    // 全部槽位的 raw 关键点通道跨度 = keypoint_dim*num_keypoints（含未占用 slot 的
    // padding；与 T5 HeadLayout::kpt_channels 同值）
    std::int64_t kpt_channels() const;
    // {nc, keypoint_dim*num_keypoints}（与 T5 HeadLayout::loss_mask_shape 同形；真 schema [4,9]）
    std::vector<std::int64_t> loss_mask_shape() const;

    // 声明式配置自洽校验（V3D3009 / V3D3011）
    mylib::result<void> validate() const;
};

// 从 JSON 配置构造（键：nc / kpt_shape / class_names|names / class_kpt_slot /
// coco_category_ids / vis_absent / vis_present）
mylib::result<KptSchemaConfig> kpt_schema_from_json(const std::string& json_text);

// 从 T5 HeadSpec 派生（复用同一张草种表）。要求非作物物种 keypoints == 1：数据层每个
// 实例每个类别恰好 1 个 slot（KPT_SHAPE=(3,3)），多关键点物种属 T11 复核项 ⇒ V3D3009。
mylib::result<KptSchemaConfig> kpt_schema_from_head_spec(const HeadSpec& spec);

// 与 T5 HeadLayout 的一致性断言（nc / kpt_channels / class_kpt_channels / class_kpt_offset 全等）。
// 注意 mask 宽度口径不同（属 T11 复核项，已在 data.md 记录并在用例中钉住当前行为）：
//   - T5 HeadLayout::loss_mask_shape = {nc, 3*max_species_keypoints}（每物种最大关键点数）；
//   - 数据层 mask = {nc, keypoint_dim*num_keypoints}（KPT_SHAPE 槽位数）。
//   真 schema（每草种 1 点）下 T5 给 [4,3]、数据层给 [4,9]；[4,9] 与 T7 夹具口径
//   （每草种 K=3）的 HeadLayout 逐值相等 —— 用例 assert_layout_consistent 只比通道表，
//   mask 形状由用例分别断言两侧。
mylib::result<void> assert_layout_consistent(const KptSchemaConfig& cfg, const HeadLayout& lay);

// ── 类条件 mask（P3）────────────────────────────────────────────────────────
enum class MaskIndex {
    global_slot,     // 数据层口径：[nc, 3*maxK]，1 落在本类 slot 的三元组上
    class_relative   // T7 口径：1 落在类内第 j 个点的三元组上（j = class_relative_index）
};

// [nc * keypoint_dim*num_keypoints]（真 schema：4×9=36 个元素）
std::vector<float> class_kpt_mask(const KptSchemaConfig& cfg,
                                  MaskIndex index = MaskIndex::global_slot);

// cls 的 slot 在类内点序号（T7 口径）；非本类 slot 返回 -1
std::int64_t class_relative_index(const KptSchemaConfig& cfg, std::int64_t cls,
                                  std::int64_t slot);

}  // namespace AI::neural_network::v3::data
