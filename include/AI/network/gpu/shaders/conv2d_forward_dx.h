#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Forward — im2col + GEMM 融合 compute shader（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 conv2d_forward_gl.h 的 CONV2D_FORWARD_GL 语义一一对应。
//
// binding: [0]=weight(OC,IC,K,K), [1]=input(N,IC,IH,IW), [2]=bias(OC), [3]=output(N,OC,OH,OW)
// push_constants（cbuffer，16 字节对齐）:
//   [0]=OC, [1]=IC, [2]=K, [3]=OH, [4]=OW, [5]=IH, [6]=IW, [7]=S, [8]=P,
//   [9]/[10]/[11]=GL 跳号保留字段（push_constant_1_9/10/11 未使用，占位）
//   [12]=N(batch)
//   实际 13 个字段，补 3 个 padding 到 16（4 的倍数）
//
// 【HLSL 约束】见 shader_registry.h 头部：RWStructuredBuffer register(uN)、
// cbuffer register(b0)、SV_DispatchThreadID、asfloat 位转换。

inline const char* CONV2D_FORWARD_DX = R"(
RWStructuredBuffer<float> W : register(u0);
RWStructuredBuffer<float> X : register(u1);
RWStructuredBuffer<float> b : register(u2);
RWStructuredBuffer<float> Y : register(u3);

cbuffer Conv2dParams : register(b0) {
    int OC;
    int IC;
    int K;
    int OH;
    int OW;
    int IH;
    int IW;
    int S;
    int P;
    int pc9;     // GL push_constant_1_9 跳号保留
    int pc10;    // GL push_constant_1_10 跳号保留
    int pc11;    // GL push_constant_1_11 跳号保留
    int N;       // batch size
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int ox = int(tid.x);      // [0, OW)
    int oy = int(tid.y);      // [0, OH)
    int plane = int(tid.z);   // [0, N*OC)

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
// Conv2d Forward Fused — im2col + GEMM + BN + Activation 融合 compute shader（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 conv2d_forward_gl.h 的 CONV2D_FORWARD_FUSED_GL 语义一一对应。
//
// binding: [0]=weight(OC,IC,K,K), [1]=input(N,IC,IH,IW), [2]=bias(OC),
//          [3]=output(N,OC,OH,OW), [4]=gamma(OC), [5]=beta(OC),
//          [6]=mean(OC), [7]=var(OC)
//          —— [6]/[7] 为归一化统计量：训练模式绑定 batch stats
//             （BATCH_STATS_FORWARD_DX 产物，语义即 batch mean/var），
//             推理模式绑定 running stats。
// push_constants（cbuffer，16 字节对齐）:
//   [0]=OC, [1]=IC, [2]=K, [3]=OH, [4]=OW, [5]=IH, [6]=IW, [7]=S, [8]=P,
//   [9]=use_bn(0/1), [10]=act_type(0=ReLU,1=LeakyReLU,2=SiLU,3=Sigmoid),
//   [11]=epsilon(float bits as uint32), [12]=N(batch)
//   实际 13 个字段，补 3 个 padding 到 16（4 的倍数）

inline const char* CONV2D_FORWARD_FUSED_DX = R"(
RWStructuredBuffer<float> W : register(u0);
RWStructuredBuffer<float> X : register(u1);
RWStructuredBuffer<float> b : register(u2);
RWStructuredBuffer<float> Y : register(u3);
RWStructuredBuffer<float> gamma : register(u4);
RWStructuredBuffer<float> beta : register(u5);
RWStructuredBuffer<float> run_mean : register(u6);
RWStructuredBuffer<float> run_var : register(u7);

cbuffer Conv2dFusedParams : register(b0) {
    int OC;
    int IC;
    int K;
    int OH;
    int OW;
    int IH;
    int IW;
    int S;
    int P;
    int use_bn;        // 0/1
    int act_type;      // 与 CPU activate_type 枚举一致：0=ReLU,1=Sigmoid,2=Tanh,3=LeakyReLU,5=SiLU
    int epsilon_bits;  // epsilon (float 的 uint32 位表示)
    int N;             // batch size
    int padding0;
    int padding1;
    int padding2;
};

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

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int ox = int(tid.x);
    int oy = int(tid.y);
    int plane = int(tid.z);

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
        float eps = asfloat(epsilon_bits);
        float m = run_mean[oc];
        float v = run_var[oc];
        float g = gamma[oc];
        float bt = beta[oc];
        sum = g * (sum - m) / sqrt(v + eps) + bt;
    }

    // 3. Activation
    sum = activate(sum, act_type);

    Y[((bidx * OC + oc) * OH + oy) * OW + ox] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Forward Fused Dual Output — GEMM + BN + Activation（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 conv2d_forward_gl.h 的 CONV2D_FORWARD_FUSED_DUAL_OUTPUT_GL 语义一一对应。
