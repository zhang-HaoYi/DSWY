#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Forward — im2col + 共享内存分块 GEMM 两阶段 shader（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 conv2d_gemm_tiled_gl.h 的 CONV2D_IM2COL_GL / CONV2D_GEMM_TILED_GL 语义一一对应。
// 将 CONV forward 从「每输出像素三重嵌套循环直接卷积」改为标准 im2col + GEMM：
//   Stage A（CONV2D_IM2COL_DX）：输入 X[N,IC,IH,IW] → col 矩阵 [R, S_total]
//        其中 R = IC*K*K（展开行），S_total = N*OH*OW（空间列）
//   Stage B（CONV2D_GEMM_TILED_DX）：C[OC,S] = W[OC,R] × col[R,S]
//        共享内存载入 W tile BM×BK 与 col tile BK×BN，K 维累加；
//        local 8x8，BM=BN=BK=8
// 大图保护：col buffer 显存放大 K² 倍，统一分块器按 16M 元素切分空间维
// （batch 维保留整块，plan_tiles(plane=OH*OW)），Stage A/B 均按块循环 dispatch。
//
// 【HLSL 约束】见 shader_registry.h 头部：RWStructuredBuffer register(uN)、
// cbuffer register(b0)、SV_DispatchThreadID / SV_GroupThreadID / SV_GroupID、
// asfloat 位转换、groupshared + GroupMemoryBarrierWithGroupSync。
// binding 布局与 conv2d_forward_dx.h 对齐：
//   Stage B: [0]=weight(OC,R), [1]=col(R,S), [2]=bias(OC), [3]=output(N,OC,OH,OW)

// ═══════════════════════════════════════════════════════════════════════════
// Stage A: im2col 展开
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=input(N,IC,IH,IW), [1]=col[R, S_total]
// push_constants（cbuffer，16 字节对齐）:
//   [0]=IC, [1]=K, [2]=IH, [3]=IW, [4]=OH, [5]=OW, [6]=S(stride),
//   [7]=P(padding), [8]=OH*OW, [9]=S_total, [10]=tile_offset,
//   [11]=tile_count, [12]=col_rows(R)
//   实际 13 个字段，补 3 个 padding 到 16（4 的倍数）
// grid: x = tile_count（空间列）, y = R（展开行），local 8x8
// 每个线程写一个 col 元素：col[row * S_total + c]，越界 padding 补 0

inline const char* CONV2D_IM2COL_DX = R"(
RWStructuredBuffer<float> X : register(u0);
RWStructuredBuffer<float> col : register(u1);

cbuffer Im2colParams : register(b0) {
    int IC;
    int K;
    int IH;
    int IW;
    int OH;
    int OW;
    int S;
    int P;
    int OH_OW;       // OH*OW（单张图空间元素数）
    int S_total;     // N*OH*OW（col 列数/步长）
    int tile_offset; // 本块空间列起始偏移
    int tile_count;  // 本块空间列数
    int col_rows;    // IC*K*K（展开行数）
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(8, 8, 1)]
void main(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID) {
    int c = int(gid.x) * 8 + int(gtid.x) + tile_offset;  // 全局空间列
    int row = int(gid.y) * 8 + int(gtid.y);              // 展开行

    if (c >= tile_offset + tile_count || row >= col_rows) return;  // 无 barrier，可提前退出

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
// push_constants（cbuffer，16 字节对齐）:
//   [0]=M(OC), [1]=N(S_total), [2]=Kdim(IC*K*K), [3]=n_offset,
//   [4]=n_count, [5]=has_bias(0/1), [6]=OH*OW
//   实际 7 个字段，补 1 个 padding 到 8（4 的倍数）
// grid: x = M, y = n_count（本块空间列），local 8x8；BM=BN=BK=8
// 共享内存 sW[8][8]/sCol[8][8]，K 维按 8 分块累加；输出按 NCHW 布局写回

inline const char* CONV2D_GEMM_TILED_DX = R"(
RWStructuredBuffer<float> W : register(u0);
RWStructuredBuffer<float> col : register(u1);
RWStructuredBuffer<float> bias : register(u2);
RWStructuredBuffer<float> Y : register(u3);

cbuffer GemmTiledParams : register(b0) {
    int M;           // OC
    int N;           // S_total（col 列数/步长）
    int Kdim;        // IC*K*K（GEMM K 维）
    int n_offset;    // 本块空间列起始偏移
    int n_count;     // 本块空间列数
    int has_bias;    // 0/1
    int OH_OW;       // OH*OW（单张图空间元素数，NCHW 写回用）
    int padding0;
};

groupshared float sW[8][8];
groupshared float sCol[8][8];

[numthreads(8, 8, 1)]
void main(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID) {
    int lx = int(gtid.x);
    int ly = int(gtid.y);

    int row = int(gid.x) * 8 + lx;              // OC（M 维）
    int col_idx = int(gid.y) * 8 + ly + n_offset;  // 全局空间列（N 维）

    bool row_ok = row < M;
    bool col_ok = col_idx < n_offset + n_count;  // plan_tiles 保证 n_offset+n_count ≤ N
    float acc = 0.0;

    for (int kk = 0; kk < Kdim; kk += 8) {
        // W tile [BM×BK]：sW[lx][ly] = W[row][kk+ly]
        sW[lx][ly] = (row_ok && kk + ly < Kdim) ? W[row * Kdim + kk + ly] : 0.0;
        // col tile [BK×BN]：sCol[lx][ly] = col[kk+lx][col_idx]
        sCol[lx][ly] = (col_ok && kk + lx < Kdim) ? col[(kk + lx) * N + col_idx] : 0.0;
        GroupMemoryBarrierWithGroupSync();

        for (int i = 0; i < 8; i++) {
            acc += sW[lx][i] * sCol[i][ly];
        }
        GroupMemoryBarrierWithGroupSync();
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
