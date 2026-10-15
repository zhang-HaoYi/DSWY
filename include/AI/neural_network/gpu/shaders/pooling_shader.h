// pooling_shader.h - 池化计算着色器（GLSL）
//
// 职责：
// - 提供 MaxPool / AvgPool 的 GPU 前向快路径
//   - k_pooling_2x2_glsl：仅 kernel=2x2、stride=2 场景
//   - k_pooling_general_glsl：支持任意 kernel_size x kernel_size，任意 stride / padding
// - 提供 MaxPool / AvgPool 的 GPU 反向快路径（**gather 式，无原子**）
//   - k_maxpool_backward_*：每输入一线程，若为覆盖窗口的 first-max 则累加 dy
//   - k_avgpool_backward_*：每输入一线程，sum += dy[out]/count[out]，无 CAS
// - 输入 SSBO x[] 按 [B,C,H,W] 展平
// - 输出 SSBO y[] 尺寸 [B,C,OH,OW]
// - 独立成文件，不写入弃用文件 rhi/compute_shader.h（见 GPU spec 1.5）
//
// push_constants 布局（int[]，【约束】全部为int类型）：
//   前向着色器：
//   [0] = in_h  输入单图高 H
//   [1] = in_w  输入单图宽 W
//   [2] = out_c 外层总数 = B * C（按 image [B,C,H,W] 展平）
//   [3] = mode  池化模式：0=Max 1=Avg
//   通用前向着色器额外：
//   [4] = kernel_size  池化窗口大小 K（K×K 正方形窗口）
//   [5] = stride       步幅 S
//   [6] = padding      填充 P（零填充）
//   [7] = out_h        输出单图高 OH
//   [8] = out_w        输出单图宽 OW
//   反向着色器：
//   [0] = in_h        输入单图高 H
//   [1] = in_w        输入单图宽 W
//   [2] = out_c       外层总数 = B * C
//   [3] = kernel_size 池化窗口大小 K
//   [4] = stride      步幅 S
//   [5] = padding     填充 P
//   [6] = out_h       输出单图高 OH
//   [7] = out_w       输出单图宽 OW
//
// 线程映射：
//   前向：每**输出**元素一个全局 ID（gl_GlobalInvocationID.x = 输出展平索引）
//   反向（gather）：每**输入**元素一个全局 ID（索引 = bc*in_h*in_w，写 dx[total]）

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// 2x2 池化前向计算着色器（GLSL 430）
inline const char* k_pooling_2x2_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { float x[]; };
layout(std430, binding = 1) buffer Output { float y[]; };

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // in_h：输入单图高 H（偶数）
uniform int push_constant_1_1;  // in_w：输入单图宽 W（偶数）
uniform int push_constant_1_2;  // out_c：外层总数 = B*C（按 image [B,C,H,W] 展平）
uniform int push_constant_1_3;  // mode：池化模式 0=Max 1=Avg

void main() {
    uint total = gl_GlobalInvocationID.x;
    int h = push_constant_1_0;
    int w = push_constant_1_1;
    int oc = push_constant_1_2;
    int md = push_constant_1_3;
    int out_h = h / 2;
    int out_w = w / 2;
    if (total >= uint(oc * out_h * out_w)) return;

    // 输出展平索引 → (外层 ic, 行 oh, 列 ow)
    int ow = int(total) % out_w;
    int t  = int(total) / out_w;
    int oh = t % out_h;
    int ic = t / out_h;

    // 输入 2x2 邻域左上角基址
    uint base = uint(ic) * uint(h * w) + uint(oh * 2) * uint(w) + uint(ow * 2);

    float v00 = x[base];
    float v01 = x[base + 1u];
    float v10 = x[base + uint(w)];
    float v11 = x[base + uint(w) + 1u];

    if (md == 0) {
        // Max 池化：取四者最大值
        float m = max(max(v00, v01), max(v10, v11));
        y[total] = m;
    } else {
        // Avg 池化：H、W 为偶数且无 padding，窗口恒为 4 个有效元素
        y[total] = (v00 + v01 + v10 + v11) * 0.25;
    }
}
)";

// 通用池化前向计算着色器（GLSL 430）— 支持任意 kernel_size x kernel_size
//
// 职责：
// - 支持任意 kernel_size x kernel_size 的 MaxPool / AvgPool 前向计算
// - 2D dispatch（OW, OH），通道批处理（B*C 个通道层展平为一个维度）
// - 每线程处理一个输出元素，遍历 kernel 窗口
// - Avg 模式正确处理 padding 边界（仅累加有效输入元素）
//
// push_constants 布局（int[9]，【约束】全部为 int 类型）：
//   [0] = in_h        输入单图高 H
//   [1] = in_w        输入单图宽 W
//   [2] = out_c       外层总数 = B * C
//   [3] = mode        池化模式：0=Max 1=Avg
//   [4] = kernel_size 池化窗口大小 K（K×K 正方形窗口）
//   [5] = stride      步幅 S
//   [6] = padding     填充 P（零填充）
//   [7] = out_h       输出单图高 OH
//   [8] = out_w       输出单图宽 OW
//
// 线程映射：每输出元素一个全局 ID（gl_GlobalInvocationID.x = 输出展平索引）
inline const char* k_pooling_general_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { float x[]; };
layout(std430, binding = 1) buffer Output { float y[]; };

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // in_h：输入单图高 H
uniform int push_constant_1_1;  // in_w：输入单图宽 W
uniform int push_constant_1_2;  // out_c：外层总数 = B*C（按 image [B,C,H,W] 展平）
uniform int push_constant_1_3;  // mode：池化模式 0=Max 1=Avg
uniform int push_constant_1_4;  // kernel_size：池化窗口大小 K（K×K）
uniform int push_constant_1_5;  // stride：步幅 S
uniform int push_constant_1_6;  // padding：填充 P
uniform int push_constant_1_7;  // out_h：输出单图高 OH
uniform int push_constant_1_8;  // out_w：输出单图宽 OW