//
// binding: [0]=weight, [1]=input(N,IC,IH,IW), [2]=bias, [3]=output(N,OC,OH,OW), [4]=gemm_output(N,OC,OH,OW),
//          [5]=gamma, [6]=beta, [7]=mean(OC), [8]=var(OC)
//          —— [7]/[8] 为归一化统计量：训练模式绑定 batch stats
//             （BATCH_STATS_FORWARD_DX 产物，语义即 batch mean/var），
//             推理模式绑定 running stats。
// push_constants（cbuffer，16 字节对齐）:
//   [0]=OC, [1]=IC, [2]=K, [3]=OH, [4]=OW, [5]=IH, [6]=IW, [7]=S, [8]=P,
//   [9]=use_bn(0/1), [10]=act_type, [11]=epsilon bits, [12]=N(batch),
//   [13]=z_offset, [14]=z_count
//   z_offset/z_count：plan_tiles 分块后，当前 tile 处理的 [z_offset, z_offset+z_count) plane 范围。
//   实际 15 个字段，补 1 个 padding 到 16（4 的倍数）

inline const char* CONV2D_FORWARD_FUSED_DUAL_OUTPUT_DX = R"(
RWStructuredBuffer<float> W : register(u0);
RWStructuredBuffer<float> X : register(u1);
RWStructuredBuffer<float> b : register(u2);
RWStructuredBuffer<float> Y : register(u3);
RWStructuredBuffer<float> G : register(u4);
RWStructuredBuffer<float> gamma : register(u5);
RWStructuredBuffer<float> beta : register(u6);
RWStructuredBuffer<float> run_mean : register(u7);
RWStructuredBuffer<float> run_var : register(u8);

cbuffer Conv2dFusedDualParams : register(b0) {
    int OC;
    int IC;
    int K;
    int OH;
    int OW;
    int IH;
    int IW;
    int S;
    int P;
    int use_bn;        // 0/1
    int act_type;
    int epsilon_bits;  // epsilon bits
    int N;             // batch size
    int z_offset;      // plan_tiles 分块起始偏移（plane 全局索引）
    int z_count;       // plan_tiles 分块大小（plane 数量）
    int padding0;
};

float activate(float x, int act) {
    if (act == 0) return clamp(x, 0.0, 6.0);           // ReLU6
    else if (act == 1) return 1.0 / (1.0 + exp(-x));   // Sigmoid
    else if (act == 2) return tanh(x);                  // Tanh
    else if (act == 3) return x > 0.0 ? x : 0.01 * x;  // LeakyReLU
    else if (act == 5) { float s = 1.0 / (1.0 + exp(-x)); return x * s; } // SiLU
    else return x;
}

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int ox = int(tid.x);
    int oy = int(tid.y);
    int plane_local = int(tid.z);  // [0, z_count)
    int plane = z_offset + plane_local;  // 全局 plane 索引

    int bidx = plane / OC;  // batch 索引
    int oc = plane % OC;  // 输出通道索引

    if (ox >= OW || oy >= OH || bidx >= N || plane_local >= z_count) return;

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
        float eps = asfloat(epsilon_bits);
        float m = run_mean[oc];
        float v = run_var[oc];
        float g = gamma[oc];
        float bt = beta[oc];
        sum = g * (sum - m) / sqrt(v + eps) + bt;
    }

    // 3. Activation
    sum = activate(sum, act_type);

    Y[out_idx] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d GEMM Only Dual Output — 仅 GEMM（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 conv2d_forward_gl.h 的 CONV2D_GEMM_ONLY_DUAL_OUTPUT_GL 语义一一对应。
// 训练模式2-pass优化的第1步：跳过 BN+Activation（batch stats 尚未计算），
// 仅执行 GEMM = W * X + bias，输出到 gemm_buf 供后续 batch_stats_forward 使用。
//
// binding: [0]=weight(OC,IC,K,K), [1]=input(N,IC,IH,IW), [2]=bias(OC), [3]=gemm_output(N,OC,OH,OW)
// push_constants（cbuffer，16 字节对齐）:
//   [0]=OC, [1]=IC, [2]=K, [3]=OH, [4]=OW, [5]=IH, [6]=IW, [7]=S, [8]=P,
//   [9]/[10]/[11]=GL 跳号保留字段（push_constant_1_9/10/11 未使用，占位）
//   [12]=N(batch), [13]=z_offset, [14]=z_count
//   实际 15 个字段，补 1 个 padding 到 16（4 的倍数）

