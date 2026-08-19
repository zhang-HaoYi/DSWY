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

uniform int push_constant_1_0;  // IC
uniform int push_constant_1_1;  // OC
uniform int push_constant_1_2;  // K
uniform int push_constant_1_3;  // OH
uniform int push_constant_1_4;  // OW
uniform int push_constant_1_5;  // OC*K*K (KK)
uniform int push_constant_1_6;  // S (stride)
uniform int push_constant_1_7;  // P (padding)
uniform int push_constant_1_8;  // IH (input height)
uniform int push_constant_1_9;  // IW (input width)
uniform int push_constant_1_10; // ic_tile_count（本块 IC 行数）
uniform int push_constant_1_11; // ic_offset（IC 行起始偏移，plan_tiles 生成）

void main() {
    int tx = int(gl_LocalInvocationID.x);
    int ty = int(gl_LocalInvocationID.y);
    // 必须用 gl_WorkGroupID（gl_GlobalInvocationID 已含本地偏移，再乘 TILE 会索引跳跃）
    int gx = int(gl_WorkGroupID.x);
    int gy = int(gl_WorkGroupID.y);

    int IC = push_constant_1_0;
    int OC = push_constant_1_1;
    int K  = push_constant_1_2;
    int OH = push_constant_1_3;
    int OW = push_constant_1_4;
    int S  = push_constant_1_6;
    int P  = push_constant_1_7;
    int IH = push_constant_1_8;
    int IW = push_constant_1_9;
    int OH_OW = OH * OW;
    int IH_IW = IH * IW;
    int ic_tile_count = push_constant_1_10;
    int ic_offset = push_constant_1_11;

    int col = gx * TILE + tx;                 // 列索引: 输入空间位置 IH*IW
    int row = ic_offset + gy * TILE + ty;     // 行索引: 全局 IC（分块偏移）

    if (row >= ic_offset + ic_tile_count || col >= IH_IW) return;

    int ih = col / IW;
    int iw = col % IW;

    // col2im 融合：C[ic][ih][iw] = sum_{oc,ky,kx} W[oc][ic][ky][kx] * G[oc][oh][ow]
    // 其中 oh=(ih+P-ky)/S、ow=(iw+P-kx)/S（需整除且越界）；K=1/S=1/P=0 时退化为
    // 原"同位" GEMM。注意：B=1 语义（batch 维度为已知限制，与既有 shader 一致）。
    float acc = 0.0;
    for (int ky = 0; ky < K; ++ky) {
        int t = ih + P - ky;
        if (t < 0 || (t % S) != 0) continue;
        int oh = t / S;
        if (oh >= OH) continue;
        for (int kx = 0; kx < K; ++kx) {
            int u = iw + P - kx;
            if (u < 0 || (u % S) != 0) continue;
            int ow = u / S;
            if (ow >= OW) continue;
            for (int oc = 0; oc < OC; ++oc) {
                float w = W[((oc * IC + row) * K + ky) * K + kx];
                acc += w * G[oc * OH_OW + oh * OW + ow];
            }
        }
    }
    C[row * IH_IW + col] = acc;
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
uniform int push_constant_1_10; // n_tile_count（本块列数）
uniform int push_constant_1_11; // n_offset（列起始偏移，plan_tiles 生成）

shared float sA[16][16];
shared float sB[16][16];

void main() {
    int tx = int(gl_LocalInvocationID.x);
    int ty = int(gl_LocalInvocationID.y);
    // 同 grad_input：必须用 gl_WorkGroupID，避免与本地偏移重复累加
    int gx = int(gl_WorkGroupID.x);
    int gy = int(gl_WorkGroupID.y);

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
    int n_tile_count = push_constant_1_10;
    int n_offset = push_constant_1_11;

    int col = n_offset + gx * TILE + tx;  // 列索引: 全局 IC*K*K（分块偏移）
    int row = gy * TILE + ty;             // 行索引: OC 范围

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
        if (col < n_offset + n_tile_count && hw_b < KK) {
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

    if (row < M && col < n_offset + n_tile_count) {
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
uniform int push_constant_1_3;  // batch * OH * OW

shared float partial[256];

void main() {
    uint oc = gl_WorkGroupID.x;
    uint tid = gl_LocalInvocationID.x;
    uint OC = uint(push_constant_1_0);
    uint OH_OW = uint(push_constant_1_1) * uint(push_constant_1_2);
    uint total = uint(push_constant_1_3);

    if (oc >= OC) return;

    // 实际布局 G[(b*OC + oc)*OH_OW + hw]（NCHW），按 [b][hw] 遍历累加
    float sum = 0.0;
    for (uint i = tid; i < total; i += 256u) {
        uint b = i / OH_OW;
        uint hw = i % OH_OW;
        sum += G[(b * OC + oc) * OH_OW + hw];
    }

    partial[tid] = sum;
    barrier();

    for (uint s = 128u; s > 0u; s >>= 1) {
        if (tid < s) {
            float a = partial[tid];
            float b = partial[tid + s];
            partial[tid] = a + b;
        }
        barrier();
    }

    if (tid == 0u) {
        db[oc] = partial[0];
    }
}
)";

// ── 向后兼容 ──
inline const char* CONV2D_BACKWARD_GL = CONV2D_BACKWARD_INPUT_GL;

} // namespace AI::network::gpu::shaders
