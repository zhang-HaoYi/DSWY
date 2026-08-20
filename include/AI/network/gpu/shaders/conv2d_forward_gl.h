#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Forward — im2col + GEMM 融合 compute shader（无BN+激活）
// ═══════════════════════════════════════════════════════════════════════════
//
// binding: [0]=weight(OC,IC,K,K), [1]=input(N,IC,IH,IW), [2]=bias(OC), [3]=output(N,OC,OH,OW)
// push_constants: [0]=OC, [1]=IC, [2]=K, [3]=OH, [4]=OW, [5]=IH, [6]=IW, [7]=S, [8]=P, [12]=N(batch)
// 【约束】uniform必须命名为push_constant_1_N，全部为int类型

inline const char* CONV2D_FORWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Weight { float W[]; };
layout(std430, binding = 1) buffer Input { float X[]; };
layout(std430, binding = 2) buffer Bias { float b[]; };
layout(std430, binding = 3) buffer Output { float Y[]; };

uniform int push_constant_1_0;  // OC
uniform int push_constant_1_1;  // IC
uniform int push_constant_1_2;  // K (kernel size)
uniform int push_constant_1_3;  // OH (output height)
uniform int push_constant_1_4;  // OW (output width)
uniform int push_constant_1_5;  // IH (input height)
uniform int push_constant_1_6;  // IW (input width)
uniform int push_constant_1_7;  // S (stride)
uniform int push_constant_1_8;  // P (padding)
uniform int push_constant_1_12; // N (batch size)

void main() {
    int ox = int(gl_GlobalInvocationID.x);  // [0, OW)
    int oy = int(gl_GlobalInvocationID.y);  // [0, OH)
    int plane = int(gl_GlobalInvocationID.z);  // [0, N*OC)
    int N = push_constant_1_12;

    int OC = push_constant_1_0;
    int IC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int IH = push_constant_1_5;
    int IW = push_constant_1_6;
    int S  = push_constant_1_7;
    int P  = push_constant_1_8;

    int bidx = plane / OC;  // batch 索引
    int oc = plane % OC;  // 输出通道索引

    if (ox >= OW || oy >= OH || bidx >= N) return;

    float sum = b[oc];  // bias

    for (int ic = 0; ic < IC; ic++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int in_y = oy * S + ky - P;
                int in_x = ox * S + kx - P;
                if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                    float input_val = X[((bidx * IC + ic) * IH + in_y) * IW + in_x];
                    float weight_val = W[((oc * IC + ic) * K + ky) * K + kx];
                    sum += input_val * weight_val;
                }
            }
        }
    }

    Y[((bidx * OC + oc) * OH + oy) * OW + ox] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Forward Fused — im2col + GEMM + BN + Activation 融合 compute shader
// ═══════════════════════════════════════════════════════════════════════════
//
// 融合 BN + Activation 到 CONV forward，消除中间数据传输：
//   1. GEMM: y = W * X + bias
//   2. BN: y = gamma * (y - mean) / sqrt(var + eps) + beta
//   3. Activation: output = activate(y)
//
// binding: [0]=weight(OC,IC,K,K), [1]=input(N,IC,IH,IW), [2]=bias(OC),
//          [3]=output(N,OC,OH,OW), [4]=gamma(OC), [5]=beta(OC),
//          [6]=mean(OC), [7]=var(OC)
//          —— [6]/[7] 为归一化统计量：训练模式绑定 batch stats
//             （BATCH_STATS_FORWARD_GL 产物，语义即 batch mean/var），
//             推理模式绑定 running stats。
// push_constants: [0]=OC, [1]=IC, [2]=K, [3]=OH, [4]=OW, [5]=IH, [6]=IW,
//                 [7]=S, [8]=P, [9]=use_bn(0/1), [10]=act_type(0=ReLU,1=LeakyReLU,2=SiLU,3=Sigmoid),
//                 [11]=epsilon(float bits as uint32), [12]=N(batch)

