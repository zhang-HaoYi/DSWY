// test_yolov8_batch_nan.cpp - YOLOv8 多图 batch>1 前向对拍插桩（定位 NaN/布局错位）
//
// 目的：
//   对比"一次性 batch=4 前向"与"4 次 batch=1 前向"的 detect 输出，判断 batch>1
//   时 detect 前向/组装是否产生 NaN 或布局错位，从而定位 GPU 多图不收敛根因。
//
// 用法：
//   test_yolov8_batch_nan [ndjson_path] [yaml_path]
//
// 编译：在 tests/CMakeLists.txt 中已配置

#include <debug/test.hpp>
#include "AI/network/api/network.h"
#include "AI/network/api/streaming_dataset.h"
#include "AI/network/api/dataset_paths.h"
#include "AI/network/Compatible/yolov8/yolov8_network.h"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "rhi/force_register_all.h"
#include "message/print.hpp"
#include "thread/pool.hpp"

#include <iostream>
#include <vector>
#include <string>
#include <cmath>

// 默认配置（与 test_yolov8 保持一致，可命令行覆盖）
static std::string NAN_NDJSON = "E:\\下载\\4.ndjson";
static std::string NAN_YAML =
    "E:\\文档\\work_space\\C++\\My_lib\\res\\yolov8.yaml";
static int N = 4;  // 对拍图像数（batch 大小）

namespace {

// 计算向量 max 绝对值 / NaN 计数 / Inf 计数
struct vec_stat {
    float max_abs = 0.0f;
    size_t nan_cnt = 0;
    size_t inf_cnt = 0;
    size_t nz_cnt = 0;
};
vec_stat calc_stat(const std::vector<float>& v) {
    vec_stat s;
    for (float x : v) {
        if (std::isnan(x)) { ++s.nan_cnt; continue; }
        if (std::isinf(x)) { ++s.inf_cnt; continue; }
        float a = std::fabs(x);
        if (a > s.max_abs) s.max_abs = a;
        if (x != 0.0f) ++s.nz_cnt;
    }
    return s;
}

// 两个向量逐元素 max_diff（长度不同则打印并返回 -1）
double calc_max_diff(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return -1.0;
    double md = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        double d = std::fabs(static_cast<double>(a[i]) - b[i]);
        if (d > md) md = d;
    }
    return md;
}

} // namespace

