#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// MatMul — 16x16 shared-tile GEMM compute shader（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 从 compute_shaders.h 的 matmul_compute_shader_hlsl 迁移而来，语义一一对应。
// 采用 16x16 shared memory tile（tile_a / tile_b）+ GroupMemoryBarrierWithGroupSync
// 的 K 维分块累加（num_tiles = ceil(K/16)）。
//
// binding: [0]=data_a(MxK 行主序), [1]=data_b(KxN 行主序), [2]=data_c(MxN 行主序)
// push_constants（cbuffer，16 字节对齐）:
//   [0]=M, [1]=N, [2]=K, [3]=padding（4 字段已对齐）
//
// 【HLSL 约束】见 shader_registry.h 头部：RWStructuredBuffer register(uN)、
// cbuffer register(b0)、SV_DispatchThreadID / SV_GroupThreadID / SV_GroupID。

inline const char* MATMUL_DX = R"(
RWStructuredBuffer<float> data_a : register(u0);
RWStructuredBuffer<float> data_b : register(u1);
RWStructuredBuffer<float> data_c : register(u2);

cbuffer MatmulParams : register(b0) {
    int M;
    int N;
    int K;
    int padding;
};

groupshared float tile_a[16][16];
groupshared float tile_b[16][16];

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID) {
    int row = int(tid.x);
    int col = int(tid.y);
    float sum = 0.0;
    int num_tiles = (K + 15) / 16;

    for (int t = 0; t < num_tiles; t++) {
        int tile_col = t * 16 + int(gtid.y);
        if (row < M && tile_col < K) {
            tile_a[gtid.x][gtid.y] = data_a[row * K + tile_col];
        } else {
            tile_a[gtid.x][gtid.y] = 0.0;
        }

        int tile_row = t * 16 + int(gtid.x);
        if (tile_row < K && col < N) {
            tile_b[gtid.x][gtid.y] = data_b[tile_row * N + col];
        } else {
            tile_b[gtid.x][gtid.y] = 0.0;
        }

        GroupMemoryBarrierWithGroupSync();

        for (int i = 0; i < 16; i++) {
            sum += tile_a[gtid.x][i] * tile_b[i][gtid.y];
        }

        GroupMemoryBarrierWithGroupSync();
    }

    if (row < M && col < N) {
        data_c[row * N + col] = sum;
    }
}
)";

} // namespace AI::network::gpu::shaders
