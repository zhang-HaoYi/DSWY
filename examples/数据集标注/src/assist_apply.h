#pragma once
// ============================================================================
// @file assist_apply.h
// @brief 数据集标注 · 模型辅助标注结果合并规则（纯数据逻辑，无 AI/UI 依赖）
// ----------------------------------------------------------------------------
// 规则：
//   1) 模型输出框与某个人工标注框重合度（IoU）>= 90%：调整人工框坐标，保留原标签；
//   2) 否则：直接新增模型框，标签按模型类名匹配已有标签，缺失时自动创建。
// ============================================================================

#include "annotation.h"

#include <string>
#include <vector>

namespace anno {

// 模型输出框（原图像素坐标 x/y/w/h）
struct assist_box {
    int class_id = -1;
    std::string class_name;
    bool protected_flag = false;
    double x = 0, y = 0, w = 0, h = 0;
};

struct assist_apply_stats {
    int adjusted = 0;        // 命中人工框并调整坐标的数量
    int added = 0;           // 新增模型框数量
    int labels_created = 0;  // 自动创建的标签数
};

// 近似判定阈值：90% 重合度（IoU）
inline constexpr double kAssistMergeIou = 0.90;

// 人工框与模型框的 IoU
double assist_box_iou(const bbox& manual_box, const assist_box& model_box);

// 把模型框合并进 rec.boxes；返回调整/新增统计
assist_apply_stats apply_assist_boxes(project& proj, image_record& rec,
                                      const std::vector<assist_box>& boxes,
                                      double iou_threshold = kAssistMergeIou);

} // namespace anno