void main() {
    uint total = gl_GlobalInvocationID.x;

    int h      = push_constant_1_0;  // 输入高
    int w      = push_constant_1_1;  // 输入宽
    int oc     = push_constant_1_2;  // B*C
    int md     = push_constant_1_3;  // 模式
    int ks     = push_constant_1_4;  // kernel_size
    int st     = push_constant_1_5;  // stride
    int pd     = push_constant_1_6;  // padding
    int oh_out = push_constant_1_7;  // 输出高
    int ow_out = push_constant_1_8;  // 输出宽

    // 总输出元素数 = oc * oh_out * ow_out
    if (total >= uint(oc * oh_out * ow_out)) return;

    // 输出展平索引 → (外层 ic, 行 oh, 列 ow)
    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    // 输入通道基址（展平后每个通道占 h * w 个元素）
    uint ch_base = uint(ic) * uint(h * w);

    if (md == 0) {
        // ==================== Max 池化 ====================
        // 【P3-R / D 修复】窗口内**零个**有效元素时必须输出 `0.0f` 与 CPU 参考对齐
        //（CPU `MaxPoolOperator::forward` 走 `max_idx == SIZE_MAX` 分支 ⇒ `max_val = 0.0f`），
        // 而不是 `-FLT_MAX`。`found` 用**严格** `>` 判定，与 CPU 的 `val > max_val`（初值
        // -FLT_MAX）逐位同语义。
        // ⚠️ 可达性：本核的 Max 分支在生产链上**不可达**（生成方只有 AvgPool 走通用核；
        // `MaxPoolOperator::forward_gpu_impl` 只调 2x2 快路径，而 2x2 窗口恒有 4 个有效元素）
        // ⇒ 本修正属**对称修正、零用例覆盖**（见台账）。
        // 〔**P4 补正（上面的可达性结论已作废，原文保留）**：P4 起 `MaxPoolOperator::forward_gpu_impl`
        //  按配置分流（2x2/s=2/p=0 走快路径，**其余一律走本通用核**，`mode=0`），且门禁
        //  `gpu_kernel_supported()` 放宽为恒真 ⇒ 本 Max 分支在生产链上**可达**（SPPF 的池化恒为
        //  `(k, 1, k/2)`），并已由 `test_gpu_pooling_general` 的 Max 用例真跑覆盖（GL/DX12 各有一条
        //  `padding >= kernel_size` 的零有效元素窗口用例）。〕
        float max_val = -3.4028235e+38;  // -FLT_MAX
        bool found = false;

        for (int kh = 0; kh < ks; kh++) {
            int in_row = oh * st - pd + kh;
            // 跳过超出上边界和下边界的行
            if (in_row < 0 || in_row >= h) continue;
            for (int kw = 0; kw < ks; kw++) {
                int in_col = ow * st - pd + kw;
                // 跳过超出左边界和右边界的列
                if (in_col < 0 || in_col >= w) continue;
                float val = x[ch_base + uint(in_row) * uint(w) + uint(in_col)];
                if (val > max_val) {
                    max_val = val;
                    found = true;
                }
            }
        }

        y[total] = found ? max_val : 0.0f;
    } else {
        // ==================== Avg 池化 ====================
        float sum = 0.0;
        int count = 0;

        for (int kh = 0; kh < ks; kh++) {
            int in_row = oh * st - pd + kh;
            if (in_row < 0 || in_row >= h) continue;
            for (int kw = 0; kw < ks; kw++) {
                int in_col = ow * st - pd + kw;
                if (in_col < 0 || in_col >= w) continue;
                sum += x[ch_base + uint(in_row) * uint(w) + uint(in_col)];
                count++;
            }
        }

        // 【P3-R / D 修复】零个有效元素时必须与 CPU 的 `0.0f` 对齐 —— 原式 `sum / float(count)`
        // 是 `0.0 / 0.0` = **NaN**（CPU `AvgPoolOperator::forward` 为 `(count > 0) ? … : 0.0f`）。
        // 该分支在生产链上**可达**（AvgPool 的 `gpu_kernel_supported()` 恒 true ⇒
        // 非 2x2 的 AvgPool 直接走本核），`padding >= kernel_size` 时必然出现零有效元素窗口。
        y[total] = (count > 0) ? (sum / float(count)) : 0.0f;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// MaxPool Backward (gather 式): 每输入一线程，判断是否为覆盖窗口的 first-max
// ═══════════════════════════════════════════════════════════════════════════
// 【D5 修复 / 方向 A】原实现为**散射 + CAS 原子加**（每输出一线程找 first-match 后
// AtomicAddFloat）；DX12 上 CAS 重试环 `out original` 误判导致精确 2×（D5）。
// 改为 gather：每输入一线程，遍历所有覆盖它的输出窗口；若本输入是该窗口的
// **first-max**（与 CPU `val > max_val` 严格大于、首个命中语义逐位一致，含 ties），
// 则累加 dy[out]。**无任何原子**，累加顺序 = 窗口 (oh, ow) 字典序，与 CPU
// backward 的 (oh, ow) 双层循环一致 ⇒ 可逐位对齐（浮点结合律无关）。
//
// binding: [0]=grad_output, [1]=input(原始输入), [2]=forward_output(前向输出，保持
//          与宿主绑定布局兼容；核内 first-max 由 x 扫描得出，不依赖 y),
//          [3]=grad_input(float，**每线程独写**，无需预置零)
// push_constants: [0]=in_h, [1]=in_w, [2]=B*C, [3]=kernel_size,
//                 [4]=stride, [5]=padding, [6]=out_h, [7]=out_w
//
// 线程映射：每**输入**元素一个线程（gl_GlobalInvocationID.x = 输入展平索引）
inline const char* k_maxpool_backward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOutput  { float dy[]; };
layout(std430, binding = 1) buffer Input       { float x[]; };
layout(std430, binding = 2) buffer FwdOutput   { float y[]; };
layout(std430, binding = 3) buffer GradInput   { float dx[]; };

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // in_h：输入单图高 H
uniform int push_constant_1_1;  // in_w：输入单图宽 W
uniform int push_constant_1_2;  // out_c：外层总数 = B*C
uniform int push_constant_1_3;  // kernel_size：池化窗口大小 K
uniform int push_constant_1_4;  // stride：步幅 S
uniform int push_constant_1_5;  // padding：填充 P
uniform int push_constant_1_6;  // out_h：输出单图高 OH
uniform int push_constant_1_7;  // out_w：输出单图宽 OW

void main() {
    uint total = gl_GlobalInvocationID.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int ks = push_constant_1_3;
    int st = push_constant_1_4;
    int pd = push_constant_1_5;
    int oh_out = push_constant_1_6;
    int ow_out = push_constant_1_7;

    if (total >= uint(oc * h * w)) return;

    // 输入展平索引 → (外层 ic, 行 in_row, 列 in_col)
    int in_col = int(total) % w;
    int t  = int(total) / w;
    int in_row = t % h;
    int ic = t / h;

    uint ch_base_in  = uint(ic) * uint(h * w);
    uint ch_base_out = uint(ic) * uint(oh_out * ow_out);

    // 覆盖窗口范围（与 CPU 语义一致）：
    //   窗口覆盖 in_row ⇔ oh*st - pd <= in_row < oh*st - pd + ks
    //   ⇒ oh ∈ [floor((in_row+pd-ks)/st)+1, floor((in_row+pd)/st)]，再夹到 [0, oh_out)
    int oh_lo = 0;
    if (in_row + pd >= ks) {
        oh_lo = (in_row + pd - ks) / st + 1;
    }
    int oh_hi = (in_row + pd) / st;
    if (oh_hi > oh_out - 1) oh_hi = oh_out - 1;

    int ow_lo = 0;
    if (in_col + pd >= ks) {
        ow_lo = (in_col + pd - ks) / st + 1;
    }
    int ow_hi = (in_col + pd) / st;
    if (ow_hi > ow_out - 1) ow_hi = ow_out - 1;

    float sum = 0.0;
    for (int oh = oh_lo; oh <= oh_hi; oh++) {
        if (oh < 0) continue;
        for (int ow = ow_lo; ow <= ow_hi; ow++) {
            if (ow < 0) continue;
            // 与 CPU forward 相同的 first-max 扫描（严格 >，首个命中；含 ties）
            float max_val = -3.4028235e+38;
            bool found = false;
            int best_r = -1;
            int best_c = -1;
            for (int kh = 0; kh < ks; kh++) {
                int r = oh * st - pd + kh;
                if (r < 0 || r >= h) continue;
                for (int kw = 0; kw < ks; kw++) {
                    int c = ow * st - pd + kw;
                    if (c < 0 || c >= w) continue;
                    float val = x[ch_base_in + uint(r) * uint(w) + uint(c)];
                    if (val > max_val) {
                        max_val = val;
                        found = true;
                        best_r = r;
                        best_c = c;
                    }
                }
            }
            if (!found) continue;   // 零有效元素窗口：CPU 不写 argmax（SIZE_MAX）
            if (best_r != in_row || best_c != in_col) continue;  // 非 first-max
            uint out_idx = ch_base_out + uint(oh) * uint(ow_out) + uint(ow);
            sum += dy[out_idx];
        }
    }
    dx[total] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// AvgPool Backward (gather 式): 每输入一线程，sum += dy[out]/count[out]
// ═══════════════════════════════════════════════════════════════════════════
// 【D5 修复 / 方向 A】原实现为散射 + CAS 原子加；改为 gather：每输入一线程，
// 遍历所有覆盖它的输出窗口，累加 dy[out]/count[out]（count = 窗口有效元素数）。
// **无任何原子**；累加顺序 = 窗口 (oh, ow) 字典序，与 CPU backward 的双层循环一致。
//
// binding: [0]=grad_output, [1]=grad_input(float，**每线程独写**，无需预置零)
// push_constants: [0]=in_h, [1]=in_w, [2]=B*C, [3]=kernel_size,
//                 [4]=stride, [5]=padding, [6]=out_h, [7]=out_w
//
// 线程映射：每**输入**元素一个线程（gl_GlobalInvocationID.x = 输入展平索引）
inline const char* k_avgpool_backward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOutput  { float dy[]; };
layout(std430, binding = 1) buffer GradInput   { float dx[]; };

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // in_h：输入单图高 H
uniform int push_constant_1_1;  // in_w：输入单图宽 W
uniform int push_constant_1_2;  // out_c：外层总数 = B*C
uniform int push_constant_1_3;  // kernel_size：池化窗口大小 K
uniform int push_constant_1_4;  // stride：步幅 S
uniform int push_constant_1_5;  // padding：填充 P
uniform int push_constant_1_6;  // out_h：输出单图高 OH
uniform int push_constant_1_7;  // out_w：输出单图宽 OW

void main() {
    uint total = gl_GlobalInvocationID.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int ks = push_constant_1_3;
    int st = push_constant_1_4;
    int pd = push_constant_1_5;
    int oh_out = push_constant_1_6;
    int ow_out = push_constant_1_7;

    if (total >= uint(oc * h * w)) return;

    int in_col = int(total) % w;
    int t  = int(total) / w;
    int in_row = t % h;
    int ic = t / h;

    uint ch_base = uint(ic) * uint(h * w);

    // 覆盖窗口范围（同 MaxPool gather）
    int oh_lo = 0;
    if (in_row + pd >= ks) {
        oh_lo = (in_row + pd - ks) / st + 1;
    }
    int oh_hi = (in_row + pd) / st;
    if (oh_hi > oh_out - 1) oh_hi = oh_out - 1;

    int ow_lo = 0;
    if (in_col + pd >= ks) {
        ow_lo = (in_col + pd - ks) / st + 1;
    }
    int ow_hi = (in_col + pd) / st;
    if (ow_hi > ow_out - 1) ow_hi = ow_out - 1;

    float sum = 0.0;
    for (int oh = oh_lo; oh <= oh_hi; oh++) {
        if (oh < 0) continue;
        for (int ow = ow_lo; ow <= ow_hi; ow++) {
            if (ow < 0) continue;
            // 与 CPU 相同：统计窗口有效元素个数
            int count = 0;
            for (int kh = 0; kh < ks; kh++) {
                int r = oh * st - pd + kh;
                if (r < 0 || r >= h) continue;
                for (int kw = 0; kw < ks; kw++) {
                    int c = ow * st - pd + kw;
                    if (c < 0 || c >= w) continue;
                    count++;
                }
            }
            if (count == 0) continue;
            uint out_idx = uint(ic) * uint(oh_out * ow_out) + uint(oh) * uint(ow_out) + uint(ow);
            sum += dy[out_idx] / float(count);
        }
    }
    dx[total] = sum;
}
)";


// ═══════════════════════════════════════════════════════════════════════════
// DX12 / D5 取证存史（反向核已改为 gather，本节仅保留历史结论）
// ═══════════════════════════════════════════════════════════════════════════
// 【D5 已修（本轮）】原散射核依赖 HLSL InterlockedCompareExchange CAS 循环实现
// 浮点原子加；真机 RTX 5060 + fxc/cs_5_1 + raw UAV 上「CAS 重试环 → 精确 2×」
//（单次 CAS / Load-Store 均正确）⇒ 根因收窄为 out original 首次成功误判。
// **修法 = 方向 A：gather 化反向核、彻底去掉原子**（见本文件上方四个
// k_*_backward_* 的「D5 修复 / 方向 A」注释）；门禁 pooling_gpu_backward_trusted_on_active_backend
// 已改恒真。
// 历史取证（存史，勿再当作现役缺陷）：曾登记「缺陷定位于 CAS 原子路径」——
// 已排除 double-dispatch / raw 视图描述符 / 零初始化；「修复方向在 RHI 侧」曾被
// shader-only Load/Store 变更证伪。以上结论仅解释**为何**改 gather，不代表现役问题。

// 2x2 池化前向 HLSL（DX12 原生）
// binding: u0=输入 x, u1=输出 y
// push_constants: [0]=in_h,[1]=in_w,[2]=out_c,[3]=mode
inline const char* k_pooling_2x2_hlsl = R"(
RWStructuredBuffer<float> xbuf : register(u0);
RWStructuredBuffer<float> ybuf : register(u1);

cbuffer Pooling2x2Params : register(b0) {
    int push_constant_1_0;  // in_h：输入单图高 H
    int push_constant_1_1;  // in_w：输入单图宽 W
    int push_constant_1_2;  // out_c：外层总数 = B*C
    int push_constant_1_3;  // mode：池化模式 0=Max 1=Avg
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;
    int h = push_constant_1_0;
    int w = push_constant_1_1;
    int oc = push_constant_1_2;
    int md = push_constant_1_3;
    int out_h = h / 2;
    int out_w = w / 2;
    if (total >= uint(oc * out_h * out_w)) return;

    int ow = int(total) % out_w;
    int t  = int(total) / out_w;
    int oh = t % out_h;
    int ic = t / out_h;

    uint base = uint(ic) * uint(h * w) + uint(oh * 2) * uint(w) + uint(ow * 2);

    float v00 = xbuf[base];
    float v01 = xbuf[base + 1u];
    float v10 = xbuf[base + uint(w)];
    float v11 = xbuf[base + uint(w) + 1u];

    if (md == 0) {
        float m = max(max(v00, v01), max(v10, v11));
        ybuf[total] = m;
    } else {
        ybuf[total] = (v00 + v01 + v10 + v11) * 0.25;
    }
}
)";

// 通用池化前向 HLSL（DX12 原生）— 支持任意 kernel_size x kernel_size
// binding: u0=输入 x, u1=输出 y
// push_constants: [0]=in_h,[1]=in_w,[2]=out_c,[3]=mode,[4]=kernel_size,
//                 [5]=stride,[6]=padding,[7]=out_h,[8]=out_w
inline const char* k_pooling_general_hlsl = R"(
RWStructuredBuffer<float> xbuf : register(u0);
RWStructuredBuffer<float> ybuf : register(u1);

cbuffer PoolingGeneralParams : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // mode 0=Max 1=Avg
    int push_constant_1_4;  // kernel_size K
    int push_constant_1_5;  // stride S
    int push_constant_1_6;  // padding P
    int push_constant_1_7;  // out_h OH
    int push_constant_1_8;  // out_w OW
    int push_constant_1_9;  // placeholder (alignment)
    int push_constant_1_10; // placeholder (alignment)
    int push_constant_1_11; // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;

    int h      = push_constant_1_0;
    int w      = push_constant_1_1;
    int oc     = push_constant_1_2;
    int md     = push_constant_1_3;
    int ks     = push_constant_1_4;
    int st     = push_constant_1_5;
    int pd     = push_constant_1_6;
    int oh_out = push_constant_1_7;
    int ow_out = push_constant_1_8;

    if (total >= uint(oc * oh_out * ow_out)) return;

    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    uint ch_base = uint(ic) * uint(h * w);

    if (md == 0) {
        // Max 池化
        // 【P3-R / D 修复】零个有效元素 ⇒ `0.0f`（与 CPU 参考对齐），不是 `-FLT_MAX`；
        // `found` 用严格 `>`，与 CPU 的 `val > max_val`（初值 -FLT_MAX）同语义。
        // ⚠️ 与 GLSL 侧同：本核 Max 分支在生产链上**不可达**（生成方只有 AvgPool）⇒ 对称修正、零覆盖。
        // 〔**P4 补正（上面的可达性结论已作废，原文保留）**：同上（GLSL 侧那段）——P4 起 MaxPool
        //  非 2x2 配置走本核、门禁放宽为恒真 ⇒ 本 Max 分支可达，且 DX12 侧零有效元素窗口用例已真跑。〕
        float max_val = -3.4028235e+38;
        bool found = false;
        for (int kh = 0; kh < ks; kh++) {
            int in_row = oh * st - pd + kh;
            if (in_row < 0 || in_row >= h) continue;
            for (int kw = 0; kw < ks; kw++) {
                int in_col = ow * st - pd + kw;
                if (in_col < 0 || in_col >= w) continue;
                float val = xbuf[ch_base + uint(in_row) * uint(w) + uint(in_col)];
                if (val > max_val) {
                    max_val = val;
                    found = true;
                }
            }
        }
        ybuf[total] = found ? max_val : 0.0f;
    } else {
        // Avg 池化
        float sum = 0.0;
        int count = 0;
        for (int kh = 0; kh < ks; kh++) {
            int in_row = oh * st - pd + kh;
            if (in_row < 0 || in_row >= h) continue;
            for (int kw = 0; kw < ks; kw++) {
                int in_col = ow * st - pd + kw;
                if (in_col < 0 || in_col >= w) continue;
                sum += xbuf[ch_base + uint(in_row) * uint(w) + uint(in_col)];
                count++;
            }
        }
        // 【P3-R / D 修复】零个有效元素 ⇒ `0.0f`（原来 `sum / float(count)` 是 0/0 = NaN）。
        // 该分支**可达**：AvgPool 的 `gpu_kernel_supported()` 恒 true ⇒ 非 2x2 直接走本核。
        ybuf[total] = (count > 0) ? (sum / float(count)) : 0.0f;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// MaxPool Backward HLSL（DX12 原生，**gather 式、无原子**）
// 【D5 修复 / 方向 A】与 GLSL 侧 `k_maxpool_backward_glsl` 同构：每输入一线程、
// first-max 扫描与 CPU `val > max_val` 逐位一致、无 CAS / 无 InterlockedCompareExchange。
// binding: u0=grad_output, u1=input(原始输入), u2=forward_output(保持宿主绑定布局兼容),
//          u3=grad_input（RWStructuredBuffer<float>，每线程独写，无需预置零、**非 raw 视图**）
// push_constants: [0]=in_h,[1]=in_w,[2]=B*C,[3]=kernel_size,
//                 [4]=stride,[5]=padding,[6]=out_h,[7]=out_w
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_maxpool_backward_hlsl = R"(
RWStructuredBuffer<float> dybuf : register(u0);
RWStructuredBuffer<float> xbuf  : register(u1);
RWStructuredBuffer<float> ybuf  : register(u2);
RWStructuredBuffer<float> dxbuf : register(u3);

cbuffer MaxPoolBackwardParams : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // kernel_size
    int push_constant_1_4;  // stride
    int push_constant_1_5;  // padding
    int push_constant_1_6;  // out_h
    int push_constant_1_7;  // out_w
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int ks = push_constant_1_3;
    int st = push_constant_1_4;
    int pd = push_constant_1_5;
    int oh_out = push_constant_1_6;
    int ow_out = push_constant_1_7;

    if (total >= uint(oc * h * w)) return;

    int in_col = int(total) % w;
    int t  = int(total) / w;
    int in_row = t % h;
    int ic = t / h;

    uint ch_base_in  = uint(ic) * uint(h * w);
    uint ch_base_out = uint(ic) * uint(oh_out * ow_out);

    int oh_lo = 0;
    if (in_row + pd >= ks) {
        oh_lo = (in_row + pd - ks) / st + 1;
    }
    int oh_hi = (in_row + pd) / st;
    if (oh_hi > oh_out - 1) oh_hi = oh_out - 1;

    int ow_lo = 0;
    if (in_col + pd >= ks) {
        ow_lo = (in_col + pd - ks) / st + 1;
    }
    int ow_hi = (in_col + pd) / st;
    if (ow_hi > ow_out - 1) ow_hi = ow_out - 1;

    float sum = 0.0;
    for (int oh = oh_lo; oh <= oh_hi; oh++) {
        if (oh < 0) continue;
        for (int ow = ow_lo; ow <= ow_hi; ow++) {
            if (ow < 0) continue;
            float max_val = -3.4028235e+38;
            bool found = false;
            int best_r = -1;
            int best_c = -1;
            for (int kh = 0; kh < ks; kh++) {
                int r = oh * st - pd + kh;
                if (r < 0 || r >= h) continue;
                for (int kw = 0; kw < ks; kw++) {
                    int c = ow * st - pd + kw;
                    if (c < 0 || c >= w) continue;
                    float val = xbuf[ch_base_in + uint(r) * uint(w) + uint(c)];
                    if (val > max_val) {
                        max_val = val;
                        found = true;
                        best_r = r;
                        best_c = c;
                    }
                }
            }
            if (!found) continue;
            if (best_r != in_row || best_c != in_col) continue;
            uint out_idx = ch_base_out + uint(oh) * uint(ow_out) + uint(ow);
            sum += dybuf[out_idx];
        }
    }
    dxbuf[total] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// AvgPool Backward HLSL（DX12 原生，**gather 式、无原子**）
// 【D5 修复 / 方向 A】与 GLSL 侧 `k_avgpool_backward_glsl` 同构：每输入一线程、
// sum += dy/count、无 CAS / 无 InterlockedCompareExchange / 非 raw 视图。
// binding: u0=grad_output, u1=grad_input（RWStructuredBuffer<float>，每线程独写）
// push_constants: [0]=in_h,[1]=in_w,[2]=B*C,[3]=kernel_size,
//                 [4]=stride,[5]=padding,[6]=out_h,[7]=out_w
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_avgpool_backward_hlsl = R"(
RWStructuredBuffer<float> dybuf : register(u0);
RWStructuredBuffer<float> dxbuf : register(u1);

cbuffer AvgPoolBackwardParams : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // kernel_size
    int push_constant_1_4;  // stride
    int push_constant_1_5;  // padding
    int push_constant_1_6;  // out_h
    int push_constant_1_7;  // out_w
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int ks = push_constant_1_3;
    int st = push_constant_1_4;
    int pd = push_constant_1_5;
    int oh_out = push_constant_1_6;
    int ow_out = push_constant_1_7;

    if (total >= uint(oc * h * w)) return;

    int in_col = int(total) % w;
    int t  = int(total) / w;
    int in_row = t % h;
    int ic = t / h;

    uint ch_base = uint(ic) * uint(h * w);

    int oh_lo = 0;
    if (in_row + pd >= ks) {
        oh_lo = (in_row + pd - ks) / st + 1;
    }
    int oh_hi = (in_row + pd) / st;
    if (oh_hi > oh_out - 1) oh_hi = oh_out - 1;

    int ow_lo = 0;
    if (in_col + pd >= ks) {
        ow_lo = (in_col + pd - ks) / st + 1;
    }
    int ow_hi = (in_col + pd) / st;
    if (ow_hi > ow_out - 1) ow_hi = ow_out - 1;

    float sum = 0.0;
    for (int oh = oh_lo; oh <= oh_hi; oh++) {
        if (oh < 0) continue;
        for (int ow = ow_lo; ow <= ow_hi; ow++) {
            if (ow < 0) continue;
            int count = 0;
            for (int kh = 0; kh < ks; kh++) {
                int r = oh * st - pd + kh;
                if (r < 0 || r >= h) continue;
                for (int kw = 0; kw < ks; kw++) {
                    int c = ow * st - pd + kw;
                    if (c < 0 || c >= w) continue;
                    count++;
                }
            }
            if (count == 0) continue;
            uint out_idx = uint(ic) * uint(oh_out * ow_out) + uint(oh) * uint(ow_out) + uint(ow);
            sum += dybuf[out_idx] / float(count);
        }
    }
    dxbuf[total] = sum;
}
)";


