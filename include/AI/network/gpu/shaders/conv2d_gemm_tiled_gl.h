#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Forward — im2col + 共享内存分块 GEMM 两阶段 shader（Task 7 真 GEMM）
// ═══════════════════════════════════════════════════════════════════════════
//
// 将 CONV forward 从「每输出像素三重嵌套循环直接卷积」改为标准 im2col + GEMM：
//   Stage A（CONV2D_IM2COL_GL）：输入 X[N,IC,IH,IW] → col 矩阵 [R, S_total]
//        其中 R = IC*K*K（展开行），S_total = N*OH*OW（空间列）
//   Stage B（CONV2D_GEMM_TILED_GL）：C[OC,S] = W[OC,R] × col[R,S]
//        共享内存载入 W tile BM×BK 与 col tile BK×BN，K 维累加；
//        local 8x8，BM=BN=BK=8
//
// 大图保护：col buffer 显存放大 K² 倍，统一分块器按 16M 元素切分空间维
// （batch 维保留整块，plan_tiles(plane=OH*OW)），Stage A/B 均按块循环 dispatch。
//
// 【约束】uniform 必须命名为 push_constant_1_N、全部 int 类型
// （float 用 intBitsToFloat）；binding 布局与 conv2d_forward_gl.h 对齐：
//   Stage B: [0]=weight(OC,R), [1]=col(R,S), [2]=bias(OC), [3]=output(N,OC,OH,OW)

// ═══════════════════════════════════════════════════════════════════════════
// Stage A: im2col 展开
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=input(N,IC,IH,IW), [1]=col[R, S_total]
// push_constants: [0]=IC, [1]=K, [2]=IH, [3]=IW, [4]=OH, [5]=OW, [6]=S(stride),
//                 [7]=P(padding), [8]=OH*OW, [9]=S_total, [10]=tile_offset,
//                 [11]=tile_count, [12]=col_rows(R)
// grid: x = tile_count（空间列）, y = R（展开行），local 8x8
// 每个线程写一个 col 元素：col[row * S_total + c]，越界 padding 补 0

inline const char* CONV2D_IM2COL_GL = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(std430, binding = 0) buffer Input { float X[]; };
layout(std430, binding = 1) buffer Col { float col[]; };

uniform int push_constant_1_0;  // IC
uniform int push_constant_1_1;  // K (kernel size)
uniform int push_constant_1_2;  // IH (input height)
uniform int push_constant_1_3;  // IW (input width)
uniform int push_constant_1_4;  // OH (output height)
uniform int push_constant_1_5;  // OW (output width)
uniform int push_constant_1_6;  // S (stride)
uniform int push_constant_1_7;  // P (padding)
uniform int push_constant_1_8;  // OH*OW（单张图空间元素数）
uniform int push_constant_1_9;  // S_total = N*OH*OW（col 列数/步长）
uniform int push_constant_1_10; // tile_offset（本块空间列起始偏移）
uniform int push_constant_1_11; // tile_count（本块空间列数）
uniform int push_constant_1_12; // col_rows = IC*K*K（展开行数）

void main() {
    int IC  = push_constant_1_0;
    int K   = push_constant_1_1;
    int IH  = push_constant_1_2;
    int IW  = push_constant_1_3;
    int OH  = push_constant_1_4;
    int OW  = push_constant_1_5;
    int S   = push_constant_1_6;
    int P   = push_constant_1_7;
    int OH_OW = push_constant_1_8;
    int S_total = push_constant_1_9;
    int offset = push_constant_1_10;
    int count  = push_constant_1_11;
    int col_rows = push_constant_1_12;

    int c = int(gl_WorkGroupID.x) * 8 + int(gl_LocalInvocationID.x) + offset;  // 全局空间列
    int row = int(gl_WorkGroupID.y) * 8 + int(gl_LocalInvocationID.y);         // 展开行

    if (c >= offset + count || row >= col_rows) return;  // 无 barrier，可提前退出

    // 空间列分解：c = b*OH*OW + oy*OW + ox
    int b  = c / OH_OW;
    int hw = c % OH_OW;
    int oy = hw / OW;
    int ox = hw % OW;

    // 展开行分解：row = (ic*K + ky)*K + kx
    int ic = row / (K * K);
    int rem = row % (K * K);
    int ky = rem / K;
    int kx = rem % K;

    int in_y = oy * S + ky - P;
    int in_x = ox * S + kx - P;
    float v = 0.0;
    if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
        v = X[((b * IC + ic) * IH + in_y) * IW + in_x];
    }
    col[row * S_total + c] = v;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Stage B: 共享内存分块 GEMM — C[M=OC, N=S_total] = W[M, Kdim] × col[Kdim, N]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=weight(OC,R), [1]=col(R,S_total), [2]=bias(OC), [3]=output(N,OC,OH,OW)