inline const char* CONV2D_FORWARD_FUSED_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Weight { float W[]; };
layout(std430, binding = 1) buffer Input { float X[]; };
layout(std430, binding = 2) buffer Bias { float b[]; };
layout(std430, binding = 3) buffer Output { float Y[]; };
layout(std430, binding = 4) buffer Gamma { float gamma[]; };
layout(std430, binding = 5) buffer Beta { float beta[]; };
layout(std430, binding = 6) buffer RunningMean { float run_mean[]; };
layout(std430, binding = 7) buffer RunningVar { float run_var[]; };

uniform int push_constant_1_0;   // OC
uniform int push_constant_1_1;   // IC
uniform int push_constant_1_2;   // K
uniform int push_constant_1_3;   // OH
uniform int push_constant_1_4;   // OW
uniform int push_constant_1_5;   // IH
uniform int push_constant_1_6;   // IW
uniform int push_constant_1_7;   // S
uniform int push_constant_1_8;   // P
uniform int push_constant_1_9;   // use_bn (0/1)
uniform int push_constant_1_10;  // act_type，与 CPU activate_type 枚举一致：0=ReLU,1=Sigmoid,2=Tanh,3=LeakyReLU,5=SiLU
uniform int push_constant_1_11;  // epsilon (float 的 uint32 位表示)
uniform int push_constant_1_12;  // N (batch size)

float activate(float x, int act) {
    if (act == 0) {
        // ReLU6：与 CPU activate.h:22 一致
        return clamp(x, 0.0, 6.0);
    } else if (act == 1) {
        // Sigmoid
        return 1.0 / (1.0 + exp(-x));
    } else if (act == 2) {
        // Tanh
        return tanh(x);
    } else if (act == 3) {
        // LeakyReLU
        return x > 0.0 ? x : 0.01 * x;
    } else if (act == 5) {
        // SiLU/Swish: x * sigmoid(x)
        float s = 1.0 / (1.0 + exp(-x));
        return x * s;
    } else {
        return x;
    }
}

void main() {
    int ox = int(gl_GlobalInvocationID.x);
    int oy = int(gl_GlobalInvocationID.y);
    int plane = int(gl_GlobalInvocationID.z);
    int N = push_constant_1_12;

    int OC = push_constant_1_0;
    int IC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int IH = push_constant_1_5;
    int IW = push_constant_1_6;
    int S  = push_constant_1_7;
    int P  = push_constant_1_8;
    int use_bn = push_constant_1_9;
    int act    = push_constant_1_10;

    int bidx = plane / OC;  // batch 索引
    int oc = plane % OC;  // 输出通道索引

    if (ox >= OW || oy >= OH || bidx >= N) return;

    // 1. GEMM: y = W * X + bias
    float sum = b[oc];
    for (int ic = 0; ic < IC; ic++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int in_y = oy * S + ky - P;
                int in_x = ox * S + kx - P;
                if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                    float input_val = X[((bidx * IC + ic) * IH + in_y) * IW + in_x];
                    float weight_val = W[((oc * IC + ic) * K + ky) * K + kx];
                    sum += input_val * weight_val;
                }
            }
        }
    }

    // 2. Batch Normalization（如果启用）
    // m/v 为归一化统计量：训练模式 = batch mean/var（batch_stats_forward 产物），
    //                     推理模式 = running mean/var
    if (use_bn != 0) {
        float eps = intBitsToFloat(push_constant_1_11);
        float m = run_mean[oc];
        float v = run_var[oc];
        float g = gamma[oc];
        float bt = beta[oc];
        sum = g * (sum - m) / sqrt(v + eps) + bt;
    }

    // 3. Activation
    sum = activate(sum, push_constant_1_10);

    Y[((bidx * OC + oc) * OH + oy) * OW + ox] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Forward Fused Dual Output — GEMM + BN + Activation，同时输出pre-BN GEMM结果
