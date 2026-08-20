// 临时诊断：验证 stride=2 padding=1 K=3 的 conv2d backward（col2im）GPU vs CPU
// 用法: cl /EHsc /std:c++20 /I include /D... zz_diag_stride2.cpp + link libs
#include <cstdio>
#include <vector>
#include <cmath>
#include <algorithm>
#include <cstdint>

#include "rhi/force_register_all.h"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "AI/network/layers/conv_layer.h"
#include "AI/network/layers/norm_layer.h"
#include "AI/network/Compatible/yolov8/layers/c2f_layer.h"
#include "message/print.hpp"

using namespace AI::network;

static std::vector<float> make_random(size_t n, float scale = 1.0f, uint32_t seed = 42) {
    std::vector<float> v(n);
    uint32_t s = seed;
    for (auto& x : v) {
        s = s * 1664525u + 1013904223u;
        x = scale * (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f);
    }
    return v;
}

static bool close_report(const std::vector<float>& actual, const std::vector<float>& expected,
                         float tol, const char* label) {
    if (actual.size() != expected.size()) {
        printf("[%s] SIZE MISMATCH %zu vs %zu\n", label, actual.size(), expected.size());
        return false;
    }
    float maxd = 0, rmse = 0; size_t idx = 0;
    for (size_t i = 0; i < actual.size(); ++i) {
        float d = std::fabs(actual[i] - expected[i]);
        if (d > maxd) { maxd = d; idx = i; }
        rmse += d * d;
    }
    rmse = std::sqrt(rmse / actual.size());
    bool ok = maxd < tol;
    printf("[%s] %s max_diff=%.6e rmse=%.6e idx=%zu a=%.6f e=%.6f\n",
           ok ? "PASS" : "FAIL", label, maxd, rmse, idx,
           ok ? 0.f : actual[idx], ok ? 0.f : expected[idx]);
    return ok;
}