// push_constants: [0]=M(OC), [1]=N(S_total), [2]=Kdim(IC*K*K), [3]=n_offset,
//                 [4]=n_count, [5]=has_bias(0/1), [6]=OH*OW
// grid: x = M, y = n_count（本块空间列），local 8x8；BM=BN=BK=8
// 共享内存 sW[8][8]/sCol[8][8]，K 维按 8 分块累加；输出按 NCHW 布局写回

inline const char* CONV2D_GEMM_TILED_GL = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(std430, binding = 0) buffer Weight { float W[]; };
layout(std430, binding = 1) buffer Col { float col[]; };
layout(std430, binding = 2) buffer Bias { float bias[]; };
layout(std430, binding = 3) buffer Output { float Y[]; };

uniform int push_constant_1_0;  // M = OC
uniform int push_constant_1_1;  // N = S_total（col 列数/步长）
uniform int push_constant_1_2;  // Kdim = IC*K*K（GEMM K 维）
uniform int push_constant_1_3;  // n_offset（本块空间列起始偏移）
uniform int push_constant_1_4;  // n_count（本块空间列数）
uniform int push_constant_1_5;  // has_bias (0/1)
uniform int push_constant_1_6;  // OH*OW（单张图空间元素数，NCHW 写回用）

shared float sW[8][8];
shared float sCol[8][8];

void main() {
    int M   = push_constant_1_0;
    int N   = push_constant_1_1;
    int Kdim = push_constant_1_2;
    int offset = push_constant_1_3;
    int count  = push_constant_1_4;
    int has_bias = push_constant_1_5;
    int OH_OW = push_constant_1_6;

    int lx = int(gl_LocalInvocationID.x);
    int ly = int(gl_LocalInvocationID.y);

    int row = int(gl_WorkGroupID.x) * 8 + lx;                  // OC（M 维）
    int col_idx = int(gl_WorkGroupID.y) * 8 + ly + offset;     // 全局空间列（N 维）

    bool row_ok = row < M;
    bool col_ok = col_idx < offset + count;   // plan_tiles 保证 offset+count ≤ N
    float acc = 0.0;

    for (int kk = 0; kk < Kdim; kk += 8) {
        // W tile [BM×BK]：sW[lx][ly] = W[row][kk+ly]
        sW[lx][ly] = (row_ok && kk + ly < Kdim) ? W[row * Kdim + kk + ly] : 0.0;
        // col tile [BK×BN]：sCol[lx][ly] = col[kk+lx][col_idx]
        sCol[lx][ly] = (col_ok && kk + lx < Kdim) ? col[(kk + lx) * N + col_idx] : 0.0;
        barrier();

        for (int i = 0; i < 8; i++) {
            acc += sW[lx][i] * sCol[i][ly];
        }
        barrier();
    }

    if (row_ok && col_ok) {
        // col_idx 分解为 (b, hw)，按 NCHW 布局写回：Y[((b*OC+row)*OH)*OW + hw]
        int b = col_idx / OH_OW;
        int hw = col_idx % OH_OW;
        Y[(b * M + row) * OH_OW + hw] = acc + (has_bias != 0 ? bias[row] : 0.0);
    }
}
)";

} // namespace AI::network::gpu::shaders
