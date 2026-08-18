#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Backward — im2col融合 + shared memory tiling
// ═══════════════════════════════════════════════════════════════════════════
//
// 优化策略：
// 1. im2col在着色器内按需计算，消除CPU端im2col + 2次buffer upload
// 2. grad_input: 直接从原始G[OC,OH,OW]读取（im2col只是reshape，无计算）
// 3. grad_weights: 从原始X[IC,IH,IW]按需读取（含边界检查）
// 4. shared memory 16x16 tiling：减少global memory访问
//
// push_constants 布局（12个int）：
//   [0]=M(行维度), [1]=N1, [2]=K(kernel), [3]=OH, [4]=OW,
//   [5]=KK(列维度), [6]=S(stride), [7]=P(padding), [8]=IH, [9]=IW,
//   [10]=0, [11]=0

// ═══════════════════════════════════════════════════════════════════════════
// Mode 0: grad_input — C[IC, OH*OW] = W^T[IC, OC*K*K] × G[OC, OH*OW]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=W(OC,IC,K,K), [1]=G(OC,OH,OW), [2]=C(IC,OH*OW)
//
// im2col融合: iG[flat_k][n] = G[oc][n]，其中 flat_k = oc*K*K+ky*K+kx
// 等价于 reshape，着色器内直接计算 oc = flat_k / (K*K)

inline const char* CONV2D_BACKWARD_INPUT_GL = R"(
#version 430
#define TILE 16
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Weights { float W[]; };
layout(std430, binding = 1) buffer GradOut { float G[]; };
layout(std430, binding = 2) buffer GradInput { float C[]; };

uniform int push_constant_1_0;  // IC (M)
uniform int push_constant_1_1;  // OC
uniform int push_constant_1_2;  // K
uniform int push_constant_1_3;  // OH
uniform int push_constant_1_4;  // OW
uniform int push_constant_1_5;  // OC*K*K (KK, 列维度)

shared float sA[16][16];
shared float sB[16][16];