// ═══════════════════════════════════════════════════════════════════════════
//
// 与 CONV2D_FORWARD_FUSED_GL 相同，但额外输出pre-BN GEMM结果供backward使用
//
// binding: [0]=weight, [1]=input(N,IC,IH,IW), [2]=bias, [3]=output(N,OC,OH,OW), [4]=gemm_output(N,OC,OH,OW),
//          [5]=gamma, [6]=beta, [7]=mean(OC), [8]=var(OC)
//          —— [7]/[8] 为归一化统计量：训练模式绑定 batch stats
//             （BATCH_STATS_FORWARD_GL 产物，语义即 batch mean/var），
//             推理模式绑定 running stats。
// push_constants: 同CONV2D_FORWARD_FUSED_GL + [12]=N(batch) + [13]=z_offset [14]=z_count
//   z_offset/z_count：plan_tiles 分块后，当前 tile 处理的 [z_offset, z_offset+z_count) plane 范围。
//   大 batch+大图时 z=batch*OC 直接 dispatch 超 TDR，按 plan_tiles 分块后每块 z_count ≤ max_z_per_tile，
//   保证 OH*OW*z_count ≤ 16M 元素。
// 【约束】uniform必须命名为push_constant_1_N，全部为int类型

inline const char* CONV2D_FORWARD_FUSED_DUAL_OUTPUT_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Weight { float W[]; };
layout(std430, binding = 1) buffer Input { float X[]; };
layout(std430, binding = 2) buffer Bias { float b[]; };
layout(std430, binding = 3) buffer Output { float Y[]; };
layout(std430, binding = 4) buffer GemmOutput { float G[]; };
layout(std430, binding = 5) buffer Gamma { float gamma[]; };
layout(std430, binding = 6) buffer Beta { float beta[]; };
layout(std430, binding = 7) buffer RunningMean { float run_mean[]; };
layout(std430, binding = 8) buffer RunningVar { float run_var[]; };

uniform int push_constant_1_0;   // OC
uniform int push_constant_1_1;   // IC
uniform int push_constant_1_2;   // K
uniform int push_constant_1_3;   // OH
uniform int push_constant_1_4;   // OW
uniform int push_constant_1_5;   // IH
uniform int push_constant_1_6;   // IW
uniform int push_constant_1_7;   // S
uniform int push_constant_1_8;   // P
uniform int push_constant_1_9;   // use_bn (0/1)
uniform int push_constant_1_10;  // act_type
uniform int push_constant_1_11;  // epsilon bits
uniform int push_constant_1_12;  // N (batch size)
uniform int push_constant_1_13;  // z_offset（plan_tiles 分块起始偏移，plane 全局索引）
uniform int push_constant_1_14;  // z_count（plan_tiles 分块大小，plane 数量）

float activate(float x, int act) {
    if (act == 0) return clamp(x, 0.0, 6.0);           // ReLU6
    else if (act == 1) return 1.0 / (1.0 + exp(-x));   // Sigmoid
    else if (act == 2) return tanh(x);                  // Tanh
    else if (act == 3) return x > 0.0 ? x : 0.01 * x;  // LeakyReLU
    else if (act == 5) { float s = 1.0 / (1.0 + exp(-x)); return x * s; } // SiLU
    else return x;
}

