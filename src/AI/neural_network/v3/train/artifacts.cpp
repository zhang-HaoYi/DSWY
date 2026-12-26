// artifacts.cpp - T2：v3 训练产物落盘实现（对齐 v1 去掉 _config.json 的全套产物）
//
// 实现口径见 artifacts.h 文件头。三条主线：
//   1) ONNX 快照：<name>.onnx（finalize）+ <name>_best.onnx（metric 创新低）+
//      <name>_final.onnx（收尾），全部走 Trainer::save_onnx，导出失败不吞错。
//   2) validation/epoch_N/val_epoch_N.png：Trainer::collect_val_preview 取真实前向
//      数据 → v3 公共合并适配（raw_merge.h）+ det NMS 解码（run/processors）→
//      data::draw_inference_preview 拼图（v1 DAGTrainer 同一绘制层）→ 落盘。
//   3) visualization/：loss/lr 取 Trainer::history()，混淆矩阵/PR/F1 取与验证图同批
//      的真实预测与 GT，交给 v1 TrainingVisualizer（其绘图走 CV::plot 封装）。
//
// 解码依赖只落在本 TU：trainer.cpp 不引 run/processors 符号，直编 trainer.cpp 的
// 既有目标（test_v3_train_profile / train_profile_probe）不受链接面变化影响。

#include "AI/neural_network/v3/train/artifacts.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/data/batch_visualizer.h"
#include "AI/neural_network/data/letterbox.h"
#include "AI/neural_network/training/training_metrics_collector.h"
#include "AI/neural_network/training/training_visualizer.h"
#include "AI/neural_network/v3/run/processors/decode.h"
#include "AI/neural_network/v3/run/raw_merge.h"
#include "AI/neural_network/v3/train/validation_metrics.h"
#include "message/print.hpp"

#ifdef USE_OPENCV
#include <opencv2/imgcodecs.hpp>
#endif

