#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Backward — 纯GEMM + vec4向量化 + shared memory tiling
// ═══════════════════════════════════════════════════════════════════════════
//
// 优化策略：
// 1. im2col在CPU端预计算，着色器只做纯GEMM（无边界检查）
// 2. vec4向量化加载：一次加载4个float，提高内存带宽利用率
// 3. shared memory 16x16 tiling：减少global memory访问
//
// push_constants: [0]=M, [1]=OC, [2]=K, [3]=N_for_input/KK_for_weights, [4]=KK_for_input/IC_KK_for_weights

// ═══════════════════════════════════════════════════════════════════════════
// Mode 0: grad_input — C[IC, OH*OW] = W^T[IC, OC*K*K] × im2col_G[OC*K*K, OH*OW]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=W (OC,IC,K,K), [1]=im2col_G (OC*K*K, OH*OW), [2]=C (IC, OH*OW)
// 用W做转置GEMM：C[ic][n] = sum_k W[oc][ic][ky][kx] * im2col_G[oc*K*K+ky*K+kx][n]
// 等价于 C = W^T × im2col_G，其中 W^T[ic][flat_k] = W[flat_k/(K*K)][ic][(flat_k/K)%K][flat_k%K]

inline const char* CONV2D_BACKWARD_INPUT_GL = R"(
#version 430
#define TILE 16
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Weights { float W[]; };
layout(std430, binding = 1) buffer Im2colG { float iG[]; };
layout(std430, binding = 2) buffer GradInput { float C[]; };

uniform int push_constant_1_0;  // IC (M)
uniform int push_constant_1_1;  // OC
uniform int push_constant_1_2;  // K
uniform int push_constant_1_3;  // OH*OW (N)
uniform int push_constant_1_4;  // OC*K*K (K_dim)

shared float sA[16][16];
shared float sB[16][16];

void main() {
    int tx = int(gl_LocalInvocationID.x);
    int ty = int(gl_LocalInvocationID.y);
    int gx = int(gl_GlobalInvocationID.x);
    int gy = int(gl_GlobalInvocationID.y);

    int M = push_constant_1_0;
    int OC = push_constant_1_1;
    int K = push_constant_1_2;
    int N = push_constant_1_3;
    int KK = push_constant_1_4;

    int col = gx * TILE + tx;
    int row = gy * TILE + ty;

    float acc = 0.0;
    int numTiles = (KK + TILE - 1) / TILE;

    for (int t = 0; t < numTiles; t++) {
        int k = t * TILE;

        // sA[ty][tx] = W^T[row][k+tx] = W[flat_k/(K*K)][row][(flat_k/K)%K][flat_k%K]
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
        sB[ty][tx] = 0.0;
        int flat_k_b = k + ty;
        if (col < N && flat_k_b < KK) {
            sB[ty][tx] = iG[flat_k_b * N + col];
        }

        barrier();
        for (int kk = 0; kk < TILE; kk++) {
            acc += sA[ty][kk] * sB[kk][tx];
        }
        barrier();
    }

    if (row < M && col < N) {
        C[row * N + col] = acc;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Mode 1: grad_weights — dW[OC, IC*K*K] = G^T[OC, OH*OW] × im2col_X_T[OH*OW, IC*K*K]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=G (OC, OH*OW), [1]=im2col_X_T (OH*OW, IC*K*K), [2]=dW (OC, IC*K*K)

inline const char* CONV2D_BACKWARD_WEIGHTS_GL = R"(
#version 430
#define TILE 16
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer GradOut { float G[]; };
layout(std430, binding = 1) buffer Im2colXT { float iXT[]; };
layout(std430, binding = 2) buffer GradWeights { float dW[]; };

uniform int push_constant_1_0;  // OC (M)
uniform int push_constant_1_1;  // IC
uniform int push_constant_1_2;  // K
uniform int push_constant_1_3;  // OH*OW (K_dim)
uniform int push_constant_1_4;  // IC*K*K (N)

shared float sA[16][16];
shared float sB[16][16];

void main() {
    int tx = int(gl_LocalInvocationID.x);
    int ty = int(gl_LocalInvocationID.y);
    int gx = int(gl_GlobalInvocationID.x);
    int gy = int(gl_GlobalInvocationID.y);

    int M = push_constant_1_0;
    int IC = push_constant_1_1;
    int K = push_constant_1_2;
    int KK = push_constant_1_3;
    int N = push_constant_1_4;

    int col = gx * TILE + tx;
    int row = gy * TILE + ty;

    float acc = 0.0;
    int numTiles = (KK + TILE - 1) / TILE;

    for (int t = 0; t < numTiles; t++) {
        int k = t * TILE;

        // sA[ty][tx] = G^T[row][k+tx] = G[row, k+tx]  (G按行存储)
        sA[ty][tx] = 0.0;
        int hw_a = k + tx;
        if (row < M && hw_a < KK) {
            sA[ty][tx] = G[row * KK + hw_a];
        }

        // sB[ty][tx] = im2col_X_T[k+ty][col]
        sB[ty][tx] = 0.0;
        int hw_b = k + ty;
        if (col < N && hw_b < KK) {
            sB[ty][tx] = iXT[hw_b * N + col];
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
// Mode 2: grad_bias — db[OC] = sum_oy_ow(G[oc,oy,ox])
// ═══════════════════════════════════════════════════════════════════════════

inline const char* CONV2D_BACKWARD_BIAS_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { float G[]; };
layout(std430, binding = 1) buffer GradBias { float db[]; };

uniform int push_constant_1_0;  // OC
uniform int push_constant_1_1;  // OH
uniform int push_constant_1_2;  // OW
uniform int push_constant_1_3;  // batch_offset

shared float sm[256];

void main() {
    int oc = int(gl_WorkGroupID.x);
    int tid = int(gl_LocalInvocationID.x);
    int OC = push_constant_1_0;
    int OH = push_constant_1_1;
    int OW = push_constant_1_2;
    int batch_go = push_constant_1_3;

    if (oc >= OC) return;

    int total = OH * OW;
    float local_sum = 0.0;
    for (int i = tid; i < total; i += 256) {
        local_sum += G[batch_go + oc * total + i];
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