void main() {
    int ox = int(gl_GlobalInvocationID.x);
    int oy = int(gl_GlobalInvocationID.y);
    int plane_local = int(gl_GlobalInvocationID.z);  // [0, z_count)
    int plane = push_constant_1_13 + plane_local;    // 全局 plane 索引
    int N = push_constant_1_12;

    int OC = push_constant_1_0;
    int IC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int IH = push_constant_1_5;
    int IW = push_constant_1_6;
    int S  = push_constant_1_7;
    int P  = push_constant_1_8;

    int bidx = plane / OC;  // batch 索引
    int oc = plane % OC;  // 输出通道索引

    if (ox >= OW || oy >= OH || bidx >= N || plane_local >= push_constant_1_14) return;

    int use_bn = push_constant_1_9;

    // 1. GEMM: y = W * X + bias
    float sum = b[oc];
    for (int ic = 0; ic < IC; ic++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int in_y = oy * S + ky - P;
                int in_x = ox * S + kx - P;
                if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                    float input_val = X[((bidx * IC + ic) * IH + in_y) * IW + in_x];
                    float weight_val = W[((oc * IC + ic) * K + ky) * K + kx];
                    sum += input_val * weight_val;
                }
            }
        }
    }

    // 输出pre-BN GEMM结果（供backward使用）
    int out_idx = ((bidx * OC + oc) * OH + oy) * OW + ox;
    G[out_idx] = sum;

    // 2. Batch Normalization（如果启用）
    // m/v 为归一化统计量：训练模式 = batch mean/var（batch_stats_forward 产物），
    //                     推理模式 = running mean/var
    if (use_bn != 0) {
        float eps = intBitsToFloat(push_constant_1_11);
        float m = run_mean[oc];
        float v = run_var[oc];
        float g = gamma[oc];
        float bt = beta[oc];
        sum = g * (sum - m) / sqrt(v + eps) + bt;
    }

    // 3. Activation
    sum = activate(sum, push_constant_1_10);

    Y[out_idx] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d GEMM Only Dual Output — 仅 GEMM，输出 pre-BN 结果供 batch_stats 使用
// ═══════════════════════════════════════════════════════════════════════════
//
// 训练模式2-pass优化的第1步：跳过 BN+Activation（batch stats 尚未计算），
// 仅执行 GEMM = W * X + bias，输出到 gemm_buf 供后续 batch_stats_forward 使用。
//
// binding: [0]=weight(OC,IC,K,K), [1]=input(N,IC,IH,IW), [2]=bias(OC), [3]=gemm_output(N,OC,OH,OW)
// push_constants: [0]=OC, [1]=IC, [2]=K, [3]=OH, [4]=OW, [5]=IH, [6]=IW,
//                 [7]=S, [8]=P, [12]=N(batch), [13]=z_offset, [14]=z_count
// 【约束】uniform必须命名为push_constant_1_N，全部为int类型

inline const char* CONV2D_GEMM_ONLY_DUAL_OUTPUT_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Weight { float W[]; };
layout(std430, binding = 1) buffer Input { float X[]; };
layout(std430, binding = 2) buffer Bias { float b[]; };
layout(std430, binding = 3) buffer GemmOutput { float G[]; };

uniform int push_constant_1_0;   // OC
uniform int push_constant_1_1;   // IC
uniform int push_constant_1_2;   // K
uniform int push_constant_1_3;   // OH
uniform int push_constant_1_4;   // OW
uniform int push_constant_1_5;   // IH
uniform int push_constant_1_6;   // IW
uniform int push_constant_1_7;   // S
uniform int push_constant_1_8;   // P
uniform int push_constant_1_12;  // N (batch size)
uniform int push_constant_1_13;  // z_offset
uniform int push_constant_1_14;  // z_count

void main() {
    int ox = int(gl_GlobalInvocationID.x);
    int oy = int(gl_GlobalInvocationID.y);
    int plane_local = int(gl_GlobalInvocationID.z);
    int plane = push_constant_1_13 + plane_local;
    int N = push_constant_1_12;

    int OC = push_constant_1_0;
    int IC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int IH = push_constant_1_5;
    int IW = push_constant_1_6;
    int S  = push_constant_1_7;
    int P  = push_constant_1_8;

    int bidx = plane / OC;
    int oc = plane % OC;

    if (ox >= OW || oy >= OH || bidx >= N || plane_local >= push_constant_1_14) return;

    float sum = b[oc];
    for (int ic = 0; ic < IC; ic++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int in_y = oy * S + ky - P;
                int in_x = ox * S + kx - P;
                if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                    float input_val = X[((bidx * IC + ic) * IH + in_y) * IW + in_x];
                    float weight_val = W[((oc * IC + ic) * K + ky) * K + kx];
                    sum += input_val * weight_val;
                }
            }
        }
    }

    G[((bidx * OC + oc) * OH + oy) * OW + ox] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// BN + Activation + BN Output 融合 — 2-pass 优化的第2步