// ═══════════════════════════════════════════════════════════════════════════
// P2 路线 A · fp16 packed 存储变体（约定同 conv2d_gemm_shader.h P2 块：
// packed 半字布局 / 读端 unpack→float / 写端 16 位半字原子 / 线程映射与
// push_constants 和 fp32 版逐位一致 / cfg.name 独立 `_fp16` 后缀）。
// 归约规则（§6）：avg 窗口求和/除法全程 float；max first-max 严格 > 比较在
// float 域进行（读入即转 float，比较序与 fp32 版一致，值经 half 舍入入 ON 容差）；
// 反向 gather 累加 sum 恒 float（dx 写端才落 half）。
// ═══════════════════════════════════════════════════════════════════════════

// 2x2 池化前向（fp16 变体）
inline const char* k_pooling_2x2_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { uint x[]; };
layout(std430, binding = 1) buffer Output { uint y[]; };

uniform int push_constant_1_0;  // in_h
uniform int push_constant_1_1;  // in_w
uniform int push_constant_1_2;  // out_c = B*C
uniform int push_constant_1_3;  // mode 0=Max 1=Avg

float load_x(int i) {
    uint w = x[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_y(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(y[wi], 0xFFFF0000u); atomicOr(y[wi], h); }
    else              { atomicAnd(y[wi], 0x0000FFFFu); atomicOr(y[wi], h << 16); }
}

void main() {
    uint total = gl_GlobalInvocationID.x;
    int h = push_constant_1_0;
    int w = push_constant_1_1;
    int oc = push_constant_1_2;
    int md = push_constant_1_3;
    int out_h = h / 2;
    int out_w = w / 2;
    if (total >= uint(oc * out_h * out_w)) return;

    int ow = int(total) % out_w;
    int t  = int(total) / out_w;
    int oh = t % out_h;
    int ic = t / out_h;

    int base = ic * (h * w) + oh * 2 * w + ow * 2;

    float v00 = load_x(base);
    float v01 = load_x(base + 1);
    float v10 = load_x(base + w);
    float v11 = load_x(base + w + 1);

    if (md == 0) {
        store_y(int(total), max(max(v00, v01), max(v10, v11)));
    } else {
        store_y(int(total), (v00 + v01 + v10 + v11) * 0.25);
    }
}
)";

