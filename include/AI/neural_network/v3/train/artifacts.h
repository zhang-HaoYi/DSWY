// artifacts.h - T2：v3 训练产物落盘（对齐 v1 去掉 _config.json 的全套产物）
//
// 职责边界：demo 侧（examples/model/train/train_v3.cpp）只做「配置映射 + 产物目录
// 定位 + class_name.txt」，本文件承载全部产物写盘，测试直接复用同一实现：
//   - <name>.onnx / <name>_best.onnx / <name>_final.onnx
//     （都走 Trainer::save_onnx 同一条标准域导出链路，导出选项由调用方按编译事实填）
//   - validation/epoch_N/val_epoch_N.png：每轮验证拼图（GT 绿框 + 预测红框），
//     数据 = Trainer::collect_val_preview 的真实前向解码
//   - visualization/{loss_curve,lr_curve,pr_curve,f1_curve}.{csv,png} +
//     confusion_matrix.png + summary.png：复用 v1 TrainingVisualizer /
//     TrainingMetricsCollector，其绘图走 CV 分支 CV::plot 封装，不新写绘图
// 明确不写：<name>_config.json（v1 专属，v3 弃用——用户裁定，本文件无任何写出路径）。
//
// 数据口径（全部来自训练实际值，不造数）：
//   - loss / lr 曲线  <- Trainer::history() 的 EpochStats.train_loss / lr（逐轮）
//   - 混淆矩阵 / PR / F1 <- 每轮 collect_val_preview 的真实预测与 GT（v1 同口径
//     逐轮累积；val 划分为空时回退训练集抽样，见 collect_val_preview）
//   - best 判定指标   <- v1 dag_trainer.cpp:2719-2721：本轮取得 val_loss 只看
//     val_loss，否则回退训练 avg_loss（v3 无 val 划分时恒走回退臂）
//     T5 修正：验证启用（val_available）但本轮未到期/无有效样本（has_val=false）时
//     **不更新 best**（不能拿 train_loss 与 val_loss 混比）；val_available=false 时
//     （无 val 划分或验证关闭）才保留 train_loss 回退。
//
// 失败口径（确定性、不静默）：
//   - 主产物 <name>.onnx 导出失败：返回 mylib::result 失败，消息带 V3TR1027 与底层
//     V3C* 细节，由调用方 LOG_ERROR（与既有 train_v3 失败分支同款），本函数不吞错
//   - _best / _final 导出失败：库内打 _err 日志（保留 V3TR1027/V3C* 原文）但不中断
//     训练收尾——best 是增量优化产物，后续更低 metric 的轮次仍可覆盖（v1 同语义，
//     dag_trainer.cpp:2727-2742）
//
// 错误码：不新增码值；导出失败复用 Trainer::save_onnx 的 V3TR1027。

#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <vector>

#include "AI/neural_network/training/training_metrics_collector.h"
#include "AI/neural_network/v3/frontend/onnx/export_ir.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::train {

// 产物落盘选项（demo 与测试共用同一份语义）
struct ArtifactsOptions {
    std::string out_dir;                    // 产物目录（res/models/<model_name>）
    std::string model_name;                 // 产物名前缀 <name>
    float val_conf = 0.25f;                 // 预测置信度门（v1 TrainConfig.val_conf 同值）
    std::size_t val_preview_samples = 4;    // 每轮验证图样本上限（v1 val_samples 同值；
                                            // 0 = 不截断，取回退池全量）
    bool write_validation = true;           // validation/epoch_N/val_epoch_N.png 开关
                                            //（v1 由 val_interval>0 控制，同门）
    // 验证间隔（T5）：验证图/检测指标只在 (epoch+1) % val_interval == 0 的验证轮触发
    //（1-based 轮次；<=0 关闭，与 v1 val_interval>0 门同义）。缺省 1 = 保留既有
    // 每轮写验证图行为；model 侧映射 app_config.val_interval（缺省 10）。
    int val_interval = 1;
    bool write_visualization = true;        // visualization/ 曲线与混淆矩阵开关
};

class Artifacts {
public:
    // export_opts 由调用方按编译事实填（input_dims / rule_set_version / bitmap_*），
    // 本类只持有副本供 _best 快照与 finalize 复用，不编造导出端事实
    Artifacts(const ArtifactsOptions& opts, const frontend::OnnxExportOptions& export_opts);

    Artifacts(const Artifacts&) = delete;
    Artifacts& operator=(const Artifacts&) = delete;

    // 每轮训练完成后调用：验证拼图 + 检测指标记录 + best 快照判定
    // （metric 创新低才导出 <name>_best.onnx，metric 口径见文件头）。
    // trainer 非 const：验证预览要走 eval 态前向（与 evaluate_val 同为非 const 入口）
    void on_epoch(Trainer& trainer, const EpochStats& stats);

    // 训练收尾：<name>.onnx + <name>_final.onnx + visualization/ 曲线与混淆矩阵。
    // 主产物失败即返回失败（V3TR1027 原样上抛，调用方 LOG_ERROR）；report 非空时
    // 回填主产物的导出报告
    mylib::result<void> finalize(const Trainer& trainer,
                                 frontend::OnnxExportReport* report = nullptr);

private:
    // 每轮验证拼图落盘（validation/epoch_N/val_epoch_N.png）；失败只打日志不中断
    void write_validation_image(Trainer& trainer, const EpochStats& stats);
    // T6：验证轮检测评估表（逐类 + all 的 P/R/mAP50/mAP50-95）。
    // 用低 conf（0.001）单独解码，只用于显示诊断，不改验证图/现有可视化口径；
    // 失败/解码失败打 _war 告警、不崩。仅在验证轮（val_due）调用。
    void print_validation_metrics(Trainer& trainer, int epoch_n);
    // 检测指标累积（混淆矩阵 / PR / F1 的数据源，v1 逐 val 轮累积同口径）；
    // targets/detections 与验证图同批（图与指标一份数据）
    void record_metrics(const std::vector<std::vector<float>>& targets,
                        const std::vector<std::vector<std::array<float, 6>>>& detections);
    // visualization/ 曲线与混淆矩阵（loss/lr 来自 history，检测指标来自累积）
    void write_visualization(const Trainer& trainer);
    // ONNX 快照导出（kind 用于日志定位；失败打 _err 不中断）
    void export_snapshot(const Trainer& trainer, const std::string& suffix);

    ArtifactsOptions opts_;
    frontend::OnnxExportOptions export_opts_;

    float best_metric_ = 0.0f;
    bool has_best_ = false;                 // 首轮恒导出一次（v1 best_metric 初值同义）
    // 检测指标累积（与验证图同批样本；TrainingMetricsCollector 按值消费）
    std::vector<::AI::neural_network::training::DetectionResult> det_results_;
    std::vector<::AI::neural_network::training::GroundTruth> gt_results_;
};

}  // namespace AI::neural_network::v3::train
