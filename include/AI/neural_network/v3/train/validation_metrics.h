// validation_metrics.h - T6：v3 检测评估指标（P/R/mAP50/mAP50-95）
//
// 职责：给验证轮的诊断表提供可复算的检测评估，输入按图的 detections / GT，输出
// 逐类 + all 的 precision、recall、mAP50、mAP50-95。只用于显示/诊断，不参与
// 训练 loss、best 判定、BN/优化器数值语义，也不改变验证图与现有可视化口径。
//
// 算法口径（与方案 T6 硬约束一致）：
// - 按图、按类 IoU 匹配：同类内 GT 与检测框贪心匹配（按 IoU 降序取最大，
//   每图每类独立）；IoU 阈值 0.5 用于 P/R 的基本匹配判定。
// - AP：101 点插值（recall 0..1 分 101 点），IoU 阈值 0.5:0.05:0.95（10 个阈值）；
//   mAP50 = AP@0.5；mAP50-95 = 10 阈值 AP 均值。
// - P/R：取最大 F1 阈值（按置信度降序的阈值扫描，F1=2PR/(P+R) 最大处的 P/R）。
// - 评估时纳入 conf>=0.001 的所有检测（由调用方解码端保证低 conf 解码）。
// - 空集 / 无检测 / 无 GT 给出确定结果（P/R/mAP 全 0，不崩、不 NaN）。
//
// 坐标口径：框统一用归一化 ltrb [0,1]（与 artifacts.cpp 的 targets/detections
// 一致）；越界框先夹到 [0,1] 再算 IoU。重复框由调用方解码端的 NMS 处理，本模块
// 不另做 NMS。

#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace AI::neural_network::v3::train {

// 一条检测框：归一化 ltrb + 类别 id + 置信度。
struct ValDetection {
    float l = 0.0f;
    float t = 0.0f;
    float r = 0.0f;
    float b = 0.0f;
    int class_id = 0;
    float confidence = 0.0f;
};

// 一条真值框：归一化 ltrb + 类别 id（无置信度）。
struct ValGroundTruth {
    float l = 0.0f;
    float t = 0.0f;
    float r = 0.0f;
    float b = 0.0f;
    int class_id = 0;
};

// 单类（或 all）的指标结果。
struct ValClassMetrics {
    std::string name;      // 类名；all 行由调用方填 "all"
    int class_id = -1;     // all 行 = -1
    int images = 0;        // 出现该类 GT 的图片数
    int instances = 0;     // 该类 GT 框总数（all = 全部类）
    float precision = 0.0f;
    float recall = 0.0f;
    float map50 = 0.0f;
    float map50_95 = 0.0f;
};

// 整个验证集的指标结果：逐类 + all（末行）。
struct ValMetricsResult {
    std::vector<ValClassMetrics> classes;  // 顺序与 class_names 一致
    ValClassMetrics all;                   // 汇总行（name="all", class_id=-1）
};

// 计算检测评估指标。
// detections[i] / grounds[i] 是第 i 张图的检测框 / GT 框（下标对应同一张图）；
// 两者长度可不同（无检测图给空 vector，无 GT 图给空 vector）。
// class_names 是类名表，长度决定输出类别数；不在表内的 class_id 被忽略。
// 返回结果恒含 class_names.size() 个逐类项 + 一个 all 项；无有效样本时各项全 0。
ValMetricsResult compute_validation_metrics(
    const std::vector<std::vector<ValDetection>>& detections,
    const std::vector<std::vector<ValGroundTruth>>& grounds,
    const std::vector<std::string>& class_names);

}  // namespace AI::neural_network::v3::train