// 通用池化前向（fp16 变体）
inline const char* k_pooling_general_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { uint x[]; };
layout(std430, binding = 1) buffer Output { uint y[]; };

uniform int push_constant_1_0;  // in_h
uniform int push_constant_1_1;  // in_w
uniform int push_constant_1_2;  // out_c = B*C
uniform int push_constant_1_3;  // mode 0=Max 1=Avg
uniform int push_constant_1_4;  // kernel_size K
uniform int push_constant_1_5;  // stride S
uniform int push_constant_1_6;  // padding P
uniform int push_constant_1_7;  // out_h OH
uniform int push_constant_1_8;  // out_w OW

float load_x(int i) {
    uint w = x[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_y(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(y[wi], 0xFFFF0000u); atomicOr(y[wi], h); }
    else              { atomicAnd(y[wi], 0x0000FFFFu); atomicOr(y[wi], h << 16); }
}

void main() {
    uint total = gl_GlobalInvocationID.x;

    int h      = push_constant_1_0;
    int w      = push_constant_1_1;
    int oc     = push_constant_1_2;
    int md     = push_constant_1_3;
    int ks     = push_constant_1_4;
    int st     = push_constant_1_5;
    int pd     = push_constant_1_6;
    int oh_out = push_constant_1_7;
    int ow_out = push_constant_1_8;

    if (total >= uint(oc * oh_out * ow_out)) return;

    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    int ch_base = ic * (h * w);

    if (md == 0) {
        // Max：零有效元素 ⇒ 0.0（与 CPU 对齐）；严格 > 首命中语义同 fp32 版
        float max_val = -3.4028235e+38;
        bool found = false;
        for (int kh = 0; kh < ks; kh++) {
            int in_row = oh * st - pd + kh;
            if (in_row < 0 || in_row >= h) continue;
            for (int kw = 0; kw < ks; kw++) {
                int in_col = ow * st - pd + kw;
                if (in_col < 0 || in_col >= w) continue;
                float val = load_x(ch_base + in_row * w + in_col);
                if (val > max_val) {
                    max_val = val;
                    found = true;
                }
            }
        }
        store_y(int(total), found ? max_val : 0.0f);
    } else {
        // Avg：窗口求和/除法全程 float（§6 归约规则）
        float sum = 0.0;
        int count = 0;
        for (int kh = 0; kh < ks; kh++) {
            int in_row = oh * st - pd + kh;
            if (in_row < 0 || in_row >= h) continue;
            for (int kw = 0; kw < ks; kw++) {
                int in_col = ow * st - pd + kw;
                if (in_col < 0 || in_col >= w) continue;
                sum += load_x(ch_base + in_row * w + in_col);
                count++;
            }
        }
        store_y(int(total), (count > 0) ? (sum / float(count)) : 0.0f);
    }
}
)";

