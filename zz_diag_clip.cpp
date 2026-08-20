// 临时诊断：验证 GPU 层间梯度裁剪
//   1. dispatch_clip_gpu（reduce + scale shader，GL 后端就地缩放）
//   2. clip_weight_grads_inplace（dw/db 边界裁剪，CPU 同款语义）
// 用法: 参照 zz_diag_stride2 的手工 cl 编译命令
#include <cstdio>
#include <vector>
#include <cmath>
#include <algorithm>
#include <cstdint>

#include "rhi/force_register_all.h"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "message/print.hpp"

using namespace AI::network;

// 与 yolov8_network.h clip_weight_grads_inplace / conv_layer.cpp:894-906 同款算法
static void clip_weight_grads_ref(std::vector<float>& dw, std::vector<float>& db, float max_norm = 10.0f) {
    float max_abs = 0.0f;
    for (float v : dw) max_abs = std::max(max_abs, std::fabs(v));
    for (float v : db) max_abs = std::max(max_abs, std::fabs(v));
    if (max_abs > max_norm) {
        float scale = max_norm / max_abs;
        for (float& v : dw) v *= scale;
        for (float& v : db) v *= scale;
    }
}

int main() {
    fprintf(stderr, "[diag] enter main\n"); fflush(stderr);
    MES::set_log_enable(false);
    AI::network::compatible::compatible_gpu_config cfg;
    cfg.preferred_backend = AI::network::gpu::gpu_backend_type::opengl;
    auto& mgr = AI::network::compatible::compatible_gpu_manager::instance();
    mgr.initialize(cfg);
    fprintf(stderr, "[diag] init done, gpu=%d\n", (int)mgr.is_gpu_available()); fflush(stderr);
    if (!mgr.is_gpu_available()) { printf("GPU 不可用\n"); return 1; }
    auto& bwd = mgr.get_backward_dispatcher();

    int fail = 0;

    // ── 案例 1：dispatch_clip_gpu 裁剪生效（max_abs=25 → 10） ──
    {
        std::vector<float> data = {1.0f, -5.0f, 25.0f, 0.5f, -2.0f, 8.0f};
        auto buf = bwd.upload_tensor(data);
        if (!buf.ok()) { printf("case1 upload fail\n"); return 1; }
        auto cr = bwd.dispatch_clip_gpu(buf.value(), 10.0f);
        if (!cr.ok()) { printf("case1 dispatch_clip_gpu fail: %s\n", cr.error_string().c_str()); fail++; }
        std::vector<float> out;
        bwd.download_tensor(buf.value(), out);
        float max_abs = 0;
        for (float v : out) max_abs = std::max(max_abs, std::fabs(v));
        bool ok = std::fabs(max_abs - 10.0f) < 1e-3f && std::fabs(out[0] - 0.4f) < 1e-4f;
        printf("case1 clip: %s max_abs=%.4f (expect 10.0) out[2]=%.4f out[0]=%.4f (expect 0.4)\n",
               ok ? "PASS" : "FAIL", max_abs, out[2], out[0]);
        if (!ok) fail++;
    }

    // ── 案例 2：无需裁剪（max_abs=5 ≤ 10）原样保留 ──
    {
        std::vector<float> data = {1.0f, -5.0f, 3.0f};
        auto buf = bwd.upload_tensor(data);
        auto cr = bwd.dispatch_clip_gpu(buf.value(), 10.0f);
        if (!cr.ok()) { printf("case2 dispatch fail: %s\n", cr.error_string().c_str()); fail++; }
        std::vector<float> out;
        bwd.download_tensor(buf.value(), out);
        bool ok = out.size() == 3 && std::fabs(out[0]-1.0f) < 1e-5f
                  && std::fabs(out[1]+5.0f) < 1e-5f && std::fabs(out[2]-3.0f) < 1e-5f;
        printf("case2 no-op: %s (out: %.4f %.4f %.4f)\n", ok ? "PASS" : "FAIL", out[0], out[1], out[2]);
        if (!ok) fail++;
    }

    // ── 案例 3：边界 max_abs==10 不裁剪（严格大于判定） ──
    {
        std::vector<float> data = {10.0f, -3.0f};
        auto buf = bwd.upload_tensor(data);
        auto cr = bwd.dispatch_clip_gpu(buf.value(), 10.0f);
        std::vector<float> out;
        bwd.download_tensor(buf.value(), out);
        bool ok = std::fabs(out[0]-10.0f) < 1e-5f && std::fabs(out[1]+3.0f) < 1e-5f;
        printf("case3 boundary: %s (out: %.4f %.4f)\n", ok ? "PASS" : "FAIL", out[0], out[1]);
        if (!ok) fail++;
    }

    // ── 案例 4：大 buffer（1000 元素，跨多工作组）reduce 正确 ──
    {
        constexpr int N = 1000;
        std::vector<float> data(N, 0.5f);
        data[777] = 120.0f;
        auto buf = bwd.upload_tensor(data);
        auto cr = bwd.dispatch_clip_gpu(buf.value(), 10.0f);
        if (!cr.ok()) { printf("case4 dispatch fail: %s\n", cr.error_string().c_str()); fail++; }
        std::vector<float> out;
        bwd.download_tensor(buf.value(), out);
        float max_abs = 0;
        for (float v : out) max_abs = std::max(max_abs, std::fabs(v));
        float expect_scale = 10.0f / 120.0f;
        bool ok = std::fabs(max_abs - 10.0f) < 1e-2f
                  && std::fabs(out[777] - 10.0f) < 1e-2f
                  && std::fabs(out[0] - 0.5f * expect_scale) < 1e-4f;
        printf("case4 multi-wg: %s max_abs=%.4f out[777]=%.4f out[0]=%.6f (expect %.6f)\n",
               ok ? "PASS" : "FAIL", max_abs, out[777], out[0], 0.5f * expect_scale);
        if (!ok) fail++;
    }

    // ── 案例 5：dw/db 边界裁剪（与 conv_layer.cpp:894-906 同款算法） ──
    {
        // 5a: db=-10.0 恰好等于 max_norm → 不裁剪
        std::vector<float> dw1 = {1.0f, -2.0f};
        std::vector<float> db1 = {-10.0f};
        clip_weight_grads_ref(dw1, db1);
        bool ok = std::fabs(db1[0] + 10.0f) < 1e-6f && std::fabs(dw1[0] - 1.0f) < 1e-6f;
        printf("case5a boundary db=-10: %s dw=[%.4f %.4f] db=[%.4f]\n", ok ? "PASS" : "FAIL", dw1[0], dw1[1], db1[0]);
        if (!ok) fail++;

        // 5b: db=-10.001 略超 → 整体缩放 scale=10/10.001
        std::vector<float> dw2 = {1.0f, -2.0f};
        std::vector<float> db2 = {-10.001f};
        clip_weight_grads_ref(dw2, db2);
        float scale = 10.0f / 10.001f;
        bool ok2 = std::fabs(db2[0] + 10.0f) < 1e-3f && std::fabs(dw2[0] - scale) < 1e-5f;
        printf("case5b over-boundary db=-10.001: %s dw=[%.6f %.6f] db=[%.6f] (scale=%.6f)\n",
               ok2 ? "PASS" : "FAIL", dw2[0], dw2[1], db2[0], scale);
        if (!ok2) fail++;
    }

    printf("=== diag clip result: %s (%d fail) ===\n", fail == 0 ? "ALL PASS" : "FAILED", fail);
    return fail == 0 ? 0 : 1;
}