// ── 测试夹具：YOLOv8 batch>1 前向对拍 ──
class yolov8_batch_nan_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
    }

    // 从 ndjson 加载 N 张图，返回 [CHW float] 的输入列表
    std::vector<std::vector<float>> load_inputs(int n) {
        auto coco_imgs = AI::network::api::streaming_dataset::load_from_ndjson(
            NAN_NDJSON, n, false);
        // 图像目录：与 fixture/DEFAULT 数据集对应的 images 目录
        std::string dset = AI::network::api::dataset_paths::extract_dataset_name(NAN_NDJSON);
        auto imgs_dir = AI::network::api::dataset_paths::get_images_dir(dset);

        AI::network::api::streaming_dataset ds(coco_imgs, imgs_dir, 640, 32);
        std::vector<std::vector<float>> inputs;
        inputs.reserve(n);
        for (int i = 0; i < n && i < static_cast<int>(ds.size()); ++i) {
            auto s = ds.get(static_cast<size_t>(i));
            inputs.push_back(s.input);  // CHW float [0,1]
        }
        print(MES::_inf, "<NAN> 已加载 {} 张图 (sample0.size={})", inputs.size(),
              inputs.empty() ? 0 : (int)inputs[0].size());
        return inputs;
    }

    // 用 yaml 构建网络，设备设为 GPU
    AI::network::network build_net_gpu() {
        // 与 full_trainer::build_network 的 YOLOv8 分支一致：load_config_from_yaml → build_from_config
        auto model_cfg = AI::network::compatible::yolov8::load_config_from_yaml(NAN_YAML);
        auto built = AI::network::compatible::yolov8::yolov8_network::build_from_config(model_cfg);
        if (!built.ok()) {
            print(MES::_err, "<NAN> YOLOv8 网络构建失败");
            return AI::network::network();
        }
        auto impl = std::make_unique<AI::network::compatible::yolov8::yolov8_network>(
            std::move(built.value()));
        AI::network::network net(std::move(impl));
        // GPU 前需初始化 RHI 后端 + AI 兼容层 GPU 管理器（对齐 full_trainer::init_device）
        rhi::force_register_all();
        {
            AI::network::gpu::gpu_backend_type pref = AI::network::gpu::gpu_backend_type::directx12;
            auto& gpu_mgr = AI::network::gpu::gpu_compute_manager::instance();
            if (!gpu_mgr.is_initialized()) {
                auto r = gpu_mgr.initialize(pref);
                print(MES::_inf, "<NAN> gpu_compute_manager 初始化: {}",
                      r.ok() ? "成功" : ("失败: " + r.error_string()));
            }
            AI::network::compatible::compatible_gpu_config cgc;
            cgc.auto_fallback = false;
            cgc.preferred_backend = pref;
            AI::network::compatible::compatible_gpu_manager::instance().initialize(cgc);
        }
        net.set_device(AI::network::device_type::GPU);
        return net;
    }

    // 运行 batch 对拍
    void run_compare() {
        auto inputs = load_inputs(N);
        if (static_cast<int>(inputs.size()) != N) {
            print(MES::_err, "<NAN> 样本数不足，需要 {} 张，实际 {} 张", N, inputs.size());
            return;
        }

        auto net = build_net_gpu();
        auto* yolo = net.get_impl<AI::network::compatible::yolov8::yolov8_network>();
        if (!yolo) {
            print(MES::_err, "<NAN> 未能取得 yolov8_network impl");
            return;
        }

        // ── 方式 A：一次性 batch=N 前向 ──
        yolo->set_training_mode(true);
        auto batch_pred = yolo->forward_gpu_sequential(inputs, N);
        print(MES::_inf, "<NAN> [A] batch={} 前向返回 {} 个样本", N, batch_pred.size());

        // 每份统计
        for (int j = 0; j < N && j < static_cast<int>(batch_pred.size()); ++j) {
            auto s = calc_stat(batch_pred[static_cast<size_t>(j)]);
            print(MES::_inf, "<NAN> [A] sample{} size={} max_abs={:.4f} nan={} inf={} nz={}",
                  j, batch_pred[static_cast<size_t>(j)].size(),
                  s.max_abs, s.nan_cnt, s.inf_cnt, s.nz_cnt);
        }

        yolo->reset();  // 复位，避免逐张前向复用旧 forward 状态干扰

        // ── 方式 B：逐张 batch=1 前向，各得单张 3-scale 输出 ──
        std::vector<std::vector<float>> single_pred(N);
        for (int i = 0; i < N; ++i) {
            auto one = yolo->forward_gpu_sequential({inputs[static_cast<size_t>(i)]}, 1);
            if (!one.empty()) single_pred[static_cast<size_t>(i)] = one[0];
            auto s = calc_stat(single_pred[static_cast<size_t>(i)]);
            print(MES::_inf, "<NAN> [B] single{} size={} max_abs={:.4f} nan={} inf={} nz={}",
                  i, single_pred[static_cast<size_t>(i)].size(),
                  s.max_abs, s.nan_cnt, s.inf_cnt, s.nz_cnt);
            yolo->reset();
        }

        // ── 逐样本对比：A[j] vs B[j] ──
        print(MES::_inf, "\n<NAN> ===== A(batch) vs B(single) 逐样本对比 =====");
        for (int j = 0; j < N; ++j) {
            double md = calc_max_diff(batch_pred[static_cast<size_t>(j)],
                                      single_pred[static_cast<size_t>(j)]);
            auto sa = calc_stat(batch_pred[static_cast<size_t>(j)]);
            auto sb = calc_stat(single_pred[static_cast<size_t>(j)]);
            print(MES::_inf, "<NAN> sample{}: diff={} (A_size={} B_size={}) A[nan={} inf={}] B[nan={} inf={}]",
                  j, md,
                  batch_pred[static_cast<size_t>(j)].size(),
                  single_pred[static_cast<size_t>(j)].size(),
                  sa.nan_cnt, sa.inf_cnt, sb.nan_cnt, sb.inf_cnt);
        }

        // ── 跨样本匹配检测：A[sample_j] 的块最匹配 B[哪个样本]？揭示 batch>1 输出错位方式 ──
        // 取每个样本前缀 BLOCK 个 float（detect 布局 P3 起始块），把 A[aj] 该段与 B[各 bk] 同段比较，
        // 找 argmin diff → 若 A[aj] 最匹配 B[bk≠aj]，说明 batch 组装把 bk 的块放到了 aj 位置（SWAP）。
        print(MES::_inf, "\n<NAN> ===== 跨样本块匹配（定位 batch 错位） =====");
        constexpr size_t BLOCK = 512;
        for (int aj = 0; aj < N; ++aj) {
            const auto& Avec = batch_pred[static_cast<size_t>(aj)];
            int best_k = -1; double best_d = 1e30;
            for (int bk = 0; bk < N; ++bk) {
                const auto& Bvec = single_pred[static_cast<size_t>(bk)];
                if (Avec.size() < BLOCK || Bvec.size() < BLOCK) break;
                double d = 0.0;
                for (size_t i = 0; i < BLOCK; ++i) {
                    double dd = static_cast<double>(Avec[i]) - Bvec[i];
                    d += dd * dd;
                }
                if (d < best_d) { best_d = d; best_k = bk; }
            }
            print(MES::_inf, "<NAN> A[sample{}] 头部块最匹配 B[sample{}] (mse={:.4f}){}",
                  aj, best_k, best_d / (double)BLOCK,
                  best_k == aj ? "  [期望对齐]" : "  [SWAP!]");
            // 额外：A[aj] vs A[aj-1]/A[aj] 内部是否有重复块（同一张图被复制）
        }
        // 内部重复检测：A 内是否出现完全相同的 sample（同图复制）
        for (int a = 0; a < N; ++a) {
            for (int b = a + 1; b < N; ++b) {
                double d = calc_max_diff(batch_pred[static_cast<size_t>(a)],
                                         batch_pred[static_cast<size_t>(b)]);
                if (d < 1e-3 && !batch_pred[static_cast<size_t>(a)].empty())
                    print(MES::_inf, "<NAN> A[sample{}] 与 A[sample{}] 近似相同 (max_diff={:.4f}) [同图复制/占位?]",
                          a, b, d);
            }
        }

        // ── 尺寸一致性检查：单一确定性指标 ──
        bool all_size_match = true;
        for (int j = 0; j < N; ++j) {
            if (batch_pred[static_cast<size_t>(j)].size() !=
                single_pred[static_cast<size_t>(j)].size()) all_size_match = false;
        }
        print(MES::_inf, "<NAN> 判定: 尺寸一致={} （A 为前向组装+切割，B 为逐张原始）",
              all_size_match ? "是" : "否");
    }
};

// ── 测试用例 ──
DEBUG_TEST_F(yolov8_batch_nan_fixture, batch4_vs_single) {
    run_compare();
}

DEBUG_TEST_F(yolov8_batch_nan_fixture, batch8_probe) {
    int old = N;
    N = 8;
    run_compare();
    N = old;
}

// ── 主函数 ──
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    if (argc > 1) NAN_NDJSON = argv[1];
    if (argc > 2) NAN_YAML = argv[2];

    print(MES::_inf, "================================================");
    print(MES::_inf, "  YOLOv8 batch>1 前向对拍插桩（版本 0.1）");
    print(MES::_inf, "================================================");
    AI::network::compatible::yolov8::yolov8_network::set_show_all_debug(false);
    AI::network::gpu::set_gpu_cpu_debug(false);
    print(MES::_inf, "  数据集: {}", NAN_NDJSON);
    print(MES::_inf, "  YAML:   {}", NAN_YAML);
    print(MES::_inf, "  对拍 N: {}", N);

    return debug::test::run_all_tests(config);
}