void main() {
    int tx = int(gl_LocalInvocationID.x);
    int ty = int(gl_LocalInvocationID.y);
    int gx = int(gl_GlobalInvocationID.x);
    int gy = int(gl_GlobalInvocationID.y);

    int M  = push_constant_1_0;   // IC
    int OC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int KK = push_constant_1_5;   // OC*K*K
    int OH_OW = OH * OW;

    int col = gx * TILE + tx;     // 列索引: OH*OW 范围
    int row = gy * TILE + ty;     // 行索引: IC 范围

    float acc = 0.0;
    int numTiles = (KK + TILE - 1) / TILE;

    for (int t = 0; t < numTiles; t++) {
        int k = t * TILE;

        // sA[ty][tx] = W^T[row][k+tx] = W[oc][row][ky][kx]
        sA[ty][tx] = 0.0;
        int flat_k_a = k + tx;
        if (row < M && flat_k_a < KK) {
            int oc_a  = flat_k_a / (K * K);
            int rem_a = flat_k_a % (K * K);
            int ky_a  = rem_a / K;
            int kx_a  = rem_a % K;
            sA[ty][tx] = W[((oc_a * M + row) * K + ky_a) * K + kx_a];
        }

        // sB[ty][tx] = im2col_G[flat_k_b][col]
        // im2col融合: iG[flat_k][n] = G[oc * OH_OW + n]
        sB[ty][tx] = 0.0;
        int flat_k_b = k + ty;
        if (col < OH_OW && flat_k_b < KK) {
            int oc_b = flat_k_b / (K * K);
            sB[ty][tx] = G[oc_b * OH_OW + col];
        }

        barrier();
        for (int kk = 0; kk < TILE; kk++) {
            acc += sA[ty][kk] * sB[kk][tx];
        }
        barrier();
    }

    if (row < M && col < OH_OW) {
        C[row * OH_OW + col] = acc;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Mode 1: grad_weights — dW[OC, IC*K*K] = G^T[OC, OH*OW] × X_im2col_T
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=G(OC,OH,OW), [1]=X(IC,IH,IW), [2]=dW(OC,IC*K*K)
//
// im2col融合: iXT[n][flat_k] = X[ic][oy*S+ky-P][ox*S+kx-P]（含边界检查）
// dW[oc][flat_k] = sum_n G[oc][n] * X[ic][oy*S+ky-P][ox*S+kx-P]

inline const char* CONV2D_BACKWARD_WEIGHTS_GL = R"(
#version 430
#define TILE 16
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer GradOut { float G[]; };
layout(std430, binding = 1) buffer Input { float X[]; };
layout(std430, binding = 2) buffer GradWeights { float dW[]; };

uniform int push_constant_1_0;  // OC (M)
uniform int push_constant_1_1;  // IC
uniform int push_constant_1_2;  // K
uniform int push_constant_1_3;  // OH
uniform int push_constant_1_4;  // OW
uniform int push_constant_1_5;  // IC*K*K (N, 列维度)
uniform int push_constant_1_6;  // S (stride)
uniform int push_constant_1_7;  // P (padding)
uniform int push_constant_1_8;  // IH (input height)
uniform int push_constant_1_9;  // IW (input width)

shared float sA[16][16];
shared float sB[16][16];

void main() {
    int tx = int(gl_LocalInvocationID.x);
    int ty = int(gl_LocalInvocationID.y);
    int gx = int(gl_GlobalInvocationID.x);
    int gy = int(gl_GlobalInvocationID.y);

    int M  = push_constant_1_0;   // OC
    int IC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int N  = push_constant_1_5;   // IC*K*K
    int S  = push_constant_1_6;
    int P  = push_constant_1_7;
    int IH = push_constant_1_8;
    int IW = push_constant_1_9;
    int OH_OW = OH * OW;
    int KK = OH_OW;               // GEMM的K维度 = OH*OW

    int col = gx * TILE + tx;     // 列索引: IC*K*K 范围
    int row = gy * TILE + ty;     // 行索引: OC 范围

    float acc = 0.0;
    int numTiles = (KK + TILE - 1) / TILE;

    for (int t = 0; t < numTiles; t++) {
        int k = t * TILE;

        // sA[ty][tx] = G^T[row][k+tx] = G[row][k+tx]（G按行存储）
        sA[ty][tx] = 0.0;
        int hw_a = k + tx;
        if (row < M && hw_a < KK) {
            sA[ty][tx] = G[row * KK + hw_a];
        }

        // sB[ty][tx] = im2col_X_T[k+ty][col]
        // im2col融合: iXT[n][flat_k] = X[ic][in_y][in_x]
        sB[ty][tx] = 0.0;
        int hw_b = k + ty;
        if (col < N && hw_b < KK) {
            int ic  = col / (K * K);
            int rem = col % (K * K);
            int ky  = rem / K;
            int kx  = rem % K;
            int oy  = hw_b / OW;
            int ox  = hw_b % OW;
            int in_y = oy * S + ky - P;
            int in_x = ox * S + kx - P;
            if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
                sB[ty][tx] = X[(ic * IH + in_y) * IW + in_x];
            }
        }

        barrier();
        for (int kk = 0; kk < TILE; kk++) {
            acc += sA[ty][kk] * sB[kk][tx];
        }
        barrier();
    }

    if (row < M && col < N) {
        dW[row * N + col] = acc;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Mode 2: grad_bias — db[OC] = sum_oy_ox(G[oc,oy,ox])
// ═══════════════════════════════════════════════════════════════════════════

inline const char* CONV2D_BACKWARD_BIAS_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { float G[]; };
layout(std430, binding = 1) buffer GradBias { float db[]; };

uniform int push_constant_1_0;  // OC
uniform int push_constant_1_1;  // OH
uniform int push_constant_1_2;  // OW
uniform int push_constant_1_3;  // batch * OH * OW (总元素数 per channel)

shared float sm[256];

void main() {
    int oc = int(gl_WorkGroupID.x);
    int tid = int(gl_LocalInvocationID.x);
    int OC = push_constant_1_0;
    int total_per_ch = push_constant_1_3;  // = batch * OH * OW

    if (oc >= OC) return;

    // G 布局: [batch*OH*OW, OC]（batch和空间维融合）
    // db[oc] = Σ_{all_positions} G[pos * OC + oc]
    float local_sum = 0.0;
    for (int i = tid; i < total_per_ch; i += 256) {
        local_sum += G[i * OC + oc];
    }
    sm[tid] = local_sum;
    barrier();

    for (int s = 128; s >= 1; s >>= 1) {
        if (tid < s) sm[tid] += sm[tid + s];
        barrier();
    }

    if (tid == 0) db[oc] = sm[0];
}
)";

// ── 向后兼容 ──
inline const char* CONV2D_BACKWARD_GL = CONV2D_BACKWARD_INPUT_GL;

} // namespace AI::network::gpu::shaders