inline const char* CONV2D_GEMM_ONLY_DUAL_OUTPUT_DX = R"(
RWStructuredBuffer<float> W : register(u0);
RWStructuredBuffer<float> X : register(u1);
RWStructuredBuffer<float> b : register(u2);
RWStructuredBuffer<float> G : register(u3);

cbuffer Conv2dGemmOnlyParams : register(b0) {
    int OC;
    int IC;
    int K;
    int OH;
    int OW;
    int IH;
    int IW;
    int S;
    int P;
    int pc9;     // GL push_constant_1_9 跳号保留
    int pc10;    // GL push_constant_1_10 跳号保留
    int pc11;    // GL push_constant_1_11 跳号保留
    int N;       // batch size
    int z_offset;
    int z_count;
    int padding0;
};

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int ox = int(tid.x);
    int oy = int(tid.y);
    int plane_local = int(tid.z);
    int plane = z_offset + plane_local;

    int bidx = plane / OC;
    int oc = plane % OC;

    if (ox >= OW || oy >= OH || bidx >= N || plane_local >= z_count) return;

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
// BN + Activation + BN Output 融合 — 2-pass 优化的第2步（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 conv2d_forward_gl.h 的 CONV2D_BN_ACT_FUSED_GL 语义一一对应。
// 读取 gemm_buf（pre-BN GEMM 结果），一步完成：
//   1. normalized = (gemm - mean) / sqrt(var + eps)
//   2. bn_output = gamma * normalized + beta（供 backward 的 activation 链）
//   3. output = activate(bn_output)（最终输出）
//
// binding: [0]=gemm_input(N,OC,OH,OW), [1]=gamma(OC), [2]=beta(OC),
//          [3]=mean(OC), [4]=var(OC), [5]=output(N,OC,OH,OW), [6]=bn_output(N,OC,OH,OW)
// push_constants（cbuffer，16 字节对齐）:
//   [0]=OC, [1]=OH, [2]=OW, [3]=use_bn(0/1), [4]=act_type,
//   [5]=epsilon_bits, [6]=N(batch), [7]=z_offset, [8]=z_count
//   实际 9 个字段，补 3 个 padding 到 12（4 的倍数）

inline const char* CONV2D_BN_ACT_FUSED_DX = R"(
RWStructuredBuffer<float> G : register(u0);
RWStructuredBuffer<float> gamma : register(u1);
RWStructuredBuffer<float> beta : register(u2);
RWStructuredBuffer<float> mean : register(u3);
RWStructuredBuffer<float> var : register(u4);
RWStructuredBuffer<float> Y : register(u5);
RWStructuredBuffer<float> BN : register(u6);

cbuffer BnActFusedParams : register(b0) {
    int OC;
    int OH;
    int OW;
    int use_bn;        // 0/1
    int act_type;
    int epsilon_bits;  // epsilon bits
    int N;             // batch size
    int z_offset;
    int z_count;
    int padding0;
    int padding1;
    int padding2;
};

float activate(float x, int act) {
    if (act == 0) return clamp(x, 0.0, 6.0);
    else if (act == 1) return 1.0 / (1.0 + exp(-x));
    else if (act == 2) return tanh(x);
    else if (act == 3) return x > 0.0 ? x : 0.01 * x;
    else if (act == 5) { float s = 1.0 / (1.0 + exp(-x)); return x * s; }
    else return x;
}

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int ox = int(tid.x);
    int oy = int(tid.y);
    int plane_local = int(tid.z);
    int plane = z_offset + plane_local;

    int bidx = plane / OC;
    int oc = plane % OC;

    if (ox >= OW || oy >= OH || bidx >= N || plane_local >= z_count) return;

    int idx = ((bidx * OC + oc) * OH + oy) * OW + ox;
    float gemm_val = G[idx];

    // 1. Batch Normalization
    float bn_out;
    if (use_bn != 0) {
        float eps = asfloat(epsilon_bits);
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
    Y[idx] = activate(bn_out, act_type);
}
)";

} // namespace AI::network::gpu::shaders
