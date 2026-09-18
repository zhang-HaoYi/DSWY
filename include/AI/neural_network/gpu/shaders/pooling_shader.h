// pooling_shader.h - 池化计算着色器（GLSL）
//
// 职责：
// - 提供 MaxPool / AvgPool 的 GPU 前向快路径
//   - k_pooling_2x2_glsl：仅 kernel=2x2、stride=2 场景
//   - k_pooling_general_glsl：支持任意 kernel_size x kernel_size，任意 stride / padding
// - 提供 MaxPool / AvgPool 的 GPU 反向快路径
//   - k_maxpool_backward_glsl：将 grad_input 散射到最大值位置
//   - k_avgpool_backward_glsl：将 grad_output 均匀分配到 kernel 窗口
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
// 线程映射：每输出元素一个全局 ID（gl_GlobalInvocationID.x = 输出展平索引）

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
// MaxPool Backward: 将 grad_output 散射到最大值位置
// ═══════════════════════════════════════════════════════════════════════════
// 对每个输出位置 (oh, ow, ic)：
//   1. 读取 forward_output 中该位置的值（即前向时的最大值）
//   2. 在 kernel 窗口内找到输入中等于该最大值的位置
//   3. 将 grad_output 通过 CAS 原子浮点加法累加到 grad_input 对应位置
//
// binding: [0]=grad_output, [1]=input(原始输入), [2]=forward_output(前向输出),
//          [3]=grad_input(uint 视图，需调用方预置为零)
// push_constants: [0]=in_h, [1]=in_w, [2]=B*C, [3]=kernel_size,
//                 [4]=stride, [5]=padding, [6]=out_h, [7]=out_w
//
// 线程映射：每输出元素一个线程（gl_GlobalInvocationID.x = 输出展平索引）
inline const char* k_maxpool_backward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOutput  { float dy[]; };
layout(std430, binding = 1) buffer Input       { float x[]; };
layout(std430, binding = 2) buffer FwdOutput   { float y[]; };
layout(std430, binding = 3) buffer GradInput   { uint dxu[]; };

