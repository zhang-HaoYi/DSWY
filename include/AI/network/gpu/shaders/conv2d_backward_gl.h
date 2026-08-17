#pragma once

namespace AI::network::gpu::shaders {

// 【约束】uniform 必须命名为 push_constant_1_N，且全部为 int 类型
// 详见 shader_registry.h 头部注释
//
// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Backward GEMM Tiled 着色器
// ═══════════════════════════════════════════════════════════════════════════
//
// 核心思路：将conv backward展开为标准矩阵乘法，使用shared memory tiling
//
// grad_input:
//   C[IC, H*W] = W^T[IC, OC*K*K] * im2col(G)[OC*K*K, OH*OW]
//   其中 im2col(G)[oc*K*K+ky*K+kx, oy*OW+ox] = G[oc,oy,ox] (如果(y+P-ky)%S==0等)
//   展开后是标准 GEMM: C = A * B, A=W^T(M=IC, K=OC*K*K), B=im2col(G)(K=OC*K*K, N=H*W)
//   dispatch: (ceil(N/TILE_N), ceil(M/TILE_M), batch)
//
// grad_weights:
//   dW[OC, IC*K*K] = G^T[OH*OW, OC] * im2col(X)^T[OC, IC*K*K]
//   im2col(X)[oc, ic*K*K+ky*K+kx] = X[b, ic, oy*S+ky-P, ox*S+kx-P] (合法时)
//   展开后是标准 GEMM: dW = A * B, A=G^T(M=OC, K=OH*OW), B=im2col(X)^T(K=OH*OW, N=IC*K*K)
//   dispatch: (ceil(N/TILE_N), ceil(M/TILE_M), batch)
//
// grad_bias:
//   db[OC] = sum_oy_ow(G[oc,oy,ox])  —— 简单列归约
//   dispatch: (OC, 1, 1)
//
// Tile尺寸: TILE_M=TILE_N=16, TILE_K=16 → shared memory = 2*16*16*4 = 2KB
// 大图保护: 按batch循环调用，单次不超TDR限制
// ═══════════════════════════════════════════════════════════════════════════

// ─── Tile参数 ───
#define TILE_M 16
#define TILE_N 16
#define TILE_K 16

// ═══════════════════════════════════════════════════════════════════════════
// Mode 0: grad_input — C = W^T * im2col(G)
// ═══════════════════════════════════════════════════════════════════════════
// A = W^T: shape (IC, OC*K*K)  → row=ic, col=oc*K*K+ky*K+kx
//   A[ic, flat_k] = W[oc, ic, ky, kx]  其中 flat_k = oc*K*K + ky*K + kx
// B = im2col(G): shape (OC*K*K, H*W)  → row=oc*K*K+ky*K+kx, col=h*W+w
//   B[flat_k, hw] = G[oc, oy, ox]  其中 oy=(h+P-ky)/S, ox=(w+P-kx)/S (合法时) 否则0
// C = grad_input: shape (IC, H*W)  → row=ic, col=h*W+w
//
// dispatch: (ceil(H*W/TILE_N), ceil(IC/TILE_M), 1)
//   gx = tiled_n index → col = gx * TILE_N + tx → 需展开为(h,w)
//   gy = tiled_m index → row = gy * TILE_M + ty → ic

inline const char* CONV2D_BACKWARD_INPUT_GL = R"(
#version 430
#define TILE_M 16
#define TILE_N 16
#define TILE_K 16
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer BufA { float A[]; };       // W^T  [IC, OC*K*K]
layout(std430, binding = 1) buffer BufB { float B[]; };       // im2col(G) [OC*K*K, H*W]
layout(std430, binding = 2) buffer BufC { float C[]; };       // grad_input [IC, H*W]
layout(std430, binding = 3) buffer GradOut { float G[]; };    // grad_out [B,OC,OH,OW]
layout(std430, binding = 4) buffer Weights { float wgts[]; };    // weights [OC,IC,K,K]

uniform int push_constant_1_0;  // IC
uniform int push_constant_1_1;  // OC
uniform int push_constant_1_2;  // K
uniform int push_constant_1_3;  // S
uniform int push_constant_1_4;  // P
uniform int push_constant_1_5;  // OH
uniform int push_constant_1_6;  // OW
uniform int push_constant_1_7;  // H
uniform int push_constant_1_8;  // W
uniform int push_constant_1_9;  // OC*K*K (K_dim for GEMM)
uniform int push_constant_1_10; // H*W    (N_dim for GEMM)
uniform int push_constant_1_11; // batch_offset (B * OC * OH *OW)

shared float sA[TILE_M][TILE_K];  // 16x16x4 = 1KB
shared float sB[TILE_K][TILE_N];  // 16x16x4 = 1KB

void main() {
    int tx = int(gl_LocalInvocationID.x);
    int ty = int(gl_LocalInvocationID.y);
    int gx = int(gl_GlobalInvocationID.x);  // tile col index
    int gy = int(gl_GlobalInvocationID.y);  // tile row index

    int IC = push_constant_1_0;
    int OC = push_constant_1_1;
    int K  = push_constant_1_2;
    int S  = push_constant_1_3;
    int P  = push_constant_1_4;
    int OH = push_constant_1_5;
    int OW = push_constant_1_6;
    int H  = push_constant_1_7;
    int W  = push_constant_1_8;
    int KK = push_constant_1_9;   // OC*K*K
    int N  = push_constant_1_10;  // H*W
    int batch_go = push_constant_1_11;

    int M = IC;
    int col = gx * TILE_N + tx;  // 0..N-1 → h*W+w
    int row = gy * TILE_M + ty;  // 0..M-1 → ic

    float acc = 0.0;

    int numTiles = (KK + TILE_K - 1) / TILE_K;
    for (int t = 0; t < numTiles; t++) {
        int k = t * TILE_K;

        // ── 加载 sA[ty][tx] = A[row][k+tx] = W^T[ic][flat_k] ──
        int flat_k_a = k + tx;
        sA[ty][tx] = 0.0;
        if (row < M && flat_k_a < KK) {
            // W^T[ic, flat_k] = W[flat_k / (K*K), ic, (flat_k/K)%K, flat_k%K]
            int oc_a  = flat_k_a / (K * K);
            int rem_a = flat_k_a % (K * K);
            int ky_a  = rem_a / K;
            int kx_a  = rem_a % K;
            sA[ty][tx] = wgts[((oc_a * IC + row) * K + ky_a) * K + kx_a];
        }

        // ── 加载 sB[ty][tx] = B[k+ty][col] = im2col(G)[flat_k][hw] ──
        int flat_k_b = k + ty;
        sB[ty][tx] = 0.0;
        if (col < N && flat_k_b < KK) {
            int hw = col;
            int h_pos = hw / W;
            int w_pos = hw % W;
            int oc_b  = flat_k_b / (K * K);
            int rem_b = flat_k_b % (K * K);
            int ky_b  = rem_b / K;
            int kx_b  = rem_b % K;
            int oy = (h_pos + P - ky_b);
            int ox = (w_pos + P - kx_b);
            if (oy >= 0 && oy % S == 0 && ox >= 0 && ox % S == 0) {
                oy /= S;
                ox /= S;
                if (oy < OH && ox < OW) {
                    sB[ty][tx] = G[batch_go + (oc_b * OH + oy) * OW + ox];
                }
            }
        }

        barrier();

        // ── 矩阵乘累加 ──
        for (int kk = 0; kk < TILE_K; kk++) {
            acc += sA[ty][kk] * sB[kk][tx];
        }

        barrier();
    }

    // 写回C
    if (row < M && col < N) {
        C[row * N + col] = acc;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Mode 1: grad_weights — dW = G^T * im2col(X)^T
// ═══════════════════════════════════════════════════════════════════════════
// A = G^T: shape (OC, OH*OW)  → row=oc, col=oy*OW+ox
//   A[oc, hw] = G[oc, oy, ox]
// B = im2col(X)^T: shape (OH*OW, IC*K*K)  → row=oy*OW+ox, col=ic*K*K+ky*K+kx
//   B[hw, flat_k] = X[b, ic, oy*S+ky-P, ox*S+kx-P] (合法时) 否则0
// dW = grad_weights: shape (OC, IC*K*K)  → row=oc, col=ic*K*K+ky*K+kx
//
// dispatch: (ceil(IC*K*K/TILE_N), ceil(OC/TILE_M), 1)

inline const char* CONV2D_BACKWARD_WEIGHTS_GL = R"(
#version 430
#define TILE_M 16
#define TILE_N 16
#define TILE_K 16
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer BufA { float A[]; };       // G^T [OC, OH*OW]
layout(std430, binding = 1) buffer BufB { float B[]; };       // im2col(X)^T [OH*OW, IC*K*K]
layout(std430, binding = 2) buffer BufC { float C[]; };       // dW [OC, IC*K*K]
layout(std430, binding = 3) buffer Input { float X[]; };      // input [B,IC,H,W]
layout(std430, binding = 4) buffer GradOut { float G[]; };    // grad_out [B,OC,OH,OW]

uniform int push_constant_1_0;  // IC
uniform int push_constant_1_1;  // OC
uniform int push_constant_1_2;  // K
uniform int push_constant_1_3;  // S
uniform int push_constant_1_4;  // P
uniform int push_constant_1_5;  // OH
uniform int push_constant_1_6;  // OW
uniform int push_constant_1_7;  // H
uniform int push_constant_1_8;  // W
uniform int push_constant_1_9;  // IC*K*K (N_dim for GEMM)
uniform int push_constant_1_10; // OH*OW  (K_dim for GEMM)
uniform int push_constant_1_11; // batch_offset_x  (B * IC * H * W)
uniform int push_constant_1_12; // batch_offset_go (B * OC * OH * OW)

shared float sA[TILE_M][TILE_K];
shared float sB[TILE_K][TILE_N];

void main() {
    int tx = int(gl_LocalInvocationID.x);
    int ty = int(gl_LocalInvocationID.y);
    int gx = int(gl_GlobalInvocationID.x);
    int gy = int(gl_GlobalInvocationID.y);

    int IC = push_constant_1_0;
    int OC = push_constant_1_1;
    int K  = push_constant_1_2;
    int S  = push_constant_1_3;
    int P  = push_constant_1_4;
    int OH = push_constant_1_5;
    int OW = push_constant_1_6;
    int H  = push_constant_1_7;
    int W  = push_constant_1_8;
    int N  = push_constant_1_9;    // IC*K*K
    int KK = push_constant_1_10;   // OH*OW
    int batch_x  = push_constant_1_11;
    int batch_go = push_constant_1_12;

    int M = OC;
    int col = gx * TILE_N + tx;  // 0..N-1 → flat_k = ic*K*K+ky*K+kx
    int row = gy * TILE_M + ty;  // 0..M-1 → oc

    float acc = 0.0;

    int numTiles = (KK + TILE_K - 1) / TILE_K;
    for (int t = 0; t < numTiles; t++) {
        int k = t * TILE_K;

        // ── sA[ty][tx] = A[row][k+tx] = G^T[oc][hw] = G[oc,oy,ox] ──
        int hw_a = k + tx;
        sA[ty][tx] = 0.0;
        if (row < M && hw_a < KK) {
            int oy_a = hw_a / OW;
            int ox_a = hw_a % OW;
            sA[ty][tx] = G[batch_go + (row * OH + oy_a) * OW + ox_a];
        }

        // ── sB[ty][tx] = B[k+ty][col] = im2col(X)^T[hw][flat_k] = X[b,ic,oy*S+ky-P,ox*S+kx-P] ──
        int hw_b = k + ty;
        sB[ty][tx] = 0.0;
        if (col < N && hw_b < KK) {
            int oy_b = hw_b / OW;
            int ox_b = hw_b % OW;
            int ic_b  = col / (K * K);
            int rem_b = col % (K * K);
            int ky_b  = rem_b / K;
            int kx_b  = rem_b % K;
            int in_y = oy_b * S + ky_b - P;
            int in_x = ox_b * S + kx_b - P;
            if (in_y >= 0 && in_y < H && in_x >= 0 && in_x < W) {
                sB[ty][tx] = X[batch_x + (ic_b * H + in_y) * W + in_x];
            }
        }

        barrier();

        for (int kk = 0; kk < TILE_K; kk++) {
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
// Mode 2: grad_bias — db[oc] = sum_oy_ow(G[oc,oy,ox])
// ═══════════════════════════════════════════════════════════════════════════
// 每个workgroup处理1个oc，256线程并行归约OH*OW个元素

inline const char* CONV2D_BACKWARD_BIAS_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOut { float G[]; };
layout(std430, binding = 1) buffer GradBias { float db[]; };

uniform int push_constant_1_0;  // OC
uniform int push_constant_1_1;  // OH
uniform int push_constant_1_2;  // OW
uniform int push_constant_1_3;  // batch_offset_go (B * OC * OH * OW)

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
        local_sum += G[batch_go + oc * OH * OW + i];
    }
    sm[tid] = local_sum;
    barrier();

    // 标准shared memory归约
    for (int s = 128; s >= 1; s >>= 1) {
        if (tid < s) {
            sm[tid] += sm[tid + s];
        }
        barrier();
    }

    if (tid == 0) {
        db[oc] = sm[0];
    }
}
)";

#undef TILE_M
#undef TILE_N
#undef TILE_K

// ── 向后兼容的统一着色器（保留接口，内部实际不使用） ──
inline const char* CONV2D_BACKWARD_GL = CONV2D_BACKWARD_INPUT_GL;

} // namespace AI::network::gpu::shaders