int main() {
    fprintf(stderr, "[diag] enter main\n"); fflush(stderr);
    MES::set_log_enable(false);
    AI::network::compatible::compatible_gpu_config cfg;
    cfg.preferred_backend = AI::network::gpu::gpu_backend_type::opengl;
    auto& mgr = AI::network::compatible::compatible_gpu_manager::instance();
    mgr.initialize(cfg);
    fprintf(stderr, "[diag] init done, gpu=%d\n", (int)mgr.is_gpu_available()); fflush(stderr);    if (!mgr.is_gpu_available()) {
        printf("GPU 不可用\n");
        return 1;
    }
    auto& bwd = mgr.get_backward_dispatcher();

    // 案例 A: stride=2 padding=1 K=3, H=W=16 (对应训练下采样 640->320 同比例)
    constexpr int B = 1, IC = 2, OC = 3, H = 16, W = 16, K = 3, S = 2, P = 1;
    const int OH = (H + 2 * P - K) / S + 1;
    const int OW = (W + 2 * P - K) / S + 1;
    printf("案例A: B=%d IC=%d OC=%d H=%d W=%d K=%d S=%d P=%d OH=%d OW=%d\n",
           B, IC, OC, H, W, K, S, P, OH, OW);

    auto input = make_random(B * IC * H * W, 1.0f, 901);
    auto weight = make_random(OC * IC * K * K, 0.3f, 902);
    auto grad_out = make_random(B * OC * OH * OW, 1.0f, 903);

    // CPU 参考
    layers::conv2d_layer conv(IC, OC, K, S, P, core::_LINEAR);
    conv.set_input_shape(H, W);
    std::copy(weight.begin(), weight.end(), conv.weights.begin());
    core::aligned_vector<float> input_al(input.begin(), input.end());
    core::aligned_vector<float> grad_al(grad_out.begin(), grad_out.end());
    conv.full_input = input_al;
    conv.forward_cpu(input_al, B);
    conv.full_output = conv.output;
    core::aligned_vector<float> cpu_grad_in;
    conv.backward(grad_al, &cpu_grad_in, B);
    std::vector<float> cpu_dw(conv.dw.begin(), conv.dw.end());
    std::vector<float> cpu_db(conv.db.begin(), conv.db.end());

    // GPU
    auto in_gpu = bwd.upload_tensor(input);
    auto w_gpu = bwd.upload_tensor(weight);
    auto g_gpu = bwd.upload_tensor(grad_out);
    if (!in_gpu.ok() || !w_gpu.ok() || !g_gpu.ok()) { printf("upload fail\n"); return 1; }
    auto r = bwd.dispatch_conv2d_backward_gpu(
        in_gpu.value(), w_gpu.value(), g_gpu.value(),
        B, IC, OC, H, W, K, S, P, OH, OW);
    if (!r.ok()) { printf("dispatch fail: %s\n", r.error_string().c_str()); return 1; }
    std::vector<float> gpu_grad_in, gpu_dw, gpu_db;
    bwd.download_tensor(r.value().grad_input, gpu_grad_in);
    bwd.download_tensor(r.value().grad_weights, gpu_dw);
    bwd.download_tensor(r.value().grad_bias, gpu_db);

    bool a1 = close_report(gpu_grad_in, std::vector<float>(cpu_grad_in.begin(), cpu_grad_in.end()), 1e-4f, "A grad_input");
    bool a2 = close_report(gpu_dw, cpu_dw, 1e-4f, "A grad_weights");
    bool a3 = close_report(gpu_db, cpu_db, 1e-4f, "A grad_bias");

    // 案例 B: 更大 640x320 下的单通道测试（同训练 backbone 首层结构 IC=3 OC=16 S=2 P=1）
    {
        constexpr int B2 = 1, IC2 = 3, OC2 = 16, H2 = 32, W2 = 32, K2 = 3, S2 = 2, P2 = 1;
        const int OH2 = (H2 + 2 * P2 - K2) / S2 + 1;
        const int OW2 = (W2 + 2 * P2 - K2) / S2 + 1;
        printf("案例B: B=%d IC=%d OC=%d H=%d W=%d K=%d S=%d P=%d OH=%d OW=%d\n",
               B2, IC2, OC2, H2, W2, K2, S2, P2, OH2, OW2);
        auto in2 = make_random(B2 * IC2 * H2 * W2, 1.0f, 910);
        auto w2 = make_random(OC2 * IC2 * K2 * K2, 0.3f, 911);
        auto g2 = make_random(B2 * OC2 * OH2 * OW2, 1.0f, 912);

        layers::conv2d_layer conv2(IC2, OC2, K2, S2, P2, core::_LINEAR);
        conv2.set_input_shape(H2, W2);
        std::copy(w2.begin(), w2.end(), conv2.weights.begin());
        core::aligned_vector<float> in2al(in2.begin(), in2.end());
        core::aligned_vector<float> g2al(g2.begin(), g2.end());
        conv2.full_input = in2al;
        conv2.forward_cpu(in2al, B2);
        conv2.full_output = conv2.output;
        core::aligned_vector<float> cpu_gi2;
        conv2.backward(g2al, &cpu_gi2, B2);
        std::vector<float> cpu_dw2(conv2.dw.begin(), conv2.dw.end());
        std::vector<float> cpu_db2(conv2.db.begin(), conv2.db.end());

        auto in2g = bwd.upload_tensor(in2);
        auto w2g = bwd.upload_tensor(w2);
        auto g2g = bwd.upload_tensor(g2);
        auto r2 = bwd.dispatch_conv2d_backward_gpu(
            in2g.value(), w2g.value(), g2g.value(),
            B2, IC2, OC2, H2, W2, K2, S2, P2, OH2, OW2);
        std::vector<float> gi2, dw2, db2;
        bwd.download_tensor(r2.value().grad_input, gi2);
        bwd.download_tensor(r2.value().grad_weights, dw2);
        bwd.download_tensor(r2.value().grad_bias, db2);
        close_report(gi2, std::vector<float>(cpu_gi2.begin(), cpu_gi2.end()), 1e-4f, "B grad_input");
        close_report(dw2, cpu_dw2, 1e-4f, "B grad_weights");
        close_report(db2, cpu_db2, 1e-4f, "B grad_bias");
    }

    // 案例 C: 训练同规模 stride=2（640x640 输入 → 320x320 输出，IC=16 OC=32）
    {
        constexpr int B3 = 1, IC3 = 16, OC3 = 32, H3 = 64, W3 = 64, K3 = 3, S3 = 2, P3 = 1;
        const int OH3 = (H3 + 2 * P3 - K3) / S3 + 1;
        const int OW3 = (W3 + 2 * P3 - K3) / S3 + 1;
        printf("案例C: B=%d IC=%d OC=%d H=%d W=%d K=%d S=%d P=%d OH=%d OW=%d\n",
               B3, IC3, OC3, H3, W3, K3, S3, P3, OH3, OW3);
        auto in3 = make_random(B3 * IC3 * H3 * W3, 1.0f, 920);
        auto w3 = make_random(OC3 * IC3 * K3 * K3, 0.3f, 921);
        auto g3 = make_random(B3 * OC3 * OH3 * OW3, 1.0f, 922);

        layers::conv2d_layer conv3(IC3, OC3, K3, S3, P3, core::_LINEAR);
        conv3.set_input_shape(H3, W3);
        std::copy(w3.begin(), w3.end(), conv3.weights.begin());
        core::aligned_vector<float> in3al(in3.begin(), in3.end());
        core::aligned_vector<float> g3al(g3.begin(), g3.end());
        conv3.full_input = in3al;
        conv3.forward_cpu(in3al, B3);
        conv3.full_output = conv3.output;
        core::aligned_vector<float> cpu_gi3;
        conv3.backward(g3al, &cpu_gi3, B3);
        std::vector<float> cpu_dw3(conv3.dw.begin(), conv3.dw.end());
        std::vector<float> cpu_db3(conv3.db.begin(), conv3.db.end());

        auto in3g = bwd.upload_tensor(in3);
        auto w3g = bwd.upload_tensor(w3);
        auto g3g = bwd.upload_tensor(g3);
        auto r3 = bwd.dispatch_conv2d_backward_gpu(
            in3g.value(), w3g.value(), g3g.value(),
            B3, IC3, OC3, H3, W3, K3, S3, P3, OH3, OW3);
        if (!r3.ok()) { printf("C dispatch fail\n"); return 1; }
        std::vector<float> gi3, dw3, db3;
        bwd.download_tensor(r3.value().grad_input, gi3);
        bwd.download_tensor(r3.value().grad_weights, dw3);
        bwd.download_tensor(r3.value().grad_bias, db3);
        close_report(gi3, std::vector<float>(cpu_gi3.begin(), cpu_gi3.end()), 1e-4f, "C grad_input");
        close_report(dw3, cpu_dw3, 1e-4f, "C grad_weights");
        close_report(db3, cpu_db3, 1e-4f, "C grad_bias");
    }

    printf("结果: A_gi=%s A_dw=%s A_db=%s\n", a1 ? "OK" : "FAIL", a2 ? "OK" : "FAIL", a3 ? "OK" : "FAIL");
    bool all_conv = a1 && a2 && a3;

    // ── 案例 D: BN backward GPU vs CPU（嫌疑2：NCHW 布局 + g_scale clamp）──
    {
        constexpr int B4 = 1, C4 = 16, H4 = 8, W4 = 8;
        int S4 = H4 * W4;
        auto bn_in = make_random(B4 * C4 * S4, 1.0f, 930);
        auto bn_grad = make_random(B4 * C4 * S4, 1.0f, 931);
        auto gamma_d = make_random(C4, 0.5f, 932);
        auto beta_d = make_random(C4, 0.5f, 933);

        layers::batch_norm_layer bn(C4, 0.1f, 1e-5f);
        bn.set_training(true);
        std::copy(gamma_d.begin(), gamma_d.end(), bn.gamma.begin());
        std::copy(beta_d.begin(), beta_d.end(), bn.beta.begin());
        bn.spatial_size = S4;
        core::aligned_vector<float> bn_in_al(bn_in.begin(), bn_in.end());
        core::aligned_vector<float> bn_grad_al(bn_grad.begin(), bn_grad.end());
        bn.forward(bn_in_al, B4, S4);
        core::aligned_vector<float> cpu_bn_gi;
        bn.backward(bn_grad_al, &cpu_bn_gi, B4);
        std::vector<float> cpu_bn_dg(bn.dgamma.begin(), bn.dgamma.end());
        std::vector<float> cpu_bn_db(bn.dbeta.begin(), bn.dbeta.end());

        // 准备 GPU batch stats（forward shader 语义：variance 不含 eps，std_dev=sqrt(v+eps)）
        auto& fwd = mgr.get_forward_dispatcher();
        auto in_g = fwd.upload_tensor(bn_in);
        auto grad_g = fwd.upload_tensor(bn_grad);
        auto gam_g = fwd.upload_tensor(gamma_d);
        auto mean_g = fwd.upload_tensor(std::vector<float>(C4, 0.0f));
        auto var_g = fwd.upload_tensor(std::vector<float>(C4, 1.0f));
        auto mean_out = fwd.upload_tensor(std::vector<float>(C4, 0.0f)).value();
        auto var_out = fwd.upload_tensor(std::vector<float>(C4, 0.0f)).value();
        auto sd_out = fwd.upload_tensor(std::vector<float>(C4, 0.0f)).value();
        auto norm_out = fwd.upload_tensor(std::vector<float>(B4 * C4 * S4, 0.0f)).value();
        auto stg = fwd.dispatch_batch_stats_forward(
            in_g.value(), mean_out, var_out, sd_out, norm_out, C4, B4 * C4 * S4, S4, B4, 1e-5f);
        if (stg.ok()) {
            std::vector<float> mean_v, var_v;
            bwd.download_tensor(mean_out, mean_v);
            bwd.download_tensor(var_out, var_v);
            auto mean_g2 = bwd.upload_tensor(mean_v);
            auto var_g2 = bwd.upload_tensor(var_v);
            auto bn_r = bwd.dispatch_bn_backward_gpu(
                in_g.value(), grad_g.value(), gam_g.value(),
                mean_g2.value(), var_g2.value(),
                B4, C4, S4, 1e-5f);
            if (bn_r.ok()) {
                std::vector<float> gi4;
                bwd.download_tensor(bn_r.value(), gi4);
                close_report(gi4, std::vector<float>(cpu_bn_gi.begin(), cpu_bn_gi.end()), 1e-4f, "D bn grad_input");
            } else printf("[FAIL] D bn backward dispatch\n");
        } else printf("[FAIL] D batch stats dispatch\n");
    }

    // ── 案例 E: C2F 整层大图（H=W=32，训练同比例）GPU forward+backward vs CPU ──
    {
        constexpr int B5 = 1, IN5 = 8, OUT5 = 8, H5 = 32, W5 = 32, NB5 = 2;
        float eps5 = 1e-5f;
        compatible::yolov8::layers::c2f_layer ref5(IN5, OUT5, NB5, true, 0.5f);
        ref5.set_input_shape(H5, W5);
        compatible::yolov8::layers::c2f_layer gpu5(IN5, OUT5, NB5, true, 0.5f);
        gpu5.set_input_shape(H5, W5);

        std::vector<AI::network::layers::conv2d_layer*> rcs, gcs;
        rcs.push_back(ref5.get_cv1());
        gcs.push_back(gpu5.get_cv1());
        for (int bi = 0; bi < NB5; ++bi) {
            rcs.push_back(ref5.get_block(bi)->get_cv1());
            rcs.push_back(ref5.get_block(bi)->get_cv2());
            gcs.push_back(gpu5.get_block(bi)->get_cv1());
            gcs.push_back(gpu5.get_block(bi)->get_cv2());
        }
        rcs.push_back(ref5.get_cv2());
        gcs.push_back(gpu5.get_cv2());

        uint32_t sd5 = 100;
        for (size_t ci = 0; ci < rcs.size(); ++ci) {
            auto w = make_random(rcs[ci]->weights.size(), 0.3f, sd5++);
            std::copy(w.begin(), w.end(), rcs[ci]->weights.begin());
            std::copy(w.begin(), w.end(), gcs[ci]->weights.begin());
            auto g = make_random(rcs[ci]->bn->gamma.size(), 0.5f, sd5++);
            std::copy(g.begin(), g.end(), rcs[ci]->bn->gamma.begin());
            std::copy(g.begin(), g.end(), gcs[ci]->bn->gamma.begin());
            auto bt = make_random(rcs[ci]->bn->beta.size(), 0.5f, sd5++);
            std::copy(bt.begin(), bt.end(), rcs[ci]->bn->beta.begin());
            std::copy(bt.begin(), bt.end(), gcs[ci]->bn->beta.begin());
        }

        auto in5 = make_random(B5 * IN5 * H5 * W5, 1.0f, 555);
        core::aligned_vector<float> in5al(in5.begin(), in5.end());
        core::aligned_vector<float> ref_out5;
        ref5.forward_cpu(in5al, ref_out5, B5);
        core::aligned_vector<float> ref_grad5(B5 * OUT5 * H5 * W5, 1.0f);
        core::aligned_vector<float> ref_gi5;
        ref5.backward(ref_grad5, ref_gi5, B5);
        std::vector<std::vector<float>> ref_dw5;
        for (auto* c : rcs) ref_dw5.emplace_back(c->dw.begin(), c->dw.end());

        auto& fwd5 = mgr.get_forward_dispatcher();
        auto& bwd5 = mgr.get_backward_dispatcher();
        auto in5g = fwd5.upload_tensor(in5);
        std::vector<AI::network::gpu::gpu_tensor> w5, b5, gm5, bt5, m5, v5;
        for (size_t ci = 0; ci < gcs.size(); ++ci) {
            w5.push_back(fwd5.upload_tensor(std::vector<float>(gcs[ci]->weights.begin(), gcs[ci]->weights.end())).value());
            std::vector<float> bd(gcs[ci]->bias.begin(), gcs[ci]->bias.end());
            if (gcs[ci]->use_bn && gcs[ci]->bn) std::fill(bd.begin(), bd.end(), 0.0f);
            b5.push_back(fwd5.upload_tensor(bd).value());
            gm5.push_back(fwd5.upload_tensor(std::vector<float>(gcs[ci]->bn->gamma.begin(), gcs[ci]->bn->gamma.end())).value());
            bt5.push_back(fwd5.upload_tensor(std::vector<float>(gcs[ci]->bn->beta.begin(), gcs[ci]->bn->beta.end())).value());
            m5.push_back(fwd5.upload_tensor(std::vector<float>(gcs[ci]->bn->running_mean.begin(), gcs[ci]->bn->running_mean.end())).value());
            v5.push_back(fwd5.upload_tensor(std::vector<float>(gcs[ci]->bn->running_var.begin(), gcs[ci]->bn->running_var.end())).value());
        }
        auto f5r = gpu5.forward_gpu_resident(in5g.value(), B5, fwd5, w5, b5, gm5, bt5, m5, v5, eps5);
        if (!f5r.ok()) { printf("[FAIL] E forward\n"); all_conv = false; }
        else {
            std::vector<float> o5;
            fwd5.download_tensor(f5r.value(), o5);
            close_report(o5, std::vector<float>(ref_out5.begin(), ref_out5.end()), 1e-4f, "E forward 输出");
            auto g5g = bwd5.upload_tensor(std::vector<float>(ref_grad5.begin(), ref_grad5.end()));
            auto r5 = gpu5.backward_gpu(g5g.value(), bwd5, w5, gm5, m5, v5, B5);
            if (!r5.ok()) { printf("[FAIL] E backward\n"); all_conv = false; }
            else {
                std::vector<float> gi5;
                bwd5.download_tensor(r5.value().grad_input, gi5);
                close_report(gi5, std::vector<float>(ref_gi5.begin(), ref_gi5.end()), 1e-4f, "E backward grad_input");
                for (size_t ci = 0; ci < gcs.size() && ci < r5.value().conv_grads.size(); ++ci) {
                    close_report(r5.value().conv_grads[ci].grad_weights, ref_dw5[ci], 3e-4f,
                                 ("E conv[" + std::to_string(ci) + "] dw").c_str());
                }
            }
        }
    }

    // ── 案例 F: 隔离变量——C 的 OC=32 大组但小图（H=W=32），验证 group_y>1 是否触发
    {
        constexpr int B6 = 1, IC6 = 16, OC6 = 32, H6 = 32, W6 = 32, K6 = 3, S6 = 2, P6 = 1;
        const int OH6 = (H6 + 2 * P6 - K6) / S6 + 1;
        const int OW6 = (W6 + 2 * P6 - K6) / S6 + 1;
        printf("案例F: B=%d IC=%d OC=%d H=%d W=%d K=%d S=%d P=%d OH=%d OW=%d\n",
               B6, IC6, OC6, H6, W6, K6, S6, P6, OH6, OW6);
        auto in6 = make_random(B6 * IC6 * H6 * W6, 1.0f, 950);
        auto w6 = make_random(OC6 * IC6 * K6 * K6, 0.3f, 951);
        auto g6 = make_random(B6 * OC6 * OH6 * OW6, 1.0f, 952);
        layers::conv2d_layer conv6(IC6, OC6, K6, S6, P6, core::_LINEAR);
        conv6.set_input_shape(H6, W6);
        std::copy(w6.begin(), w6.end(), conv6.weights.begin());
        core::aligned_vector<float> in6al(in6.begin(), in6.end());
        core::aligned_vector<float> g6al(g6.begin(), g6.end());
        conv6.full_input = in6al;
        conv6.forward_cpu(in6al, B6);
        conv6.full_output = conv6.output;
        core::aligned_vector<float> cpu_gi6;
        conv6.backward(g6al, &cpu_gi6, B6);
        std::vector<float> cpu_dw6(conv6.dw.begin(), conv6.dw.end());
        std::vector<float> cpu_db6(conv6.db.begin(), conv6.db.end());
        auto in6g = bwd.upload_tensor(in6);
        auto w6g = bwd.upload_tensor(w6);
        auto g6g = bwd.upload_tensor(g6);
        auto r6 = bwd.dispatch_conv2d_backward_gpu(
            in6g.value(), w6g.value(), g6g.value(),
            B6, IC6, OC6, H6, W6, K6, S6, P6, OH6, OW6);
        std::vector<float> gi6, dw6, db6;
        bwd.download_tensor(r6.value().grad_input, gi6);
        bwd.download_tensor(r6.value().grad_weights, dw6);
        bwd.download_tensor(r6.value().grad_bias, db6);
        close_report(gi6, std::vector<float>(cpu_gi6.begin(), cpu_gi6.end()), 1e-4f, "F grad_input");
        close_report(dw6, cpu_dw6, 1e-4f, "F grad_weights");
        close_report(db6, cpu_db6, 1e-4f, "F grad_bias");
    }

    // ── 案例 G: 隔离变量——C 的空间 64x64 但 OC=8（group_y=1），验证大空间是否触发
    {
        constexpr int B7 = 1, IC7 = 16, OC7 = 8, H7 = 64, W7 = 64, K7 = 3, S7 = 2, P7 = 1;
        const int OH7 = (H7 + 2 * P7 - K7) / S7 + 1;
        const int OW7 = (W7 + 2 * P7 - K7) / S7 + 1;
        printf("案例G: B=%d IC=%d OC=%d H=%d W=%d K=%d S=%d P=%d OH=%d OW=%d\n",
               B7, IC7, OC7, H7, W7, K7, S7, P7, OH7, OW7);
        auto in7 = make_random(B7 * IC7 * H7 * W7, 1.0f, 960);
        auto w7 = make_random(OC7 * IC7 * K7 * K7, 0.3f, 961);
        auto g7 = make_random(B7 * OC7 * OH7 * OW7, 1.0f, 962);
        layers::conv2d_layer conv7(IC7, OC7, K7, S7, P7, core::_LINEAR);
        conv7.set_input_shape(H7, W7);
        std::copy(w7.begin(), w7.end(), conv7.weights.begin());
        core::aligned_vector<float> in7al(in7.begin(), in7.end());
        core::aligned_vector<float> g7al(g7.begin(), g7.end());
        conv7.full_input = in7al;
        conv7.forward_cpu(in7al, B7);
        conv7.full_output = conv7.output;
        core::aligned_vector<float> cpu_gi7;
        conv7.backward(g7al, &cpu_gi7, B7);
        std::vector<float> cpu_dw7(conv7.dw.begin(), conv7.dw.end());
        std::vector<float> cpu_db7(conv7.db.begin(), conv7.db.end());
        auto in7g = bwd.upload_tensor(in7);
        auto w7g = bwd.upload_tensor(w7);
        auto g7g = bwd.upload_tensor(g7);
        auto r7 = bwd.dispatch_conv2d_backward_gpu(
            in7g.value(), w7g.value(), g7g.value(),
            B7, IC7, OC7, H7, W7, K7, S7, P7, OH7, OW7);
        std::vector<float> gi7, dw7, db7;
        bwd.download_tensor(r7.value().grad_input, gi7);
        bwd.download_tensor(r7.value().grad_weights, dw7);
        bwd.download_tensor(r7.value().grad_bias, db7);
        close_report(gi7, std::vector<float>(cpu_gi7.begin(), cpu_gi7.end()), 1e-4f, "G grad_input");
        close_report(dw7, cpu_dw7, 1e-4f, "G grad_weights");
        close_report(db7, cpu_db7, 1e-4f, "G grad_bias");
    }

    // ── 案例 H: 打印 C 案例 grad_bias 完整对比，找错误模式 ──
    {
        constexpr int B8 = 1, IC8 = 16, OC8 = 32, H8 = 64, W8 = 64, K8 = 3, S8 = 2, P8 = 1;
        const int OH8 = (H8 + 2 * P8 - K8) / S8 + 1;
        const int OW8 = (W8 + 2 * P8 - K8) / S8 + 1;
        printf("案例H: OC=%d OH=%d OW=%d B_OH_OW=%d\n", OC8, OH8, OW8, B8 * OH8 * OW8);
        auto in8 = make_random(B8 * IC8 * H8 * W8, 1.0f, 901);
        auto w8 = make_random(OC8 * IC8 * K8 * K8, 0.3f, 902);
        auto g8 = make_random(B8 * OC8 * OH8 * OW8, 1.0f, 903);  // 与 C 同 seed
        auto in8g = bwd.upload_tensor(in8);
        auto w8g = bwd.upload_tensor(w8);
        auto g8g = bwd.upload_tensor(g8);
        auto r8 = bwd.dispatch_conv2d_backward_gpu(
            in8g.value(), w8g.value(), g8g.value(),
            B8, IC8, OC8, H8, W8, K8, S8, P8, OH8, OW8);
        if (r8.ok()) {
            std::vector<float> gpu_db8;
            bwd.download_tensor(r8.value().grad_bias, gpu_db8);
            // CPU 参考
            std::vector<float> cpu_db8(OC8, 0.0f);
            for (int oc = 0; oc < OC8; ++oc)
                for (int i = 0; i < OH8 * OW8; ++i)
                    cpu_db8[oc] += g8[oc * OH8 * OW8 + i];
            printf("  oc |   gpu      cpu      diff\n");
            for (int oc = 0; oc < OC8; ++oc) {
                float d = gpu_db8[oc] - cpu_db8[oc];
                if (std::fabs(d) > 0.01f)
                    printf("  %2d | %9.4f %9.4f %9.4f\n", oc, gpu_db8[oc], cpu_db8[oc], d);
            }
        } else {
            printf("[FAIL] H dispatch: %s\n", r8.error_string().c_str());
        }
    }

    return all_conv ? 0 : 1;
}