// ═══════════════════════════════════════════════════════════════════════════
//
// 读取 gemm_buf（pre-BN GEMM 结果），一步完成：
//   1. normalized = (gemm - mean) / sqrt(var + eps)
//   2. bn_output = gamma * normalized + beta（供 backward 的 activation 链）
//   3. output = activate(bn_output)（最终输出）
//
// 合并原 pass3（BN+Act）和 pass4（bn_output 重建），消除一次全尺寸 dispatch。
//
// binding: [0]=gemm_input(N,OC,OH,OW), [1]=gamma(OC), [2]=beta(OC),
//          [3]=mean(OC), [4]=var(OC), [5]=output(N,OC,OH,OW), [6]=bn_output(N,OC,OH,OW)
// push_constants: [0]=OC, [1]=OH, [2]=OW, [3]=use_bn(0/1), [4]=act_type,
//                 [5]=epsilon_bits, [6]=N(batch), [7]=z_offset, [8]=z_count
// 【约束】uniform必须命名为push_constant_1_N，全部为int类型

inline const char* CONV2D_BN_ACT_FUSED_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer GemmInput { float G[]; };
layout(std430, binding = 1) buffer Gamma { float gamma[]; };
layout(std430, binding = 2) buffer Beta { float beta[]; };
layout(std430, binding = 3) buffer Mean { float mean[]; };
layout(std430, binding = 4) buffer Var { float var[]; };
layout(std430, binding = 5) buffer Output { float Y[]; };
layout(std430, binding = 6) buffer BnOutput { float BN[]; };

uniform int push_constant_1_0;   // OC
uniform int push_constant_1_1;   // OH
uniform int push_constant_1_2;   // OW
uniform int push_constant_1_3;   // use_bn (0/1)
uniform int push_constant_1_4;   // act_type
uniform int push_constant_1_5;   // epsilon bits
uniform int push_constant_1_6;   // N (batch size)
uniform int push_constant_1_7;   // z_offset
uniform int push_constant_1_8;   // z_count

float activate(float x, int act) {
    if (act == 0) return clamp(x, 0.0, 6.0);
    else if (act == 1) return 1.0 / (1.0 + exp(-x));
    else if (act == 2) return tanh(x);
    else if (act == 3) return x > 0.0 ? x : 0.01 * x;
    else if (act == 5) { float s = 1.0 / (1.0 + exp(-x)); return x * s; }
    else return x;
}

void main() {
    int ox = int(gl_GlobalInvocationID.x);
    int oy = int(gl_GlobalInvocationID.y);
    int plane_local = int(gl_GlobalInvocationID.z);
    int plane = push_constant_1_7 + plane_local;
    int N = push_constant_1_6;

    int OC = push_constant_1_0;
    int OH = push_constant_1_1;
    int OW = push_constant_1_2;

    int bidx = plane / OC;
    int oc = plane % OC;

    if (ox >= OW || oy >= OH || bidx >= N || plane_local >= push_constant_1_8) return;

    int idx = ((bidx * OC + oc) * OH + oy) * OW + ox;
    float gemm_val = G[idx];

    // 1. Batch Normalization
    float bn_out;
    if (push_constant_1_3 != 0) {
        float eps = intBitsToFloat(push_constant_1_5);
        float m = mean[oc];
        float v = var[oc];
        float g = gamma[oc];
        float bt = beta[oc];
        float normalized = (gemm_val - m) / sqrt(v + eps);
        bn_out = g * normalized + bt;
    } else {
        bn_out = gemm_val;
    }

    // 2. 输出 bn_output（供 backward 的 activation 链使用）
    BN[idx] = bn_out;

    // 3. Activation
    Y[idx] = activate(bn_out, push_constant_1_4);
}
)";

} // namespace AI::network::gpu::shaders