// MaxPool Backward（fp16 变体，gather 式）：dy/x 读 packed，dx 原子写 packed；
// first-max 扫描与累加 sum 全程 float
inline const char* k_maxpool_backward_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOutput  { uint dy[]; };
layout(std430, binding = 1) buffer Input       { uint x[]; };
layout(std430, binding = 2) buffer FwdOutput   { uint y[]; };
layout(std430, binding = 3) buffer GradInput   { uint dx[]; };

uniform int push_constant_1_0;  // in_h
uniform int push_constant_1_1;  // in_w
uniform int push_constant_1_2;  // out_c = B*C
uniform int push_constant_1_3;  // kernel_size K
uniform int push_constant_1_4;  // stride S
uniform int push_constant_1_5;  // padding P
uniform int push_constant_1_6;  // out_h OH
uniform int push_constant_1_7;  // out_w OW

float load_dy(int i) {
    uint w = dy[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
float load_x(int i) {
    uint w = x[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dx(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dx[wi], 0xFFFF0000u); atomicOr(dx[wi], h); }
    else              { atomicAnd(dx[wi], 0x0000FFFFu); atomicOr(dx[wi], h << 16); }
}

void main() {
    uint total = gl_GlobalInvocationID.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int ks = push_constant_1_3;
    int st = push_constant_1_4;
    int pd = push_constant_1_5;
    int oh_out = push_constant_1_6;
    int ow_out = push_constant_1_7;

    if (total >= uint(oc * h * w)) return;

    int in_col = int(total) % w;
    int t  = int(total) / w;
    int in_row = t % h;
    int ic = t / h;

    int ch_base_in  = ic * (h * w);
    int ch_base_out = ic * (oh_out * ow_out);

    int oh_lo = 0;
    if (in_row + pd >= ks) {
        oh_lo = (in_row + pd - ks) / st + 1;
    }
    int oh_hi = (in_row + pd) / st;
    if (oh_hi > oh_out - 1) oh_hi = oh_out - 1;

    int ow_lo = 0;
    if (in_col + pd >= ks) {
        ow_lo = (in_col + pd - ks) / st + 1;
    }
    int ow_hi = (in_col + pd) / st;
    if (ow_hi > ow_out - 1) ow_hi = ow_out - 1;

    float sum = 0.0;
    for (int oh = oh_lo; oh <= oh_hi; oh++) {
        if (oh < 0) continue;
        for (int ow = ow_lo; ow <= ow_hi; ow++) {
            if (ow < 0) continue;
            float max_val = -3.4028235e+38;
            bool found = false;
            int best_r = -1;
            int best_c = -1;
            for (int kh = 0; kh < ks; kh++) {
                int r = oh * st - pd + kh;
                if (r < 0 || r >= h) continue;
                for (int kw = 0; kw < ks; kw++) {
                    int c = ow * st - pd + kw;
                    if (c < 0 || c >= w) continue;
                    float val = load_x(ch_base_in + r * w + c);
                    if (val > max_val) {
                        max_val = val;
                        found = true;
                        best_r = r;
                        best_c = c;
                    }
                }
            }
            if (!found) continue;
            if (best_r != in_row || best_c != in_col) continue;
            sum += load_dy(ch_base_out + oh * ow_out + ow);
        }
    }
    store_dx(int(total), sum);
}
)";

// AvgPool Backward（fp16 变体，gather 式）：dy 读 packed，dx 原子写 packed
inline const char* k_avgpool_backward_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOutput  { uint dy[]; };
layout(std430, binding = 1) buffer GradInput   { uint dx[]; };

uniform int push_constant_1_0;  // in_h
uniform int push_constant_1_1;  // in_w
uniform int push_constant_1_2;  // out_c = B*C
uniform int push_constant_1_3;  // kernel_size K
uniform int push_constant_1_4;  // stride S
uniform int push_constant_1_5;  // padding P
uniform int push_constant_1_6;  // out_h OH
uniform int push_constant_1_7;  // out_w OW

float load_dy(int i) {
    uint w = dy[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dx(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dx[wi], 0xFFFF0000u); atomicOr(dx[wi], h); }
    else              { atomicAnd(dx[wi], 0x0000FFFFu); atomicOr(dx[wi], h << 16); }
}

void main() {
    uint total = gl_GlobalInvocationID.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int ks = push_constant_1_3;
    int st = push_constant_1_4;
    int pd = push_constant_1_5;
    int oh_out = push_constant_1_6;
    int ow_out = push_constant_1_7;

    if (total >= uint(oc * h * w)) return;

    int in_col = int(total) % w;
    int t  = int(total) / w;
    int in_row = t % h;
    int ic = t / h;

    int oh_lo = 0;
    if (in_row + pd >= ks) {
        oh_lo = (in_row + pd - ks) / st + 1;
    }
    int oh_hi = (in_row + pd) / st;
    if (oh_hi > oh_out - 1) oh_hi = oh_out - 1;

    int ow_lo = 0;
    if (in_col + pd >= ks) {
        ow_lo = (in_col + pd - ks) / st + 1;
    }
    int ow_hi = (in_col + pd) / st;
    if (ow_hi > ow_out - 1) ow_hi = ow_out - 1;

    float sum = 0.0;
    for (int oh = oh_lo; oh <= oh_hi; oh++) {
        if (oh < 0) continue;
        for (int ow = ow_lo; ow <= ow_hi; ow++) {
            if (ow < 0) continue;
            int count = 0;
            for (int kh = 0; kh < ks; kh++) {
                int r = oh * st - pd + kh;
                if (r < 0 || r >= h) continue;
                for (int kw = 0; kw < ks; kw++) {
                    int c = ow * st - pd + kw;
                    if (c < 0 || c >= w) continue;
                    count++;
                }
            }
            if (count == 0) continue;
            sum += load_dy(ic * (oh_out * ow_out) + oh * ow_out + ow) / float(count);
        }
    }
    store_dx(int(total), sum);
}
)";