namespace AI::neural_network::v3::train {

namespace {

namespace nn_data = ::AI::neural_network::data;
namespace training = ::AI::neural_network::training;
namespace v3pp = ::AI::neural_network::v3::run::processors;

// det-only head 绑定（解码用）：det 任务不使用关键点通道，每类 class_species 置 -1。
// 与 test_v3_acceptance.cpp 的 det_only_spec 同构（同一份 det 解码口径）。
HeadSpec det_only_spec(std::int64_t nc, std::int64_t reg_max) {
    HeadSpec spec;
    spec.kind = "det";
    spec.num_classes = nc;
    spec.reg_max = reg_max;
    spec.class_species.assign(static_cast<std::size_t>(nc), -1);
    return spec;
}

// 画布系归一化：det 解码输出是画布像素（letterbox meta 恒等 ⇒ 原图像素 = 画布像素），
// 绘制层与 v1 一致按 [0,1] 归一化 ltrb 消费
float normalize_px(double v, float inv_img) {
    return std::clamp(static_cast<float>(v) * inv_img, 0.0f, 1.0f);
}

}  // namespace

Artifacts::Artifacts(const ArtifactsOptions& opts,
                     const frontend::OnnxExportOptions& export_opts)
    : opts_(opts), export_opts_(export_opts) {}

// ==============================================================================
// 每轮：验证拼图 + 指标记录 + best 快照
// ==============================================================================

void Artifacts::on_epoch(Trainer& trainer, const EpochStats& stats) {
    // T5：验证图/指标只在验证轮（1-based (epoch+1)%val_interval==0）触发；无 val 划分
    // 时 collect_val_preview 既有「回退训练集抽样」行为不变（默认 val_interval=1 下
    // 每轮到期的既有测试仍走回退臂）。
    const bool val_due =
        opts_.val_interval > 0 &&
        ((stats.epoch + 1) % opts_.val_interval == 0);
    if (opts_.write_validation && val_due) {
        write_validation_image(trainer, stats);
    }
    // T6：验证轮（到期）打印检测评估表，逐类 + all 的 P/R/mAP50/mAP50-95；
    // 低 conf 单独解码，只用于显示诊断，不改验证图/可视化/best 数值语义。
    // 该轮 val_loss 由 trainer.cpp 的 epoch 完成行同轮显示（同一 epoch 可见）。
    if (val_due) {
        print_validation_metrics(trainer, stats.epoch + 1);
    }
    // best 判定指标（v1 dag_trainer.cpp:2719-2721 同口径）：本轮取得 val_loss 只看
    // val_loss（验证指标更能反映泛化），未触发 val / val 集为空时回退训练 avg_loss。
    // T5 修正：val_available=true 表示验证启用；若本轮未到期（has_val=false）则不更新
    // best（避免 train_loss 与 val_loss 混比）。val_available=false（无 val 划分或验证
    // 关闭）才保留既有 train_loss 回退。
    float metric = 0.0f;
    bool have_metric = false;
    if (stats.val_available) {
        if (stats.has_val) {
            metric = stats.val_loss;
            have_metric = true;
        }
    } else {
        metric = stats.train_loss;
        have_metric = true;
    }
    if (have_metric && (!has_best_ || metric < best_metric_)) {
        best_metric_ = metric;
        has_best_ = true;
        export_snapshot(trainer, "_best");
    }
}

void Artifacts::write_validation_image(Trainer& trainer, const EpochStats& stats) {
    const int epoch_n = stats.epoch + 1;
    const std::filesystem::path validation_root =
        std::filesystem::path(opts_.out_dir) / "validation";
    std::error_code ec;
    std::filesystem::create_directories(validation_root, ec);

    auto items_r = trainer.collect_val_preview(stats.epoch, opts_.val_preview_samples);
    if (!items_r.ok()) {
        print(MES::_war, "[v3][artifacts] epoch {} 验证预览取样失败（跳过本轮验证图）: {}",
              epoch_n, items_r.message());
        return;
    }
    std::vector<ValPreviewItem> items = std::move(items_r).value();
    if (items.empty()) {
        print(MES::_war, "[v3][artifacts] epoch {} 无可用验证样本，跳过验证图", epoch_n);
        return;
    }

    const int img = trainer.img_size();
    if (img <= 0 || trainer.plan() == nullptr) {
        print(MES::_war, "[v3][artifacts] epoch {} 训练画布非法或计划缺失，跳过验证图", epoch_n);
        return;
    }
    // 训练画布即 letterbox 后的输入：meta 取恒等映射（scale=1、无 padding、原图=画布），
    // 解码出的框即画布系像素，归一化后与 GT（画布系归一化 ltrb）同坐标系
    nn_data::letterbox_meta meta;
    meta.scale = 1.0f;
    meta.pad_x = 0.0f;
    meta.pad_y = 0.0f;
    meta.orig_w = img;
    meta.orig_h = img;
    meta.canvas_size = img;

    const std::int64_t nc = static_cast<std::int64_t>(trainer.num_classes());
    HeadSpec spec = det_only_spec(nc, trainer.reg_max());
    std::vector<std::string> names = trainer.class_names();
    if (names.size() != static_cast<std::size_t>(nc)) names.clear();
    auto binding_r = v3pp::make_head_binding(spec, names);
    if (!binding_r.ok()) {
        print(MES::_err, "[v3][artifacts] epoch {} 解码绑定构造失败（跳过验证图）: {}",
              epoch_n, binding_r.message());
        return;
    }
    v3pp::NmsConfig nms;
    nms.conf_threshold = static_cast<double>(opts_.val_conf);

    const float inv_img = 1.0f / static_cast<float>(img);
    std::vector<std::vector<float>> inputs;
    std::vector<std::vector<float>> targets;
    std::vector<std::vector<std::array<float, 6>>> detections;
    bool any_decode_fail = false;
    std::string first_fail;
    for (auto& item : items) {
        auto merged = v3::run::merge_det_kpt(trainer.plan()->plan, item.det_raw, nullptr,
                                             meta, img, img);
        if (!merged.ok()) {
            any_decode_fail = true;
            if (first_fail.empty()) first_fail = merged.message();
            continue;
        }
        auto check = v3pp::check_raw_prediction(merged.value().raw, binding_r.value());
        if (!check.ok()) {
            any_decode_fail = true;
            if (first_fail.empty()) first_fail = check.message();
            continue;
        }
        auto decoded =
            v3pp::decode_detections(merged.value().raw, binding_r.value(), nms);

        inputs.push_back(nn_data::to_batch_inputs({std::move(item.input)})[0]);
        targets.push_back(nn_data::to_batch_targets({item.target})[0]);
        std::vector<std::array<float, 6>> one;
        one.reserve(decoded.size());
        for (const auto& d : decoded) {
            one.push_back({normalize_px(d.bbox[0], inv_img), normalize_px(d.bbox[1], inv_img),
                           normalize_px(d.bbox[2], inv_img), normalize_px(d.bbox[3], inv_img),
                           static_cast<float>(d.class_id),
                           static_cast<float>(d.class_conf)});
        }
        detections.push_back(std::move(one));
    }
    if (any_decode_fail) {
        print(MES::_war,
              "[v3][artifacts] epoch {} 有样本解码失败（该样本不进验证图与指标）: {}",
              epoch_n, first_fail);
    }
    if (inputs.empty()) {
        print(MES::_war, "[v3][artifacts] epoch {} 无样本完成解码，跳过验证图", epoch_n);
        return;
    }

    // 与本图同批的真实预测与 GT（v1 run_inference_vis_ 同门同源：图与指标一份数据）
    record_metrics(targets, detections);

    // T4B：显式传训练类别数，使 GT/预测框颜色与训练预览同一调色板（>10 类时也稳定同色）；
    // 验证样本未携带数据集下标，GT 关键点暂不画（见手册 batch_visualizer 节）。
    auto canvas = nn_data::draw_inference_preview(inputs, targets, detections, img,
                                                  trainer.num_classes(), {}, 1024);
    if (canvas.empty()) {
        print(MES::_war, "[v3][artifacts] epoch {} 验证拼图为空（未启用 OpenCV？），跳过写出",
              epoch_n);
        return;
    }
    const std::filesystem::path epoch_dir =
        validation_root / ("epoch_" + std::to_string(epoch_n));
    std::filesystem::create_directories(epoch_dir, ec);
    const std::string path =
        (epoch_dir / ("val_epoch_" + std::to_string(epoch_n) + ".png")).string();
#ifdef USE_OPENCV
    if (!cv::imwrite(path, canvas)) {
        print(MES::_war, "[v3][artifacts] 验证图写出失败（imwrite 返回 false）: {}", path);
        return;
    }
    print(MES::_inf, "[v3][artifacts] 验证图已写出: {}（样本 {} 张）", path, inputs.size());
#else
    print(MES::_war, "[v3][artifacts] 本构建未启用 OpenCV，跳过验证图写出: {}", path);
#endif
}

void Artifacts::print_validation_metrics(Trainer& trainer, int epoch_n) {
    // T6：验证轮检测评估表。与验证图同批取样（collect_val_preview），但用低 conf
    // 0.001 单独解码，只用于显示诊断；不改验证图 0.25 口径、不改可视化/best 数值。
    auto items_r = trainer.collect_val_preview(epoch_n - 1, opts_.val_preview_samples);
    if (!items_r.ok()) {
        print(MES::_war, "[v3][artifacts] epoch {} 指标表取样失败（跳过）: {}",
              epoch_n, items_r.message());
        return;
    }
    std::vector<ValPreviewItem> items = std::move(items_r).value();
    if (items.empty()) {
        print(MES::_war, "[v3][artifacts] epoch {} 指标表无可用验证样本（输出空表）", epoch_n);
    }

    const int img = trainer.img_size();
    if (img <= 0 || trainer.plan() == nullptr) {
        print(MES::_war, "[v3][artifacts] epoch {} 指标表画布非法或计划缺失（输出空表）",
              epoch_n);
        items.clear();
    }

    const int nc = trainer.num_classes();
    if (nc <= 0) {
        print(MES::_war, "[v3][artifacts] epoch {} 指标表类别数为 0（输出空表）", epoch_n);
        items.clear();
    }

    nn_data::letterbox_meta meta;
    meta.scale = 1.0f;
    meta.pad_x = 0.0f;
    meta.pad_y = 0.0f;
    meta.orig_w = img;
    meta.orig_h = img;
    meta.canvas_size = img;

    HeadSpec spec = det_only_spec(static_cast<std::int64_t>(nc), trainer.reg_max());
    std::vector<std::string> names = trainer.class_names();
    if (names.size() != static_cast<std::size_t>(nc)) names.clear();

    std::vector<std::vector<ValDetection>> dets;
    std::vector<std::vector<ValGroundTruth>> grounds;
    bool any_fail = false;
    std::string first_fail;

    if (!items.empty() && nc > 0 && img > 0 && trainer.plan() != nullptr) {
        auto binding_r = v3pp::make_head_binding(spec, names);
        if (!binding_r.ok()) {
            any_fail = true;
            first_fail = binding_r.message();
        } else {
            v3pp::NmsConfig eval_nms;
            eval_nms.conf_threshold = 0.001;  // 评估低 conf 解码，只用于指标表
            const float inv_img = 1.0f / static_cast<float>(img);
            for (auto& item : items) {
                auto merged = v3::run::merge_det_kpt(trainer.plan()->plan, item.det_raw,
                                                     nullptr, meta, img, img);
                if (!merged.ok()) {
                    any_fail = true;
                    if (first_fail.empty()) first_fail = merged.message();
                    dets.emplace_back();
                    grounds.push_back(std::vector<ValGroundTruth>());
                    continue;
                }
                auto check = v3pp::check_raw_prediction(merged.value().raw, binding_r.value());
                if (!check.ok()) {
                    any_fail = true;
                    if (first_fail.empty()) first_fail = check.message();
                    dets.emplace_back();
                    grounds.push_back(std::vector<ValGroundTruth>());
                    continue;
                }
                auto decoded =
                    v3pp::decode_detections(merged.value().raw, binding_r.value(), eval_nms);
                std::vector<ValDetection> one_det;
                one_det.reserve(decoded.size());
                for (const auto& d : decoded) {
                    ValDetection v;
                    v.l = normalize_px(d.bbox[0], inv_img);
                    v.t = normalize_px(d.bbox[1], inv_img);
                    v.r = normalize_px(d.bbox[2], inv_img);
                    v.b = normalize_px(d.bbox[3], inv_img);
                    v.class_id = static_cast<int>(d.class_id);
                    v.confidence = static_cast<float>(d.class_conf);
                    one_det.push_back(v);
                }
                dets.push_back(std::move(one_det));

                std::vector<ValGroundTruth> one_gt;
                const auto tgt = nn_data::to_batch_targets({item.target})[0];
                for (std::size_t b = 0; b + 4 < tgt.size(); b += 5) {
                    ValGroundTruth g;
                    g.class_id = static_cast<int>(tgt[b + 0]);
                    g.l = tgt[b + 1];
                    g.t = tgt[b + 2];
                    g.r = tgt[b + 3];
                    g.b = tgt[b + 4];
                    one_gt.push_back(g);
                }
                grounds.push_back(std::move(one_gt));
            }
        }
    }

    if (any_fail) {
        print(MES::_war, "[v3][artifacts] epoch {} 指标表有样本解码失败（按空样本计）: {}",
              epoch_n, first_fail);
    }

    if (names.empty()) {
        names.resize(static_cast<std::size_t>(nc));
        for (int c = 0; c < nc; ++c) names[static_cast<std::size_t>(c)] = "class" + std::to_string(c);
    }
    const ValMetricsResult metrics = compute_validation_metrics(dets, grounds, names);

    print(MES::_inf, "[trainer] Class Images Instances Box(P R mAP50 mAP50-95)");
    auto print_row = [](const ValClassMetrics& m) {
        print(MES::_inf, "[trainer] {} {} {} {:.6f} {:.6f} {:.6f} {:.6f}",
              m.name, m.images, m.instances, m.precision, m.recall, m.map50, m.map50_95);
    };
    for (const auto& m : metrics.classes) print_row(m);
    print_row(metrics.all);
}

void Artifacts::record_metrics(
    const std::vector<std::vector<float>>& targets,
    const std::vector<std::vector<std::array<float, 6>>>& detections) {
    for (std::size_t i = 0; i < detections.size(); ++i) {
        for (const auto& d : detections[i]) {
            training::DetectionResult dr;
            dr.l = d[0];
            dr.t = d[1];
            dr.r = d[2];
            dr.b = d[3];
            dr.class_id = static_cast<int>(d[4]);
            dr.confidence = d[5];
            det_results_.push_back(dr);
        }
        if (i >= targets.size()) continue;
        const auto& tgt = targets[i];
        const std::size_t boxes = tgt.size() / 5;
        for (std::size_t b = 0; b < boxes; ++b) {
            training::GroundTruth gt;
            gt.class_id = static_cast<int>(tgt[b * 5 + 0]);
            gt.l = tgt[b * 5 + 1];
            gt.t = tgt[b * 5 + 2];
            gt.r = tgt[b * 5 + 3];
            gt.b = tgt[b * 5 + 4];
            gt_results_.push_back(gt);
        }
    }
}

void Artifacts::export_snapshot(const Trainer& trainer, const std::string& suffix) {
    const std::string path =
        opts_.out_dir + "/" + opts_.model_name + suffix + ".onnx";
    auto saved = trainer.save_onnx(path, export_opts_, nullptr);
    if (!saved.ok()) {
        // 快照失败不中断收尾（v1 best 同语义），但必须留确定性错误日志（不静默）
        print(MES::_err, "[v3][artifacts] {} 快照导出失败: {}", suffix, saved.message());
        return;
    }
    print(MES::_inf, "[v3][artifacts] {} 快照已写出: {}", suffix, path);
}

// ==============================================================================
// 收尾：主产物 + _final + visualization/
// ==============================================================================

mylib::result<void> Artifacts::finalize(const Trainer& trainer,
                                        frontend::OnnxExportReport* report) {
    const std::string main_path = opts_.out_dir + "/" + opts_.model_name + ".onnx";
    auto main_r = trainer.save_onnx(main_path, export_opts_, report);
    if (!main_r.ok()) {
        // V3TR1027 + 底层 V3C* 原样上抛，由调用方 LOG_ERROR（确定性、不静默）
        return main_r;
    }
    print(MES::_inf, "[v3][artifacts] 主产物已写出: {}", main_path);

    export_snapshot(trainer, "_final");

    if (opts_.write_visualization) {
        write_visualization(trainer);
    }
    return mylib::result<void>::success();
}

void Artifacts::write_visualization(const Trainer& trainer) {
    training::TrainConfig::VisualizationConfig vis;
    vis.enabled = true;
    vis.output_dir = opts_.out_dir + "/visualization";
    vis.accuracy_curve.enabled = false;  // 检测任务没有单一 accuracy 指标（v1 同）
    vis.confusion_matrix.enabled = true;
    vis.pr_curve.enabled = true;
    vis.f1_curve.enabled = true;

    // 曲线数据：逐轮真实读数（loss = EpochStats.train_loss，lr = EpochStats.lr）
    training::TrainResult result;
    for (const auto& st : trainer.history()) {
        result.losses.push_back(st.train_loss);
        result.learning_rates.push_back(st.lr);
        if (st.has_val) {
            result.val_losses.push_back(st.val_loss);
            result.val_epochs.push_back(st.epoch + 1);
        }
    }

    // 检测指标：与验证图同批的真实预测与 GT（write_validation 关闭或预览全失败时
    // 为空，此时 pr/f1/混淆矩阵按空数据跳过绘制，loss/lr 曲线照常落盘）
    training::TrainingMetricsCollector collector(vis);
    collector.set_class_names(trainer.class_names());
    if (!det_results_.empty() || !gt_results_.empty()) {
        collector.record_detections(det_results_, gt_results_, trainer.num_classes());
        collector.compute_confusion_matrix(vis.confusion_matrix.iou_threshold);
        collector.compute_pr_curve(vis.pr_curve.num_thresholds);
        collector.compute_f1_curve(vis.f1_curve.num_thresholds);
    }
    collector.fill_result(result);

    // 绘图一律走 v1 TrainingVisualizer（内部使用 CV 分支 CV::plot 封装），不新写绘图
    training::TrainingVisualizer visualizer(vis);
    visualizer.generate_all(result, vis.output_dir, opts_.model_name);
}

}  // namespace AI::neural_network::v3::train
