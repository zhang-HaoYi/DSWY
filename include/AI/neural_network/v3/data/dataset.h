// dataset.h - V3 T8 数据层（P1）：内部 Sample 表示 + NDJSON / YOLO-Pose txt / COCO-Pose 解析
//
// 内部表示（与 YOLO-Pose 16 位字段的语义一一对应）：
//   Sample{image, width, height, instances[]}
//   Instance{class_id, box(cx,cy,w,h 归一化), kpts[slot](x,y,vis 归一化，slot 为全局下标)}
// 坐标一律归一化到 [0,1]（落盘口径同真源）；像素坐标由 geometry.h 的变换族按 width/height 换算。
//
// 解析三种输入（全部消费同一个 KptSchemaConfig，类别表/槽位/vis 取值不硬编码）：
//   ① NDJSON：一行一个 Sample（image/width/height/instances，instances 含 class_id/box/kpts）；
//   ② YOLO-Pose txt：一行一个目标，14 字段（= 5 + num_keypoints*keypoint_dim），真源落盘格式；
//   ③ COCO-Pose：images[] + annotations[]（bbox 像素、keypoints 像素、vis 0/1/2）。
//
// 解析**不 fail-fast**：全部错误收进 diagnostics（每条带 错误码 + 行号 + 实例索引 + 类别），
// 调用方按需拒收。同一输入同一诊断序列（确定性）。
//
// vis 口径：YOLO 侧只接受 0/1（V3D3004）。COCO 的 v=2（标注但遮挡）按真源 §7.3 降级为 1
// 进入本链路（降级后仍要过「作物无点 / 本类 slot 有点 / 其余 slot 全 0」的结构校验）。
//
// 错误码见 schema.h（V3D3xxx）。

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "AI/neural_network/v3/data/schema.h"

namespace AI::neural_network::v3::data {

// 归一化点；vis 只允许 vis_absent / vis_present（schema 提供，真 schema 0/1）
struct Point {
    double x = 0.0;
    double y = 0.0;
    std::int64_t vis = 0;
};

// 归一化框（cx/cy/w/h ∈ [0,1]，w/h ∈ (0,1]）
struct Box {
    double cx = 0.0;
    double cy = 0.0;
    double w = 0.0;
    double h = 0.0;
};

// 一个实例：class_id + 框 + 每 slot 关键点（kpts.size() == num_keypoints）
struct Instance {
    std::int64_t class_id = -1;
    Box box;
    std::vector<Point> kpts;
};

// 一张图（一个训练样本）
struct Sample {
    std::string image;
    std::int64_t width = 0;
    std::int64_t height = 0;
    std::vector<Instance> instances;
};

// 解析结果：内容 + 诊断（ok() == diagnostics.empty()）
struct Dataset {
    std::vector<Sample> samples;
    std::vector<DataDiagnostic> diagnostics;
    bool ok() const noexcept { return diagnostics.empty(); }
};

// 单实例 / 单样本校验（追加诊断到 out，不 fail-fast）。
// line/instance 用于诊断定位（-1 = 不适用；YOLO-Pose 行式输入时 instance 传行内实例序号）。
void validate_instance(const KptSchemaConfig& cfg, const Instance& inst, int line, int instance,
                       std::vector<DataDiagnostic>& out);
void validate_sample(const KptSchemaConfig& cfg, const Sample& sample, int line,
                     std::vector<DataDiagnostic>& out);

// ① NDJSON（text 可含多行，空行跳过）
Dataset parse_ndjson(const std::string& text, const KptSchemaConfig& cfg);
Dataset parse_ndjson_file(const std::string& path, const KptSchemaConfig& cfg);

// ② YOLO-Pose txt（一行一个目标；同一 txt 的所有行属于同一张图）
Dataset parse_yolo_pose_txt(const std::string& text, const KptSchemaConfig& cfg,
                            const std::string& image, std::int64_t width, std::int64_t height);

// ③ COCO-Pose（keypoints 像素坐标 + bbox 像素；v=2 降级为 vis_present）
Dataset parse_coco_pose(const std::string& text, const KptSchemaConfig& cfg);

// NDJSON 序列化（6 位小数，与真源 gen_noise_data.py 落盘口径一致；确定性字节）
std::string to_ndjson_line(const Sample& sample);
std::string to_ndjson(const std::vector<Sample>& samples);

// 微网格口径（1e-6）：往返/可复现比较不做浮点近似 —— 两侧都量化到 1e-6 网格后比较整数，
// 生成器落盘 6 位小数 ⇒ 同种子同字节，往返解析后网格相等（误差 0，不是容差比较）。
std::int64_t to_micro(double v);
bool same_on_grid(const Sample& a, const Sample& b);
bool same_on_grid(const Instance& a, const Instance& b);

// 实例级类条件 mask（P3）：长度 keypoint_dim*num_keypoints，语义与 T7 loss 消费端一致 ——
//   - 作物类（slot == -1）整行 0；
//   - 本类 slot 的 vis=0（无标注）⇒ 整行 0；
//   - 本类 slot 的 vis=1 ⇒ 该 slot 的三元组为 1，其余 slot 全 0。
std::vector<float> instance_kpt_mask(const KptSchemaConfig& cfg, const Instance& inst);

}  // namespace AI::neural_network::v3::data