// ── HLSL fp16 变体（DX12 原生）──

inline const char* k_pooling_2x2_fp16_hlsl = R"(
RWStructuredBuffer<uint> xbuf : register(u0);
RWStructuredBuffer<uint> ybuf : register(u1);

cbuffer Pooling2x2Params : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // mode 0=Max 1=Avg
}

float load_x(int i) {
    uint w = xbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_y(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(ybuf[wi], 0xFFFF0000u); InterlockedOr(ybuf[wi], h); }
    else              { InterlockedAnd(ybuf[wi], 0x0000FFFFu); InterlockedOr(ybuf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;
    int h = push_constant_1_0;
    int w = push_constant_1_1;
    int oc = push_constant_1_2;
    int md = push_constant_1_3;
    int out_h = h / 2;
    int out_w = w / 2;
    if (total >= uint(oc * out_h * out_w)) return;

    int ow = int(total) % out_w;
    int t  = int(total) / out_w;
    int oh = t % out_h;
    int ic = t / out_h;

    int base = ic * (h * w) + oh * 2 * w + ow * 2;

    float v00 = load_x(base);
    float v01 = load_x(base + 1);
    float v10 = load_x(base + w);
    float v11 = load_x(base + w + 1);

    if (md == 0) {
        store_y(int(total), max(max(v00, v01), max(v10, v11)));
    } else {
        store_y(int(total), (v00 + v01 + v10 + v11) * 0.25);
    }
}
)";

inline const char* k_pooling_general_fp16_hlsl = R"(
RWStructuredBuffer<uint> xbuf : register(u0);
RWStructuredBuffer<uint> ybuf : register(u1);

cbuffer PoolingGeneralParams : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // mode 0=Max 1=Avg
    int push_constant_1_4;  // kernel_size K
    int push_constant_1_5;  // stride S
    int push_constant_1_6;  // padding P
    int push_constant_1_7;  // out_h OH
    int push_constant_1_8;  // out_w OW
    int push_constant_1_9;  // placeholder (alignment)
    int push_constant_1_10; // placeholder (alignment)
    int push_constant_1_11; // placeholder (alignment)
}

