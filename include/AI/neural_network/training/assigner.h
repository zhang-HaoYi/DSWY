// assigner.h - 目标分配器基类定义
// 提供检测训练中 GT→预测框 的正负样本分配抽象接口
//
// 功能：
// - Target 结构体（GT 框表示，xcycwh 格式）
// - AssignerResult 结构体（分配结果：类别/框/软标签分数）
// - AssignerBase 抽象基类（纯虚 assign / type / configure）
// - AssignerFactory 工厂函数类型（用于插件注册）
//
// 分配器输入约定：
// - anchor_centers: 每个 anchor 的固定网格中心（与 pred_boxes/gt_targets 处于同一坐标系，
//   通常为像素空间；用于 center-in-GT 过滤，对齐官方 select_candidates_in_gts）
// - pred_boxes:     每个 anchor DFL 解码后的预测框（xcycwh）
// - pred_scores:    每个 anchor 的各类别得分（可为 sigmoid 概率或原始 logits，实现内 sigmoid）
// - gt_targets:     GT 框列表（xcycwh，与预测框同坐标系）
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - 跨平台，仅依赖 C++17/20 标准库

#pragma once

#include <vector>
#include <array>
#include <utility>
#include <string>
#include <functional>
#include <memory>
#include <map>
#include <any>

#include "mylib/result.hpp"

namespace AI::neural_network::training {

// ─── GT 目标框（ltrb，与预测框同坐标系）───
struct Target {
    int class_id = -1;
    float l = 0, t = 0, r = 0, b = 0;   // 左/上/右/下
};

// ─── 分配结果 ───
struct AssignerResult {
    std::vector<int> target_gt_inds;      // 每个预测锚点分配到的 GT 索引（-1 = 负样本）
    std::vector<int> target_classes;      // 每个预测锚点分配到的类别（-1 = 负样本）
    std::vector<Target> target_boxes;     // 每个预测锚点分配到的 GT 框
    std::vector<float> target_scores;     // 每个预测锚点的软标签（[0,1]，0.0f = 负样本）
    // 每个预测锚点的样本权重。本结构体由多个分配器共用，填充与否由具体分配器决定：
    //   - 空 = 未启用，消费端 resize 按全 1.0 处理（task_aligned 不填充，恒为空）；
    //   - cqglw_taa 填充 per-sample 的几何门控/对齐权重（target_weights）。
    std::vector<float> target_weights;
    int num_pos = 0;                      // 正样本数量
    int num_neg = 0;                      // 负样本数量
};

// ─── 分配器配置键规格（键表归位 C1：权威表归各分配器派生类）───
// 调用方（Yolov8Loss）只按表透传/序列化，不再持有键名清单（设计哲学：配置驱动网络，
// cqglw_taa 的配置只属于它自己）。loss 经 config_keys() 取表做两件事：
//   ① setup 过滤累积：params 里属于本分配器的键才进 setup_assigner_params_；
//   ② serialize_config 回环：map_only 决定该键「由调用方成员写出」还是「从累积 map 取」。
struct AssignerKeySpec {
    const char* name;   // 键名（与派生类 configure 读取的字符串逐字一致，不臆造）
    bool map_only;      // true = 调用方无对应成员、只存累积 map（序列化从 map 取值写出）
    const char* doc;    // 一行摘要（供开发手册核对，一处事实源）
};

// ─── 目标分配器抽象基类 ───
class AssignerBase {
public:
    virtual ~AssignerBase() = default;

    // 执行目标分配
    virtual mylib::result<AssignerResult> assign(
        const std::vector<std::pair<float, float>>& anchor_centers,
        const std::vector<std::array<float, 4>>& pred_boxes,
        const std::vector<std::vector<float>>& pred_scores,
        const std::vector<Target>& gt_targets) const = 0;

    // 从参数 map 读取配置（可重写；默认无操作）
    virtual void configure(const std::map<std::string, std::any>& /*params*/) {}

    // 本分配器认的配置键（权威表在派生类；调用方只透传，不再持有键名清单）。
    // 缺省空表 = 该分配器无专用配置键（既有派生类零改动）。
    // 返回引用：实现侧用类内 static constexpr 表 + 函数局部静态 vector 一次性转换，
    // 调用方零分配、无悬垂风险（C++11 魔法静态线程安全）。
    virtual const std::vector<AssignerKeySpec>& config_keys() const {
        static const std::vector<AssignerKeySpec> kEmpty;
        return kEmpty;
    }

    // 获取分配器类型字符串
    virtual std::string type() const = 0;
};

// 目标分配器工厂函数类型
using AssignerFactory = std::function<std::unique_ptr<AssignerBase>()>;

} // namespace AI::neural_network::training