// ── 浮点原子加法（核心 atomicCompSwap CAS 循环，GLSL 4.2+，无需任何扩展）──
// 为什么不用 `atomicAdd(dx[idx], float)`：该形式需要 GL_EXT_shader_atomic_float 或
// GL_NV_shader_atomic_float，而**本机实测**（AMD Radeon 610M / GL 4.6 Core，经
// `glew_manager::is_extension_supported` 在已初始化的上下文上探测）三个浮点原子扩展均不可用
// ⇒ 本核**不依赖任何浮点原子扩展**（该结论只适用于本机实测环境，不是「`atomicAdd(float)`
// 普遍不可用」——支持该扩展的驱动上它可用）；更隐蔽的是 `#extension` 声明本身不报错、
// 却在 `atomicAdd` 处报 "no matching overloaded function found" ⇒ 「写了扩展名」不等于
// 「该驱动提供 float 重载」。
// 与 HLSL 侧 AtomicAddFloat 的关系（**P3-R 精确化**，原写「语义现已同构」过宽）：
//   · 已同构的三点：同一线程映射、同一 dispatch 组数、同一 push_constants 语义；
//   · CAS 助手层面：**P3 时并不等价** —— HLSL 曾写成三参
//     `InterlockedCompareExchange(addr, new_bits, old_bits)`，而该 API 只有四参形式（返回 void）
//     ⇒ 实参序与 GLSL 相反且编译不过；**P3-R 起已改为四参
//     `(dest, compare=旧值, value=新值, out original)`，与本文助手的
//     `atomicCompSwap(mem, compare, data)` 语义一致，至此**源码语义**层面亦等价**
//     （依据：两侧参数序逐位对齐 + DX12 真机用例已从「编译失败」推进到「编译通过、进入数值对拍」；
//      ⚠️ 但**数值仍不对** —— 新登记 D5，见下方 DX12 段，勿据此认为 DX12 池化反向可用）。
// dx 缓冲按 uint 视图声明：std430 下 uint 与 float 的数组步长都是 4 字节，布局完全一致。
void AtomicAddFloat(uint idx, float val) {
    uint assumed = dxu[idx];
    uint prev;
    do {
        prev = assumed;
        assumed = atomicCompSwap(dxu[idx], prev, floatBitsToUint(uintBitsToFloat(prev) + val));
    } while (assumed != prev);
}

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
    int h  = push_constant_1_0;  // 输入高
    int w  = push_constant_1_1;  // 输入宽
    int oc = push_constant_1_2;  // B*C
    int ks = push_constant_1_3;  // kernel_size
    int st = push_constant_1_4;  // stride
    int pd = push_constant_1_5;  // padding
    int oh_out = push_constant_1_6;  // 输出高
    int ow_out = push_constant_1_7;  // 输出宽

    if (total >= uint(oc * oh_out * ow_out)) return;

    // 输出展平索引 → (外层 ic, 行 oh, 列 ow)
    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    uint ch_base_in  = uint(ic) * uint(h * w);       // 输入通道基址
    uint ch_base_out = uint(ic) * uint(oh_out * ow_out);  // 输出通道基址

    uint out_idx = ch_base_out + uint(oh) * uint(ow_out) + uint(ow);

    float grad_val = dy[out_idx];
    float max_val  = y[out_idx];  // 前向输出 = 该窗口的最大值

    // 在 kernel 窗口内查找输入中与 max_val 相等的位置
    for (int kh = 0; kh < ks; kh++) {
        int in_row = oh * st - pd + kh;
        if (in_row < 0 || in_row >= h) continue;
        for (int kw = 0; kw < ks; kw++) {
            int in_col = ow * st - pd + kw;
            if (in_col < 0 || in_col >= w) continue;
            uint in_idx = ch_base_in + uint(in_row) * uint(w) + uint(in_col);
            if (x[in_idx] == max_val) {
                AtomicAddFloat(in_idx, grad_val);
                return;  // 散射到第一个匹配位置后退出
            }
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// AvgPool Backward: 将 grad_output 均匀分配到 kernel 窗口
// ═══════════════════════════════════════════════════════════════════════════
// 对每个输出位置 (oh, ow, ic)：
//   1. 统计 kernel 窗口内有效（不越界）输入位置个数 count
//   2. 将 grad_output / count 通过 CAS 原子浮点加法累加到每个有效输入位置
//
// binding: [0]=grad_output, [1]=grad_input(uint 视图，需调用方预置为零)
// push_constants: [0]=in_h, [1]=in_w, [2]=B*C, [3]=kernel_size,
//                 [4]=stride, [5]=padding, [6]=out_h, [7]=out_w
//
// 线程映射：每输出元素一个线程（gl_GlobalInvocationID.x = 输出展平索引）
inline const char* k_avgpool_backward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOutput  { float dy[]; };
layout(std430, binding = 1) buffer GradInput   { uint dxu[]; };

// ── 浮点原子加法（CAS 循环；理由与 k_maxpool_backward_glsl 中的同名助手完全一致）──
// 本机实测不提供任何浮点原子扩展 ⇒ 只能走核心 atomicCompSwap
//（该结论**限定于本机实测环境**，非普遍结论）；与 HLSL 侧 AtomicAddFloat 的关系见
// `k_maxpool_backward_glsl` 上方「P3-R 精确化」段：三点同构 + **P3-R 起助手层面亦等价**。
void AtomicAddFloat(uint idx, float val) {
    uint assumed = dxu[idx];
    uint prev;
    do {
        prev = assumed;
        assumed = atomicCompSwap(dxu[idx], prev, floatBitsToUint(uintBitsToFloat(prev) + val));
    } while (assumed != prev);
}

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
    int h  = push_constant_1_0;  // 输入高
    int w  = push_constant_1_1;  // 输入宽
    int oc = push_constant_1_2;  // B*C
    int ks = push_constant_1_3;  // kernel_size
    int st = push_constant_1_4;  // stride
    int pd = push_constant_1_5;  // padding
    int oh_out = push_constant_1_6;  // 输出高
    int ow_out = push_constant_1_7;  // 输出宽

    if (total >= uint(oc * oh_out * ow_out)) return;

    // 输出展平索引 → (外层 ic, 行 oh, 列 ow)
    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    uint ch_base = uint(ic) * uint(h * w);
    uint out_idx = uint(ic) * uint(oh_out * ow_out) + uint(oh) * uint(ow_out) + uint(ow);

    float grad_val = dy[out_idx];

    // 第一遍：统计 kernel 窗口内有效位置个数
    int count = 0;
    for (int kh = 0; kh < ks; kh++) {
        int in_row = oh * st - pd + kh;
        if (in_row < 0 || in_row >= h) continue;
        for (int kw = 0; kw < ks; kw++) {
            int in_col = ow * st - pd + kw;
            if (in_col < 0 || in_col >= w) continue;
            count++;
        }
    }

    if (count == 0) return;

    // 第二遍：将 grad_output / count 均匀分配到每个有效位置
    float share = grad_val / float(count);
    for (int kh = 0; kh < ks; kh++) {
        int in_row = oh * st - pd + kh;
        if (in_row < 0 || in_row >= h) continue;
        for (int kw = 0; kw < ks; kw++) {
            int in_col = ow * st - pd + kw;
            if (in_col < 0 || in_col >= w) continue;
            AtomicAddFloat(ch_base + uint(in_row) * uint(w) + uint(in_col), share);
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// DX12 原子浮点加法：CAS 循环 + InterlockedCompareExchange
// HLSL 不支持 atomicAdd(float)，通过整型视图的 InterlockedCompareExchange 实现
// ═══════════════════════════════════════════════════════════════════════════
// （此辅助函数内联于每个需要原子浮点加法的 HLSL shader 中）
// 注：GLSL 侧自 P3 起同样改用 CAS 循环（核心 `atomicCompSwap`）——原 `atomicAdd(float)` +
// `#extension GL_EXT_shader_atomic_float` 在本机实测驱动编译失败；`#extension` 声明不报错、
// 只在 `atomicAdd` 处报重载缺失（`glew_manager::is_extension_supported` 三个浮点原子扩展均为 no）。
// ⚠️ **P3-R 精确化（旧表述「两侧语义现已同构」过宽，分两步收窄）**：
//   ① P3 时只有**线程映射 / dispatch 组数 / push_constants** 三点同构；**CAS 助手层面不等价** ——
//      HLSL 写的是三参 `InterlockedCompareExchange(addr, new_bits, old_bits)`，该 API **只有四参形式**
//      （`dest, compare_value, value, out original_value`，返回 void）⇒ `error X3013: no matching
//      3 parameter intrinsic method`（任何编译器/驱动上都不成立，与「装的是 DXC 还是 D3DCompile」无关）。
//   ② P3-R 起两个助手均改为四参 `(dest, compare=旧值, value=新值, out 原值)`，参数序与 GLSL
//      `atomicCompSwap(mem, compare, data)` 逐位对齐 ⇒ **助手层面（源码语义）至此等价**。
//   ③ **但 DX12 侧的运行结果仍不可用（P3-R 新登记 D5，本轮未修）**：真机 RTX 5060 上**编译通过但数值错** ——
//      字节寻址 `idx*4` 时 DX12 用例 `max_diff = 0.993`(MaxPool) / `0.110778`(AvgPool)；
//      改成元素寻址 `idx` 时 1.98 / 0.796（更差）。载重证据 = `gpu_maxabs` **恰为 2 倍**
//      （`1.986 = 2 × 0.993`、`0.221556 = 2 × 0.110778`）+ AvgPool 反向 `324/324` 元素**全非零差异**
//      且 `first_mismatch = 0`；**不是**「`n_gpu == 2 × n_cpu` 占满 `144/144`」这类**带 epsilon 的
//      非互斥分类桶**计数（`0 ≈ 2×0` 会把 108 个零元素计入「2×」桶，且 GL **通过态**行也打印同一个 `108`）。
//      **【P3 勘误轮 2026-09-18 · Important-2】根因 = 未定**（取证轮的受控探针把原推断**削去/打断**）：
//      已**排除/削弱** ① 值路径损坏（**同一 UAV 视图**下 `Load/Store` 往返**正确**）、
//      ② 重复派发 / 线程体重复执行（每线程恰一次 `InterlockedAdd`，回读得 `asfloat(1)`）；
//      **未判别** CAS intrinsic 在本仓 **UAV 描述符**下的行为。
//      ⚠️ **不得**再写「raw/字节地址视图 × 结构化描述符不匹配**就是**根因」—— `D3DCompile`/`cs_5_1` 下
//      typed `RWStructuredBuffer<*>` 家族**没有** `InterlockedCompareExchange`（离线实测
//      `X3088: ... does not have method`）**仍是候选之一**，且本仓 DX12 的 `storage_buffer` UAV 一律按
//      **结构化**创建（`dx12_descriptor_set.h:379-381`：`NumElements = size/4`、
//      `StructureByteStride = sizeof(float)`）；但「把 `StructureByteStride` 改成 0」的隔离实验改的是
//      **全局**描述符创建 ⇒ 让**所有**结构化核同时失效（GL/DX12 全线红）、**无法干净归因**。
//      ⚠️ 也**不得**把缺陷写成「**专属 `InterlockedCompareExchange` 用法**」—— 源码 CAS 循环逐行复核为
//      **教科书式正确**、指不出任何错误写法 ⇒ 只能表述为「**缺陷定位于 CAS 原子路径**」。
//      **【P3 勘误轮 2026-09-18 · Important-1】原句「修复方向在 RHI 侧（给该缓冲提供
//      `StructureByteStride == 0` 的 raw UAV 视图），**不在 shader 文本内**」已被证伪**：取证轮做了受控的
//      **shader-only** 变更（CAS 循环 → 普通 `Load/Store` 读改写，**RHI 一行未改**）⇒ 同一几何下 DX12
//      两条用例 `max_diff = 0 / 7.45e-09`、`20 tests ran / 20 PASSED`。⇒ shader 文本内**存在**能给出正确
//      数值的写法；**但**该证据取自**零写竞争**几何（`stride == kernel`：`36 线程 × 1 元/线程 = 36` 与
//      `36 × 9 = 324` 两个用例都是**每个输入只被写一次**）⇒ **不能**据此认为一般重叠窗口也适用；
//      RHI 侧的 raw 描述符是**充分但非必要条件**；一般重叠窗口下是否存在**正确且原子**的 shader 写法
//      **尚未验证**。
//      ⇒ **不得**把本节的四参修正读成「DX12 池化反向已可用」。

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
// MaxPool Backward HLSL（DX12 原生，CAS 循环原子浮点加法）
// binding: u0=grad_output, u1=input(原始输入), u2=forward_output(前向输出),
//          u3=grad_input（**raw/字节地址视图**：`RWByteAddressBuffer`，
//             需调用方预置为零；⚠️ 见本节末尾 D5 —— 本仓 DX12 描述符约定与该视图不兼容）
// push_constants: [0]=in_h,[1]=in_w,[2]=B*C,[3]=kernel_size,
//                 [4]=stride,[5]=padding,[6]=out_h,[7]=out_w
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_maxpool_backward_hlsl = R"(
RWStructuredBuffer<float> dybuf : register(u0);
RWStructuredBuffer<float> xbuf  : register(u1);
RWStructuredBuffer<float> ybuf  : register(u2);
RWByteAddressBuffer       dx_raw: register(u3);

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

// CAS 循环：语义与 GLSL `k_maxpool_backward_glsl` 的 `AtomicAddFloat`（`atomicCompSwap`）对齐 ——
// compare = **预期旧值**、value = **新值**、out = 交换前的旧值；成功（orig == 预期）即退出，
// 否则用返回的旧值刷新重试。
// 【P3-R / C 修复】原写法 `orig = dx_raw.InterlockedCompareExchange(addr, new_bits, old_bits)`
// 有三重错：① 该 API **没有**三参返回式重载（`error X3013: no matching 3 parameter intrinsic
// method`，任何编译器/驱动上都不成立，与装的是 DXC 还是本仓实际使用的 `D3DCompile`/`cs_5_1` 无关）；
// ② 即便存在，实参序 `(dest, compare, value)` 也被写成了 `(addr, new, old)`，与 GLSL **相反**；
// ③ 唯一的候选重载是四参形式 `RWByteAddressBuffer<uint>.InterlockedCompareExchange(uint, uint,
// uint, out uint original)` ⇒ 必须用 `out` 回传原值。
void AtomicAddFloat(uint idx, float val) {
    uint addr = idx * 4u;                  // raw 视图按**字节**寻址（见 D5：该单位与描述符约定冲突）
    uint old_bits = dx_raw.Load(addr);
    uint new_bits;
    uint orig;
    [allow_uav_condition]
    do {
        // asuint 而非 asint：与 GLSL 的 `floatBitsToUint` 是同一次位重解释（asint 需再经
        // int→uint 转换才到位，同宽等价但语义绕）。`old_bits` 与 GLSL 一样只接一次 Load。
        new_bits = asuint(asfloat(old_bits) + val);
        dx_raw.InterlockedCompareExchange(addr, old_bits, new_bits, orig);
        if (orig == old_bits) return;
        old_bits = orig;
    } while (true);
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

    if (total >= uint(oc * oh_out * ow_out)) return;

    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    uint ch_base_in  = uint(ic) * uint(h * w);
    uint ch_base_out = uint(ic) * uint(oh_out * ow_out);
    uint out_idx = ch_base_out + uint(oh) * uint(ow_out) + uint(ow);

    float grad_val = dybuf[out_idx];
    float max_val  = ybuf[out_idx];

    for (int kh = 0; kh < ks; kh++) {
        int in_row = oh * st - pd + kh;
        if (in_row < 0 || in_row >= h) continue;
        for (int kw = 0; kw < ks; kw++) {
            int in_col = ow * st - pd + kw;
            if (in_col < 0 || in_col >= w) continue;
            uint in_idx = ch_base_in + uint(in_row) * uint(w) + uint(in_col);
            if (xbuf[in_idx] == max_val) {
                AtomicAddFloat(in_idx, grad_val);
                return;
            }
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// AvgPool Backward HLSL（DX12 原生，CAS 循环原子浮点加法）
// binding: u0=grad_output, u1=grad_input（**raw/字节地址视图** `RWByteAddressBuffer`，需调用方预置为零）
// push_constants: [0]=in_h,[1]=in_w,[2]=B*C,[3]=kernel_size,
//                 [4]=stride,[5]=padding,[6]=out_h,[7]=out_w
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_avgpool_backward_hlsl = R"(
RWStructuredBuffer<float> dybuf  : register(u0);
RWByteAddressBuffer       dx_raw : register(u1);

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

// 与 `k_maxpool_backward_hlsl` 的助手逐位一致 —— 四参 CAS 的理由/参数序/寻址单位见该处说明。
void AtomicAddFloat(uint idx, float val) {
    uint addr = idx * 4u;
    uint old_bits = dx_raw.Load(addr);
    uint new_bits;
    uint orig;
    [allow_uav_condition]
    do {
        new_bits = asuint(asfloat(old_bits) + val);
        dx_raw.InterlockedCompareExchange(addr, old_bits, new_bits, orig);
        if (orig == old_bits) return;
        old_bits = orig;
    } while (true);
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

    if (total >= uint(oc * oh_out * ow_out)) return;

    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    uint ch_base = uint(ic) * uint(h * w);
    uint out_idx = uint(ic) * uint(oh_out * ow_out) + uint(oh) * uint(ow_out) + uint(ow);

    float grad_val = dybuf[out_idx];

    int count = 0;
    for (int kh = 0; kh < ks; kh++) {
        int in_row = oh * st - pd + kh;
        if (in_row < 0 || in_row >= h) continue;
        for (int kw = 0; kw < ks; kw++) {
            int in_col = ow * st - pd + kw;
            if (in_col < 0 || in_col >= w) continue;
            count++;
        }
    }

    if (count == 0) return;

    float share = grad_val / float(count);
    for (int kh = 0; kh < ks; kh++) {
        int in_row = oh * st - pd + kh;
        if (in_row < 0 || in_row >= h) continue;
        for (int kw = 0; kw < ks; kw++) {
            int in_col = ow * st - pd + kw;
            if (in_col < 0 || in_col >= w) continue;
            AtomicAddFloat(ch_base + uint(in_row) * uint(w) + uint(in_col), share);
        }
    }
}
)";

} // namespace AI::neural_network::gpu::shaders