float load_x(int i) {
    uint w = xbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_y(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(ybuf[wi], 0xFFFF0000u); InterlockedOr(ybuf[wi], h); }
    else              { InterlockedAnd(ybuf[wi], 0x0000FFFFu); InterlockedOr(ybuf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;

    int h      = push_constant_1_0;
    int w      = push_constant_1_1;
    int oc     = push_constant_1_2;
    int md     = push_constant_1_3;
    int ks     = push_constant_1_4;
    int st     = push_constant_1_5;
    int pd     = push_constant_1_6;
    int oh_out = push_constant_1_7;
    int ow_out = push_constant_1_8;

    if (total >= uint(oc * oh_out * ow_out)) return;

    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    int ch_base = ic * (h * w);

    if (md == 0) {
        float max_val = -3.4028235e+38;
        bool found = false;
        for (int kh = 0; kh < ks; kh++) {
            int in_row = oh * st - pd + kh;
            if (in_row < 0 || in_row >= h) continue;
            for (int kw = 0; kw < ks; kw++) {
                int in_col = ow * st - pd + kw;
                if (in_col < 0 || in_col >= w) continue;
                float val = load_x(ch_base + in_row * w + in_col);
                if (val > max_val) {
                    max_val = val;
                    found = true;
                }
            }
        }
        store_y(int(total), found ? max_val : 0.0f);
    } else {
        float sum = 0.0;
        int count = 0;
        for (int kh = 0; kh < ks; kh++) {
            int in_row = oh * st - pd + kh;
            if (in_row < 0 || in_row >= h) continue;
            for (int kw = 0; kw < ks; kw++) {
                int in_col = ow * st - pd + kw;
                if (in_col < 0 || in_col >= w) continue;
                sum += load_x(ch_base + in_row * w + in_col);
                count++;
            }
        }
        store_y(int(total), (count > 0) ? (sum / float(count)) : 0.0f);
    }
}
)";

inline const char* k_maxpool_backward_fp16_hlsl = R"(
RWStructuredBuffer<uint> dybuf : register(u0);
RWStructuredBuffer<uint> xbuf  : register(u1);
RWStructuredBuffer<uint> ybuf  : register(u2);
RWStructuredBuffer<uint> dxbuf : register(u3);

cbuffer MaxPoolBackwardParams : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // kernel_size
    int push_constant_1_4;  // stride
    int push_constant_1_5;  // padding
    int push_constant_1_6;  // out_h
    int push_constant_1_7;  // out_w
}

float load_dy(int i) {
    uint w = dybuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_x(int i) {
    uint w = xbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_dx(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(dxbuf[wi], 0xFFFF0000u); InterlockedOr(dxbuf[wi], h); }
    else              { InterlockedAnd(dxbuf[wi], 0x0000FFFFu); InterlockedOr(dxbuf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int ks = push_constant_1_3;
    int st = push_constant_1_4;
    int pd = push_constant_1_5;
    int oh_out = push_constant_1_6;
    int ow_out = push_constant_1_7;

    if (total >= uint(oc * h * w)) return;

    int in_col = int(total) % w;
    int t  = int(total) / w;
    int in_row = t % h;
    int ic = t / h;

    int ch_base_in  = ic * (h * w);
    int ch_base_out = ic * (oh_out * ow_out);

    int oh_lo = 0;
    if (in_row + pd >= ks) {
        oh_lo = (in_row + pd - ks) / st + 1;
    }
    int oh_hi = (in_row + pd) / st;
    if (oh_hi > oh_out - 1) oh_hi = oh_out - 1;

    int ow_lo = 0;
    if (in_col + pd >= ks) {
        ow_lo = (in_col + pd - ks) / st + 1;
    }
    int ow_hi = (in_col + pd) / st;
    if (ow_hi > ow_out - 1) ow_hi = ow_out - 1;

    float sum = 0.0;
    for (int oh = oh_lo; oh <= oh_hi; oh++) {
        if (oh < 0) continue;
        for (int ow = ow_lo; ow <= ow_hi; ow++) {
            if (ow < 0) continue;
            float max_val = -3.4028235e+38;
            bool found = false;
            int best_r = -1;
            int best_c = -1;
            for (int kh = 0; kh < ks; kh++) {
                int r = oh * st - pd + kh;
                if (r < 0 || r >= h) continue;
                for (int kw = 0; kw < ks; kw++) {
                    int c = ow * st - pd + kw;
                    if (c < 0 || c >= w) continue;
                    float val = load_x(ch_base_in + r * w + c);
                    if (val > max_val) {
                        max_val = val;
                        found = true;
                        best_r = r;
                        best_c = c;
                    }
                }
            }
            if (!found) continue;
            if (best_r != in_row || best_c != in_col) continue;
            sum += load_dy(ch_base_out + oh * ow_out + ow);
        }
    }
    store_dx(int(total), sum);
}
)";

inline const char* k_avgpool_backward_fp16_hlsl = R"(
RWStructuredBuffer<uint> dybuf : register(u0);
RWStructuredBuffer<uint> dxbuf : register(u1);

cbuffer AvgPoolBackwardParams : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // kernel_size
    int push_constant_1_4;  // stride
    int push_constant_1_5;  // padding
    int push_constant_1_6;  // out_h
    int push_constant_1_7;  // out_w
}

float load_dy(int i) {
    uint w = dybuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_dx(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(dxbuf[wi], 0xFFFF0000u); InterlockedOr(dxbuf[wi], h); }
    else              { InterlockedAnd(dxbuf[wi], 0x0000FFFFu); InterlockedOr(dxbuf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int ks = push_constant_1_3;
    int st = push_constant_1_4;
    int pd = push_constant_1_5;
    int oh_out = push_constant_1_6;
    int ow_out = push_constant_1_7;

    if (total >= uint(oc * h * w)) return;

    int in_col = int(total) % w;
    int t  = int(total) / w;
    int in_row = t % h;
    int ic = t / h;

    int oh_lo = 0;
    if (in_row + pd >= ks) {
        oh_lo = (in_row + pd - ks) / st + 1;
    }
    int oh_hi = (in_row + pd) / st;
    if (oh_hi > oh_out - 1) oh_hi = oh_out - 1;

    int ow_lo = 0;
    if (in_col + pd >= ks) {
        ow_lo = (in_col + pd - ks) / st + 1;
    }
    int ow_hi = (in_col + pd) / st;
    if (ow_hi > ow_out - 1) ow_hi = ow_out - 1;

    float sum = 0.0;
    for (int oh = oh_lo; oh <= oh_hi; oh++) {
        if (oh < 0) continue;
        for (int ow = ow_lo; ow <= ow_hi; ow++) {
            if (ow < 0) continue;
            int count = 0;
            for (int kh = 0; kh < ks; kh++) {
                int r = oh * st - pd + kh;
                if (r < 0 || r >= h) continue;
                for (int kw = 0; kw < ks; kw++) {
                    int c = ow * st - pd + kw;
                    if (c < 0 || c >= w) continue;
                    count++;
                }
            }
            if (count == 0) continue;
            sum += load_dy(ic * (oh_out * ow_out) + oh * ow_out + ow) / float(count);
        }
    }
    store_dx(int(total), sum);
}
)";

} // namespace AI::neural_network::gpu::shaders
