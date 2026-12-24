// conv2d_gemm_shader.h - Conv2d im2col + tiled GEMM GPU 着色器（GLSL）
//
// 职责：
// - k_conv2d_im2col_glsl: 将输入 X[N,IC,IH,IW] 展开为 col 矩阵 [R, S_total]
// - k_conv2d_gemm_tiled_glsl: 共享内存分块 GEMM，C[OC,S] = W[OC,R] × col[R,S]
//
// 算法流程（两阶段）：
//   Stage A（im2col）：输入 → col 矩阵，R = IC*K*K（展开行），S_total = N*OH*OW（空间列）
//   Stage B（GEMM）：C[OC,S] = W[OC,R] × col[R,S]，BM=BN=BK=8 共享内存分块
//
// 大图保护：col buffer 显存放大 K² 倍，按设备限制推导的切分预算切分空间维
// （batch 维保留整块），Stage A/B 均按块循环 dispatch，col 缓冲仅分配单块大小并复用。
//
// 参旧框架 conv2d_gemm_tiled_gl.h (CONV2D_IM2COL_GL / CONV2D_GEMM_TILED_GL)
// 【约束】uniform 必须命名为 push_constant_1_N，全部 int 类型

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Stage A: im2col 展开
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=input(N,IC,IH,IW), [1]=col[R, tile_count]（仅本块，按 tile 复用分配）
// push_constants: [0]=IC, [1]=K, [2]=IH, [3]=IW, [4]=OH, [5]=OW, [6]=S(stride),
//                 [7]=P(padding), [8]=OH*OW, [9]=S_total, [10]=tile_offset,
//                 [11]=tile_count（本块空间列数，兼作 col 行 stride）, [12]=col_rows(R)
// grid: x = tile_count（空间列）, y = R（展开行），local 8x8
// 每个线程写一个 col 元素：col[row * tile_count + (c - tile_offset)]，越界 padding 补 0
inline const char* k_conv2d_im2col_glsl = R"(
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
uniform int push_constant_1_9;  // S_total = N*OH*OW（总空间列数，仅语义参考）
uniform int push_constant_1_10; // tile_offset（本块空间列起始偏移）
uniform int push_constant_1_11; // tile_count（本块空间列数，兼作 col 行 stride）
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
    col[row * count + (c - offset)] = v;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Stage B: 共享内存分块 GEMM — C[M=OC, N=S_total] = W[M, Kdim] × col[Kdim, N]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=weight(OC,R), [1]=col(R,tile_count 本块), [2]=bias(OC), [3]=output(N,OC,OH,OW)
// push_constants: [0]=M(OC), [1]=N(S_total), [2]=Kdim(IC*K*K), [3]=n_offset,
//                 [4]=n_count（本块空间列数，兼作 col 行 stride）, [5]=has_bias(0/1), [6]=OH*OW
// grid: x = M, y = n_count（本块空间列），local 8x8；BM=BN=BK=8
// 共享内存 sW[8][8]/sCol[8][8]，K 维按 8 分块累加；输出按 NCHW 布局写回
inline const char* k_conv2d_gemm_tiled_glsl = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(std430, binding = 0) buffer Weight { float W[]; };
layout(std430, binding = 1) buffer Col { float col[]; };
layout(std430, binding = 2) buffer Bias { float bias[]; };
layout(std430, binding = 3) buffer Output { float Y[]; };

uniform int push_constant_1_0;  // M = OC
uniform int push_constant_1_1;  // N = S_total（总空间列数，仅语义参考）
uniform int push_constant_1_2;  // Kdim = IC*K*K（GEMM K 维）
uniform int push_constant_1_3;  // n_offset（本块空间列起始偏移）
uniform int push_constant_1_4;  // n_count（本块空间列数，兼作 col 行 stride）
uniform int push_constant_1_5;  // has_bias (0/1)
uniform int push_constant_1_6;  // OH*OW（单张图空间元素数，NCHW 写回用）

// T5：32×32 寄存器分块（每线程 4×4 输出）。原实现 8×8 分块、每线程 1 输出，
// 每个 K=8 tile 只有 8 次 FMA 却要 2 次 barrier，算术/同步比极低；新实现每 tile
// 128 次 FMA 对应同样 2 次 barrier（16×），并把 W/col 的共享内存读取复用 4 倍。
// 累加序保持 K 升序逐项累加（与旧实现逐项顺序一致，数值不变）。
shared float sW[32][8];
shared float sCol[8][32];

void main() {
    int M   = push_constant_1_0;
    int Kdim = push_constant_1_2;
    int offset = push_constant_1_3;
    int count  = push_constant_1_4;
    int has_bias = push_constant_1_5;
    int OH_OW = push_constant_1_6;
    int Nlimit = offset + count;   // plan_tiles 保证 offset+count ≤ N

    int lx = int(gl_LocalInvocationID.x);
    int ly = int(gl_LocalInvocationID.y);
    int row_base = int(gl_WorkGroupID.x) * 32;
    int col_base = int(gl_WorkGroupID.y) * 32 + offset;

    float acc[4][4];
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) acc[i][j] = 0.0;
    }

    for (int kk = 0; kk < Kdim; kk += 8) {
        // W tile [32×8]：线程 (lx,ly) 载 4 行 × k=lx；相邻线程读相邻 k，合并访问
        for (int t = 0; t < 4; ++t) {
            int r = t * 8 + ly;
            int grow = row_base + r;
            sW[r][lx] = (grow < M && kk + lx < Kdim) ? W[grow * Kdim + kk + lx] : 0.0;
        }
        // col tile [8×32]：线程载 4 个元素，c 相邻线程连续，合并访问
        for (int t = 0; t < 4; ++t) {
            int e = t * 64 + ly * 8 + lx;
            int r = e >> 5;      // k 维（tile 内 0..7）
            int c = e & 31;      // n 维（tile 内 0..31）
            int gcol = col_base + c;
            sCol[r][c] = (gcol < Nlimit && kk + r < Kdim)
                             ? col[(kk + r) * count + int(gl_WorkGroupID.y) * 32 + c]
                             : 0.0;
        }
        barrier();

        // 4×4 寄存器分块：每个输出元素仍按 K 升序逐项累加
        for (int k = 0; k < 8; ++k) {
            for (int i = 0; i < 4; ++i) {
                float wv = sW[lx * 4 + i][k];
                for (int j = 0; j < 4; ++j) {
                    acc[i][j] += wv * sCol[k][ly * 4 + j];
                }
            }
        }
        barrier();
    }

    for (int i = 0; i < 4; ++i) {
        int row = row_base + lx * 4 + i;
        if (row >= M) continue;
        float bv = (has_bias != 0) ? bias[row] : 0.0;
        for (int j = 0; j < 4; ++j) {
            int col_idx = col_base + ly * 4 + j;
            if (col_idx >= Nlimit) continue;
            // col_idx 分解为 (b, hw)，按 NCHW 布局写回：Y[((b*OC+row)*OH)*OW + hw]
            int b = col_idx / OH_OW;
            int hw = col_idx % OH_OW;
            Y[(b * M + row) * OH_OW + hw] = acc[i][j] + bv;
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Stage A: im2col 展开 HLSL（DX12 原生）
// binding: u0=input(N,IC,IH,IW), u1=col[R, tile_count]
// push_constants: [0]=IC,[1]=K,[2]=IH,[3]=IW,[4]=OH,[5]=OW,[6]=S,[7]=P,
//                 [8]=OH*OW,[9]=S_total,[10]=tile_offset,[11]=tile_count,[12]=col_rows(R)
// grid: x = tile_count, y = R, local 8x8
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_conv2d_im2col_hlsl = R"(
RWStructuredBuffer<float> Xbuf : register(u0);
RWStructuredBuffer<float> col_buf : register(u1);

cbuffer Im2colParams : register(b0) {
    int push_constant_1_0;   // IC
    int push_constant_1_1;   // K (kernel size)
    int push_constant_1_2;   // IH (input height)
    int push_constant_1_3;   // IW (input width)
    int push_constant_1_4;   // OH (output height)
    int push_constant_1_5;   // OW (output width)
    int push_constant_1_6;   // S (stride)
    int push_constant_1_7;   // P (padding)
    int push_constant_1_8;   // OH*OW
    int push_constant_1_9;   // S_total = N*OH*OW
    int push_constant_1_10;  // tile_offset
    int push_constant_1_11;  // tile_count
    int push_constant_1_12;  // col_rows = IC*K*K
    int push_constant_1_13;  // placeholder (alignment)
    int push_constant_1_14;  // placeholder (alignment)
    int push_constant_1_15;  // placeholder (alignment)
}

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
    int IC  = push_constant_1_0;
    int K   = push_constant_1_1;
    int IH  = push_constant_1_2;
    int IW  = push_constant_1_3;
    int OH  = push_constant_1_4;
    int OW  = push_constant_1_5;
    int S   = push_constant_1_6;
    int P   = push_constant_1_7;
    int OH_OW = push_constant_1_8;
    int offset = push_constant_1_10;
    int count  = push_constant_1_11;
    int col_rows = push_constant_1_12;

    int c = int(DTid.x) + offset;
    int row = int(DTid.y);

    if (c >= offset + count || row >= col_rows) return;

    int b  = c / OH_OW;
    int hw = c % OH_OW;
    int oy = hw / OW;
    int ox = hw % OW;

    int ic = row / (K * K);
    int rem = row % (K * K);
    int ky = rem / K;
    int kx = rem % K;

    int in_y = oy * S + ky - P;
    int in_x = ox * S + kx - P;
    float v = 0.0;
    if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
        v = Xbuf[((b * IC + ic) * IH + in_y) * IW + in_x];
    }
    col_buf[row * count + (c - offset)] = v;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Stage B: 共享内存分块 GEMM HLSL — C[M=OC, N=S_total] = W[M, Kdim] × col[Kdim, N]
// binding: u0=weight(OC,R), u1=col(R,tile_count), u2=bias(OC), u3=output(N,OC,OH,OW)
// push_constants: [0]=M(OC),[1]=N(S_total),[2]=Kdim(IC*K*K),[3]=n_offset,
//                 [4]=n_count,[5]=has_bias(0/1),[6]=OH*OW
// grid: x = M, y = n_count, local 8x8; BM=BN=BK=8
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_conv2d_gemm_tiled_hlsl = R"(
RWStructuredBuffer<float> Wbuf    : register(u0);
RWStructuredBuffer<float> col_buf : register(u1);
RWStructuredBuffer<float> bias_buf: register(u2);
RWStructuredBuffer<float> Ybuf    : register(u3);

cbuffer GEMMTiledParams : register(b0) {
    int push_constant_1_0;  // M = OC
    int push_constant_1_1;  // N = S_total
    int push_constant_1_2;  // Kdim = IC*K*K
    int push_constant_1_3;  // n_offset
    int push_constant_1_4;  // n_count
    int push_constant_1_5;  // has_bias (0/1)
    int push_constant_1_6;  // OH*OW
    int push_constant_1_7;  // placeholder (alignment)
}

// T5：32×32 寄存器分块（每线程 4×4 输出），与 GLSL 版逐项同构；累加序保持 K 升序。
groupshared float sW[32][8];
groupshared float sCol[8][32];

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
    int M    = push_constant_1_0;
    int Kdim = push_constant_1_2;
    int offset = push_constant_1_3;
    int count  = push_constant_1_4;
    int has_bias = push_constant_1_5;
    int OH_OW = push_constant_1_6;
    int Nlimit = offset + count;   // N（push_constant_1_1）仅语义参考，不参与寻址

    int lx = int(DTid.x) & 7;
    int ly = int(DTid.y) & 7;
    int row_base = int(GroupID.x) * 32;
    int col_base = int(GroupID.y) * 32 + offset;

    float acc[4][4];
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) acc[i][j] = 0.0;
    }

    for (int kk = 0; kk < Kdim; kk += 8) {
        for (int t = 0; t < 4; ++t) {
            int r = t * 8 + ly;
            int grow = row_base + r;
            sW[r][lx] = (grow < M && kk + lx < Kdim) ? Wbuf[grow * Kdim + kk + lx] : 0.0;
        }
        for (int t = 0; t < 4; ++t) {
            int e = t * 64 + ly * 8 + lx;
            int r = e >> 5;
            int c = e & 31;
            int gcol = col_base + c;
            sCol[r][c] = (gcol < Nlimit && kk + r < Kdim)
                             ? col_buf[(kk + r) * count + int(GroupID.y) * 32 + c]
                             : 0.0;
        }
        GroupMemoryBarrierWithGroupSync();

        for (int k = 0; k < 8; ++k) {
            for (int i = 0; i < 4; ++i) {
                float wv = sW[lx * 4 + i][k];
                for (int j = 0; j < 4; ++j) {
                    acc[i][j] += wv * sCol[k][ly * 4 + j];
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }

    for (int i = 0; i < 4; ++i) {
        int row = row_base + lx * 4 + i;
        if (row >= M) continue;
        float bv = (has_bias != 0) ? bias_buf[row] : 0.0;
        for (int j = 0; j < 4; ++j) {
            int col_idx = col_base + ly * 4 + j;
            if (col_idx >= Nlimit) continue;
            int b = col_idx / OH_OW;
            int hw = col_idx % OH_OW;
            Ybuf[(b * M + row) * OH_OW + hw] = acc[i][j] + bv;
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// P2 路线 A · fp16 packed 存储变体（方案 §8.1/§10 P2）
//
// 约定（全部 fp16 变体共用，本组不再重复）：
// - 存储 = packed 2×half/uint32：元素 i → word (i>>1)，偶→低半字、奇→高半字
//   （与 CPU core/fp16.h pack_half2x16、GLSL unpackHalf2x16、HLSL f16tof32 同构；
//   奇数长度末字高半字半空）。
// - 读端 unpack→float；算式与 fp32 版逐 token 同构，归约/累加器恒 float（§6）；
//   写端以「16 位半字原子」写回（存储 half、计算 fp32 = 路线 A 定义）。
// - **写端为何用原子**：packed 后同 word 的两半字分属两个线程，直接「读-改-写」
//   RMW 必丢更新；改「每线程独占 2 输出元素」又会破坏与 fp32 版一致的线程映射/
//   dispatch（几何对齐难题成套）。半字原子序列（先 atomicAnd 清己半、后 atomicOr
//   置值，掩码互不相交）在任意线程交错下均正确，且线程映射/dispatch 与 fp32 版
//   逐位一致 ⇒ fp16 变体仅换读写格式，几何逻辑零改动（最小风险路径）。
//   GLSL 430 atomicAnd/atomicOr、HLSL SM5.1 InterlockedAnd/InterlockedOr 均为核心能力。
// - cfg.name 一律独立 `_fp16` 后缀（set_shader 缓存键 name 优先，共名会错命中，
//   compute_shader.h:256 / R6）。
// - OFF 轨（autocast=0）永不选中本组变体：选择点按张量 dtype 分支隔离（C1）。
// ═══════════════════════════════════════════════════════════════════════════

// Stage A: im2col 展开（fp16 变体）——线程映射/push_constants 与 fp32 版一致
// binding: [0]=input packed uint(N,IC,IH,IW), [1]=col packed uint[R, tile_count]
inline const char* k_conv2d_im2col_fp16_glsl = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(std430, binding = 0) buffer Input { uint X[]; };
layout(std430, binding = 1) buffer Col { uint col[]; };

uniform int push_constant_1_0;  // IC
uniform int push_constant_1_1;  // K (kernel size)
uniform int push_constant_1_2;  // IH (input height)
uniform int push_constant_1_3;  // IW (input width)
uniform int push_constant_1_4;  // OH (output height)
uniform int push_constant_1_5;  // OW (output width)
uniform int push_constant_1_6;  // S (stride)
uniform int push_constant_1_7;  // P (padding)
uniform int push_constant_1_8;  // OH*OW
uniform int push_constant_1_9;  // S_total（语义参考）
uniform int push_constant_1_10; // tile_offset
uniform int push_constant_1_11; // tile_count（兼 col 行 stride）
uniform int push_constant_1_12; // col_rows = IC*K*K

float load_x(int idx) {
    uint w = X[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}
void store_col(int idx, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(idx >> 1);
    if ((idx & 1) == 0) { atomicAnd(col[wi], 0xFFFF0000u); atomicOr(col[wi], h); }
    else                { atomicAnd(col[wi], 0x0000FFFFu); atomicOr(col[wi], h << 16); }
}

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
    int offset = push_constant_1_10;
    int count  = push_constant_1_11;
    int col_rows = push_constant_1_12;

    int c = int(gl_WorkGroupID.x) * 8 + int(gl_LocalInvocationID.x) + offset;
    int row = int(gl_WorkGroupID.y) * 8 + int(gl_LocalInvocationID.y);

    if (c >= offset + count || row >= col_rows) return;

    int b  = c / OH_OW;
    int hw = c % OH_OW;
    int oy = hw / OW;
    int ox = hw % OW;

    int ic = row / (K * K);
    int rem = row % (K * K);
    int ky = rem / K;
    int kx = rem % K;

    int in_y = oy * S + ky - P;
    int in_x = ox * S + kx - P;
    float v = 0.0;
    if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
        v = load_x(((b * IC + ic) * IH + in_y) * IW + in_x);
    }
    store_col(row * count + (c - offset), v);
}
)";

// Stage B: 共享内存分块 GEMM（fp16 变体）——结构与 fp32 版逐 token 对应；
// sW/sCol 共享内存保持 float（解包后分块），K 累加器 float（§6）
// binding: [0]=weight packed uint, [1]=col packed uint, [2]=bias packed uint, [3]=out packed uint
inline const char* k_conv2d_gemm_tiled_fp16_glsl = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(std430, binding = 0) buffer Weight { uint W[]; };
layout(std430, binding = 1) buffer Col { uint col[]; };
layout(std430, binding = 2) buffer Bias { uint bias[]; };
layout(std430, binding = 3) buffer Output { uint Y[]; };

uniform int push_constant_1_0;  // M = OC
uniform int push_constant_1_1;  // N = S_total（语义参考）
uniform int push_constant_1_2;  // Kdim = IC*K*K
uniform int push_constant_1_3;  // n_offset
uniform int push_constant_1_4;  // n_count（兼 col 行 stride）
uniform int push_constant_1_5;  // has_bias (0/1)
uniform int push_constant_1_6;  // OH*OW

shared float sW[8][8];
shared float sCol[8][8];

float load_w(int idx) {
    uint w = W[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}
float load_col(int idx) {
    uint w = col[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}
float load_bias(int idx) {
    uint w = bias[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}
void store_y(int idx, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(idx >> 1);
    if ((idx & 1) == 0) { atomicAnd(Y[wi], 0xFFFF0000u); atomicOr(Y[wi], h); }
    else                { atomicAnd(Y[wi], 0x0000FFFFu); atomicOr(Y[wi], h << 16); }
}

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

    int row = int(gl_WorkGroupID.x) * 8 + lx;
    int col_idx = int(gl_WorkGroupID.y) * 8 + ly + offset;

    bool row_ok = row < M;
    bool col_ok = col_idx < offset + count;
    float acc = 0.0;

    for (int kk = 0; kk < Kdim; kk += 8) {
        sW[lx][ly] = (row_ok && kk + ly < Kdim) ? load_w(row * Kdim + kk + ly) : 0.0;
        sCol[lx][ly] = (col_ok && kk + lx < Kdim) ? load_col((kk + lx) * count + (col_idx - offset)) : 0.0;
        barrier();

        for (int i = 0; i < 8; i++) {
            acc += sW[lx][i] * sCol[i][ly];
        }
        barrier();
    }

    if (row_ok && col_ok) {
        int b = col_idx / OH_OW;
        int hw = col_idx % OH_OW;
        float y = acc + (has_bias != 0 ? load_bias(row) : 0.0);
        store_y((b * M + row) * OH_OW + hw, y);
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Stage A: im2col 展开 HLSL（fp16 变体）——binding/push_constants 同 fp32 版
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_conv2d_im2col_fp16_hlsl = R"(
RWStructuredBuffer<uint> Xbuf : register(u0);
RWStructuredBuffer<uint> col_buf : register(u1);

cbuffer Im2colParams : register(b0) {
    int push_constant_1_0;   // IC
    int push_constant_1_1;   // K (kernel size)
    int push_constant_1_2;   // IH (input height)
    int push_constant_1_3;   // IW (input width)
    int push_constant_1_4;   // OH (output height)
    int push_constant_1_5;   // OW (output width)
    int push_constant_1_6;   // S (stride)
    int push_constant_1_7;   // P (padding)
    int push_constant_1_8;   // OH*OW
    int push_constant_1_9;   // S_total = N*OH*OW
    int push_constant_1_10;  // tile_offset
    int push_constant_1_11;  // tile_count
    int push_constant_1_12;  // col_rows = IC*K*K
    int push_constant_1_13;  // placeholder (alignment)
    int push_constant_1_14;  // placeholder (alignment)
    int push_constant_1_15;  // placeholder (alignment)
}

float load_x(int idx) {
    uint w = Xbuf[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_col(int idx, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)idx >> 1;
    if ((idx & 1) == 0) { InterlockedAnd(col_buf[wi], 0xFFFF0000u); InterlockedOr(col_buf[wi], h); }
    else                { InterlockedAnd(col_buf[wi], 0x0000FFFFu); InterlockedOr(col_buf[wi], h << 16); }
}

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
    int IC  = push_constant_1_0;
    int K   = push_constant_1_1;
    int IH  = push_constant_1_2;
    int IW  = push_constant_1_3;
    int OH  = push_constant_1_4;
    int OW  = push_constant_1_5;
    int S   = push_constant_1_6;
    int P   = push_constant_1_7;
    int OH_OW = push_constant_1_8;
    int offset = push_constant_1_10;
    int count  = push_constant_1_11;
    int col_rows = push_constant_1_12;

    int c = int(DTid.x) + offset;
    int row = int(DTid.y);

    if (c >= offset + count || row >= col_rows) return;

    int b  = c / OH_OW;
    int hw = c % OH_OW;
    int oy = hw / OW;
    int ox = hw % OW;

    int ic = row / (K * K);
    int rem = row % (K * K);
    int ky = rem / K;
    int kx = rem % K;

    int in_y = oy * S + ky - P;
    int in_x = ox * S + kx - P;
    float v = 0.0;
    if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
        v = load_x(((b * IC + ic) * IH + in_y) * IW + in_x);
    }
    store_col(row * count + (c - offset), v);
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Stage B: 共享内存分块 GEMM HLSL（fp16 变体）——结构与 fp32 版逐 token 对应
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_conv2d_gemm_tiled_fp16_hlsl = R"(
RWStructuredBuffer<uint> Wbuf    : register(u0);
RWStructuredBuffer<uint> col_buf : register(u1);
RWStructuredBuffer<uint> bias_buf: register(u2);
RWStructuredBuffer<uint> Ybuf    : register(u3);

cbuffer GEMMTiledParams : register(b0) {
    int push_constant_1_0;  // M = OC
    int push_constant_1_1;  // N = S_total
    int push_constant_1_2;  // Kdim = IC*K*K
    int push_constant_1_3;  // n_offset
    int push_constant_1_4;  // n_count
    int push_constant_1_5;  // has_bias (0/1)
    int push_constant_1_6;  // OH*OW
    int push_constant_1_7;  // placeholder (alignment)
}

groupshared float sW[8][8];
groupshared float sCol[8][8];

float load_w(int idx) {
    uint w = Wbuf[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_col(int idx) {
    uint w = col_buf[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_bias(int idx) {
    uint w = bias_buf[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_y(int idx, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)idx >> 1;
    if ((idx & 1) == 0) { InterlockedAnd(Ybuf[wi], 0xFFFF0000u); InterlockedOr(Ybuf[wi], h); }
    else                { InterlockedAnd(Ybuf[wi], 0x0000FFFFu); InterlockedOr(Ybuf[wi], h << 16); }
}

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
    int M    = push_constant_1_0;
    int N    = push_constant_1_1;
    int Kdim = push_constant_1_2;
    int offset = push_constant_1_3;
    int count  = push_constant_1_4;
    int has_bias = push_constant_1_5;
    int OH_OW = push_constant_1_6;

    int lx = int(DTid.x) & 7;
    int ly = int(DTid.y) & 7;

    int row = int(GroupID.x) * 8 + lx;
    int col_idx = int(GroupID.y) * 8 + ly + offset;

    bool row_ok = row < M;
    bool col_ok = col_idx < offset + count;
    float acc = 0.0;

    for (int kk = 0; kk < Kdim; kk += 8) {
        sW[lx][ly] = (row_ok && kk + ly < Kdim) ? load_w(row * Kdim + kk + ly) : 0.0;
        sCol[lx][ly] = (col_ok && kk + lx < Kdim) ? load_col((kk + lx) * count + (col_idx - offset)) : 0.0;
        GroupMemoryBarrierWithGroupSync();

        for (int i = 0; i < 8; i++) {
            acc += sW[lx][i] * sCol[i][ly];
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (row_ok && col_ok) {
        int b = col_idx / OH_OW;
        int hw = col_idx % OH_OW;
        float y = acc + (has_bias != 0 ? load_bias(row) : 0.0);
        store_y((b * M + row) * OH_OW + hw, y);
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// P6 阶段 B R2 · 路线 B 原生 half 计算变体（half 乘 + float 累加，C4/§6）
//
// 约定（全部 native 变体共用，本组不再重复）：
// - 存储格式与路线 A 完全一致：packed 2×half/uint32（unpack 入口、pack 出口
//   位置相同）；**只改中间乘法域**——A/B 操作数以原生 half 读入做乘，
//   K 维累加器（及共享内存分块和，若有）恒 float（C4 铁律）。
// - GL：`#extension GL_NV_gpu_shader5 : enable` + `float16_t` 乘（本轮 NV 路径；
//   EXT_float16/AMD 本机不可用，后补）。DX12：DXC cs_6_2 -enable-16bit-types
//   原生 `float16_t`（与路线 A f32tof16/f16tof32 手工打包、float 乘独立源码）。
// - cfg.name 一律独立 `_fp16_native` 后缀（set_shader 缓存键 name 优先）；
//   pick_shader 门 = native 源非空 ∧ 非 LEGACY ∧ 后端 native 可用（R1/R2 基建）。
// - 数值形态：half×half 乘积舍入到 half（2^-11 相对）再 widen 到 float 累加——
//   与路线 A（输入存储同 half、乘积 float 精确）差在乘积舍入一项，同量级。
// - OFF 轨（autocast=0）永不选中本组变体（C1 分支隔离）。
// ═══════════════════════════════════════════════════════════════════════════

// Stage A: im2col 展开（native 变体）——纯 half 搬运（§6 纯搬运：B 路线 half 逐点），
// 数值与路线 A 位级等价（half→float→half 往返精确）；binding/push_constants 同 fp32 版
inline const char* k_conv2d_im2col_fp16_native_glsl = R"(
#version 430
#extension GL_NV_gpu_shader5 : enable
layout(local_size_x = 8, local_size_y = 8) in;

layout(std430, binding = 0) buffer Input { uint X[]; };
layout(std430, binding = 1) buffer Col { uint col[]; };

uniform int push_constant_1_0;  // IC
uniform int push_constant_1_1;  // K (kernel size)
uniform int push_constant_1_2;  // IH (input height)
uniform int push_constant_1_3;  // IW (input width)
uniform int push_constant_1_4;  // OH (output height)
uniform int push_constant_1_5;  // OW (output width)
uniform int push_constant_1_6;  // S (stride)
uniform int push_constant_1_7;  // P (padding)
uniform int push_constant_1_8;  // OH*OW
uniform int push_constant_1_9;  // S_total（语义参考）
uniform int push_constant_1_10; // tile_offset
uniform int push_constant_1_11; // tile_count（兼 col 行 stride）
uniform int push_constant_1_12; // col_rows = IC*K*K

float16_t load_x(int idx) {
    uint w = X[idx >> 1];
    return float16_t(unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x);
}
void store_col(int idx, float16_t v) {
    uint h = packHalf2x16(vec2(float(v), 0.0)) & 0xFFFFu;
    uint wi = uint(idx >> 1);
    if ((idx & 1) == 0) { atomicAnd(col[wi], 0xFFFF0000u); atomicOr(col[wi], h); }
    else                { atomicAnd(col[wi], 0x0000FFFFu); atomicOr(col[wi], h << 16); }
}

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
    int offset = push_constant_1_10;
    int count  = push_constant_1_11;
    int col_rows = push_constant_1_12;

    int c = int(gl_WorkGroupID.x) * 8 + int(gl_LocalInvocationID.x) + offset;
    int row = int(gl_WorkGroupID.y) * 8 + int(gl_LocalInvocationID.y);

    if (c >= offset + count || row >= col_rows) return;

    int b  = c / OH_OW;
    int hw = c % OH_OW;
    int oy = hw / OW;
    int ox = hw % OW;

    int ic = row / (K * K);
    int rem = row % (K * K);
    int ky = rem / K;
    int kx = rem % K;

    int in_y = oy * S + ky - P;
    int in_x = ox * S + kx - P;
    float16_t v = float16_t(0.0);
    if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
        v = load_x(((b * IC + ic) * IH + in_y) * IW + in_x);
    }
    store_col(row * count + (c - offset), v);
}
)";

// Stage B: 共享内存分块 GEMM（native 变体）——sW/sCol 共享内存 float16_t（操作数
// 分块，非分块和）、K 累加器 acc 恒 float（C4）；内层 = half 乘 → widen → float 累加
inline const char* k_conv2d_gemm_tiled_fp16_native_glsl = R"(
#version 430
#extension GL_NV_gpu_shader5 : enable
layout(local_size_x = 8, local_size_y = 8) in;

layout(std430, binding = 0) buffer Weight { uint W[]; };
layout(std430, binding = 1) buffer Col { uint col[]; };
layout(std430, binding = 2) buffer Bias { uint bias[]; };
layout(std430, binding = 3) buffer Output { uint Y[]; };

uniform int push_constant_1_0;  // M = OC
uniform int push_constant_1_1;  // N = S_total（语义参考）
uniform int push_constant_1_2;  // Kdim = IC*K*K
uniform int push_constant_1_3;  // n_offset
uniform int push_constant_1_4;  // n_count（兼 col 行 stride）
uniform int push_constant_1_5;  // has_bias (0/1)
uniform int push_constant_1_6;  // OH*OW

shared float16_t sW[8][8];
shared float16_t sCol[8][8];

float16_t load_w(int idx) {
    uint w = W[idx >> 1];
    return float16_t(unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x);
}
float16_t load_col(int idx) {
    uint w = col[idx >> 1];
    return float16_t(unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x);
}
float load_bias(int idx) {
    uint w = bias[idx >> 1];
    return unpackHalf2x16((idx & 1) == 0 ? w : (w >> 16)).x;
}
void store_y(int idx, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(idx >> 1);
    if ((idx & 1) == 0) { atomicAnd(Y[wi], 0xFFFF0000u); atomicOr(Y[wi], h); }
    else                { atomicAnd(Y[wi], 0x0000FFFFu); atomicOr(Y[wi], h << 16); }
}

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

    int row = int(gl_WorkGroupID.x) * 8 + lx;
    int col_idx = int(gl_WorkGroupID.y) * 8 + ly + offset;

    bool row_ok = row < M;
    bool col_ok = col_idx < offset + count;
    float acc = 0.0;   // C4：K 维累加器恒 float

    for (int kk = 0; kk < Kdim; kk += 8) {
        sW[lx][ly] = (row_ok && kk + ly < Kdim) ? load_w(row * Kdim + kk + ly) : float16_t(0.0);
        sCol[lx][ly] = (col_ok && kk + lx < Kdim) ? load_col((kk + lx) * count + (col_idx - offset)) : float16_t(0.0);
        barrier();

        for (int i = 0; i < 8; i++) {
            // half 乘（float16_t×float16_t）→ widen float → float 累加（SM6.2/NV 标准形态）
            acc += float(sW[lx][i] * sCol[i][ly]);
        }
        barrier();
    }

    if (row_ok && col_ok) {
        int b = col_idx / OH_OW;
        int hw = col_idx % OH_OW;
        float y = acc + (has_bias != 0 ? load_bias(row) : 0.0);
        store_y((b * M + row) * OH_OW + hw, y);
    }
}
)";

// Stage A: im2col 展开 HLSL（native 变体，DXC cs_6_2）——纯 half 搬运，binding 同 fp32 版
inline const char* k_conv2d_im2col_fp16_native_hlsl = R"(
RWStructuredBuffer<uint> Xbuf : register(u0);
RWStructuredBuffer<uint> col_buf : register(u1);

cbuffer Im2colParams : register(b0) {
    int push_constant_1_0;   // IC
    int push_constant_1_1;   // K (kernel size)
    int push_constant_1_2;   // IH (input height)
    int push_constant_1_3;   // IW (input width)
    int push_constant_1_4;   // OH (output height)
    int push_constant_1_5;   // OW (output width)
    int push_constant_1_6;   // S (stride)
    int push_constant_1_7;   // P (padding)
    int push_constant_1_8;   // OH*OW
    int push_constant_1_9;   // S_total = N*OH*OW
    int push_constant_1_10;  // tile_offset
    int push_constant_1_11;  // tile_count
    int push_constant_1_12;  // col_rows = IC*K*K
    int push_constant_1_13;  // placeholder (alignment)
    int push_constant_1_14;  // placeholder (alignment)
    int push_constant_1_15;  // placeholder (alignment)
}

float16_t load_x(int idx) {
    uint w = Xbuf[idx >> 1];
    // packed half 位型 → float（精确）→ float16_t（精确，原值即 half）
    return (float16_t)f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_col(int idx, float16_t v) {
    uint h = f32tof16((float)v) & 0xFFFFu;   // float16_t → float 往返精确
    uint wi = (uint)idx >> 1;
    if ((idx & 1) == 0) { InterlockedAnd(col_buf[wi], 0xFFFF0000u); InterlockedOr(col_buf[wi], h); }
    else                { InterlockedAnd(col_buf[wi], 0x0000FFFFu); InterlockedOr(col_buf[wi], h << 16); }
}

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
    int IC  = push_constant_1_0;
    int K   = push_constant_1_1;
    int IH  = push_constant_1_2;
    int IW  = push_constant_1_3;
    int OH  = push_constant_1_4;
    int OW  = push_constant_1_5;
    int S   = push_constant_1_6;
    int P   = push_constant_1_7;
    int OH_OW = push_constant_1_8;
    int offset = push_constant_1_10;
    int count  = push_constant_1_11;
    int col_rows = push_constant_1_12;

    int c = int(DTid.x) + offset;
    int row = int(DTid.y);

    if (c >= offset + count || row >= col_rows) return;

    int b  = c / OH_OW;
    int hw = c % OH_OW;
    int oy = hw / OW;
    int ox = hw % OW;

    int ic = row / (K * K);
    int rem = row % (K * K);
    int ky = rem / K;
    int kx = rem % K;

    int in_y = oy * S + ky - P;
    int in_x = ox * S + kx - P;
    float16_t v = float16_t(0.0);
    if (in_y >= 0 && in_y < IH && in_x >= 0 && in_x < IW) {
        v = load_x(((b * IC + ic) * IH + in_y) * IW + in_x);
    }
    store_col(row * count + (c - offset), v);
}
)";

// Stage B: 共享内存分块 GEMM HLSL（native 变体，DXC cs_6_2）——groupshared
// float16_t 操作数分块、acc 恒 float；内层 half 乘 → widen → float 累加
inline const char* k_conv2d_gemm_tiled_fp16_native_hlsl = R"(
RWStructuredBuffer<uint> Wbuf    : register(u0);
RWStructuredBuffer<uint> col_buf : register(u1);
RWStructuredBuffer<uint> bias_buf: register(u2);
RWStructuredBuffer<uint> Ybuf    : register(u3);

cbuffer GEMMTiledParams : register(b0) {
    int push_constant_1_0;  // M = OC
    int push_constant_1_1;  // N = S_total
    int push_constant_1_2;  // Kdim = IC*K*K
    int push_constant_1_3;  // n_offset
    int push_constant_1_4;  // n_count
    int push_constant_1_5;  // has_bias (0/1)
    int push_constant_1_6;  // OH*OW
    int push_constant_1_7;  // placeholder (alignment)
}

groupshared float16_t sW[8][8];
groupshared float16_t sCol[8][8];

float16_t load_w(int idx) {
    uint w = Wbuf[idx >> 1];
    return (float16_t)f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float16_t load_col(int idx) {
    uint w = col_buf[idx >> 1];
    return (float16_t)f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_bias(int idx) {
    uint w = bias_buf[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_y(int idx, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)idx >> 1;
    if ((idx & 1) == 0) { InterlockedAnd(Ybuf[wi], 0xFFFF0000u); InterlockedOr(Ybuf[wi], h); }
    else                { InterlockedAnd(Ybuf[wi], 0x0000FFFFu); InterlockedOr(Ybuf[wi], h << 16); }
}

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
    int M    = push_constant_1_0;
    int N    = push_constant_1_1;
    int Kdim = push_constant_1_2;
    int offset = push_constant_1_3;
    int count = push_constant_1_4;
    int has_bias = push_constant_1_5;
    int OH_OW = push_constant_1_6;

    int lx = int(DTid.x) & 7;
    int ly = int(DTid.y) & 7;

    int row = int(GroupID.x) * 8 + lx;
    int col_idx = int(GroupID.y) * 8 + ly + offset;

    bool row_ok = row < M;
    bool col_ok = col_idx < offset + count;
    float acc = 0.0;   // C4：K 维累加器恒 float

    for (int kk = 0; kk < Kdim; kk += 8) {
        sW[lx][ly] = (row_ok && kk + ly < Kdim) ? load_w(row * Kdim + kk + ly) : float16_t(0.0);
        sCol[lx][ly] = (col_ok && kk + lx < Kdim) ? load_col((kk + lx) * count + (col_idx - offset)) : float16_t(0.0);
        GroupMemoryBarrierWithGroupSync();

        for (int i = 0; i < 8; i++) {
            // half 乘（float16_t×float16_t）→ widen float → float 累加（SM6.2 标准形态）
            acc += (float)(sW[lx][i] * sCol[i][ly]);
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (row_ok && col_ok) {
        int b = col_idx / OH_OW;
        int hw = col_idx % OH_OW;
        float y = acc + (has_bias != 0 ? load_bias(row) : 0.0);
        store_y((b * M + row) * OH_OW + hw, y);
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// T14：native half 32×32 寄存器分块 GEMM（DX12 HLSL，cs_6_2）
//
// 动机：8×8/每线程 1 输出的 fp16 GEMM（上一段）每个 K=8 tile 只有 8 次 FMA 却要
// 2 次 barrier，且 W/col 的共享内存读取没有复用；T13 实测 fp16 路线比 fp32 慢
// 2.5×，其中前向 GEMM 的分块差距是主因之一。本变体沿用已在 fp32 验证过的
// 32×32 分块（每线程 4×4 输出，累加序保持 K 升序），只把操作数域换成 float16_t、
// 累加器保持 float（C4 铁律：K 维累加恒 float）。
// 分块几何与 fp32 的 k_conv2d_gemm_tiled_hlsl 逐项同构（同一套 dispatch 公式）。
// name 含 `_fp16_native` ⇒ compute 阶段走 DXC cs_6_2 -enable-16bit-types。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_conv2d_gemm_tiled32_fp16_native_hlsl = R"(
RWStructuredBuffer<uint> Wbuf    : register(u0);
RWStructuredBuffer<uint> col_buf : register(u1);
RWStructuredBuffer<uint> bias_buf: register(u2);
RWStructuredBuffer<uint> Ybuf    : register(u3);

cbuffer GEMMTiled32Fp16Params : register(b0) {
    int push_constant_1_0;  // M = OC
    int push_constant_1_1;  // N = S_total（仅语义参考）
    int push_constant_1_2;  // Kdim = IC*K*K
    int push_constant_1_3;  // n_offset
    int push_constant_1_4;  // n_count（兼 col 行 stride）
    int push_constant_1_5;  // has_bias (0/1)
    int push_constant_1_6;  // OH*OW
    int push_constant_1_7;  // placeholder (alignment)
}

groupshared float16_t sW[32][8];
groupshared float16_t sCol[8][32];

float16_t load_w(int idx) {
    uint w = Wbuf[idx >> 1];
    return (float16_t)f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float16_t load_col(int idx) {
    uint w = col_buf[idx >> 1];
    return (float16_t)f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
float load_bias(int idx) {
    uint w = bias_buf[idx >> 1];
    return f16tof32(((idx & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_y(int idx, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)idx >> 1;
    if ((idx & 1) == 0) { InterlockedAnd(Ybuf[wi], 0xFFFF0000u); InterlockedOr(Ybuf[wi], h); }
    else                { InterlockedAnd(Ybuf[wi], 0x0000FFFFu); InterlockedOr(Ybuf[wi], h << 16); }
}

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
    int M    = push_constant_1_0;
    int Kdim = push_constant_1_2;
    int offset = push_constant_1_3;
    int count  = push_constant_1_4;
    int has_bias = push_constant_1_5;
    int OH_OW = push_constant_1_6;
    int Nlimit = offset + count;

    int lx = int(DTid.x) & 7;
    int ly = int(DTid.y) & 7;
    int row_base = int(GroupID.x) * 32;
    int col_base = int(GroupID.y) * 32 + offset;

    float acc[4][4];
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) acc[i][j] = 0.0;
    }

    for (int kk = 0; kk < Kdim; kk += 8) {
        for (int t = 0; t < 4; ++t) {
            int r = t * 8 + ly;
            int grow = row_base + r;
            int gk = kk + lx;
            sW[r][lx] = (grow < M && gk < Kdim) ? load_w(grow * Kdim + gk)
                                               : float16_t(0.0);
        }
        for (int t = 0; t < 4; ++t) {
            int e = t * 64 + ly * 8 + lx;
            int r = e >> 5;
            int c = e & 31;
            int gcol = col_base + c;
            sCol[r][c] = (gcol < Nlimit && kk + r < Kdim)
                             ? load_col((kk + r) * count + int(GroupID.y) * 32 + c)
                             : float16_t(0.0);
        }
        GroupMemoryBarrierWithGroupSync();

        for (int k = 0; k < 8; ++k) {
            for (int i = 0; i < 4; ++i) {
                float16_t wv = sW[lx * 4 + i][k];
                for (int j = 0; j < 4; ++j) {
                    acc[i][j] += (float)(wv * sCol[k][ly * 4 + j]);
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }

    for (int i = 0; i < 4; ++i) {
        int row = row_base + lx * 4 + i;
        if (row >= M) continue;
        float bv = (has_bias != 0) ? load_bias(row) : 0.0;
        for (int j = 0; j < 4; ++j) {
            int col_idx = col_base + ly * 4 + j;
            if (col_idx >= Nlimit) continue;
            int b = col_idx / OH_OW;
            int hw = col_idx % OH_OW;
            store_y((b * M + row) * OH_OW + hw, acc[i][j] + bv);
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════════
// T5 A/B 对照：改动前的 8×8 分块 GEMM（每线程 1 输出）。fp32 专用；由
// MYLIB_V3_CONV_GEMM8=1 选择（缺省走上面 32×32 版）。保留原实现逐行不变，
// 用于同窗配对 A/B 判定 32×32 分块在各形状上的净收益；选定后由调用侧固定。
// ═══════════════════════════════════════════════════════════════════════════════
inline const char* k_conv2d_gemm_tiled8_glsl = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(std430, binding = 0) buffer Weight { float W[]; };
layout(std430, binding = 1) buffer Col { float col[]; };
layout(std430, binding = 2) buffer Bias { float bias[]; };
layout(std430, binding = 3) buffer Output { float Y[]; };

uniform int push_constant_1_0;  // M = OC
uniform int push_constant_1_1;  // N = S_total（仅语义参考）
uniform int push_constant_1_2;  // Kdim = IC*K*K
uniform int push_constant_1_3;  // n_offset
uniform int push_constant_1_4;  // n_count（兼 col 行 stride）
uniform int push_constant_1_5;  // has_bias (0/1)
uniform int push_constant_1_6;  // OH*OW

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

    int row = int(gl_WorkGroupID.x) * 8 + lx;
    int col_idx = int(gl_WorkGroupID.y) * 8 + ly + offset;

    bool row_ok = row < M;
    bool col_ok = col_idx < offset + count;
    float acc = 0.0;

    for (int kk = 0; kk < Kdim; kk += 8) {
        sW[lx][ly] = (row_ok && kk + ly < Kdim) ? W[row * Kdim + kk + ly] : 0.0;
        sCol[lx][ly] = (col_ok && kk + lx < Kdim) ? col[(kk + lx) * count + (col_idx - offset)] : 0.0;
        barrier();

        for (int i = 0; i < 8; i++) {
            acc += sW[lx][i] * sCol[i][ly];
        }
        barrier();
    }

    if (row_ok && col_ok) {
        int b = col_idx / OH_OW;
        int hw = col_idx % OH_OW;
        Y[(b * M + row) * OH_OW + hw] = acc + (has_bias != 0 ? bias[row] : 0.0);
    }
}
)";

inline const char* k_conv2d_gemm_tiled8_hlsl = R"(
RWStructuredBuffer<float> Wbuf    : register(u0);
RWStructuredBuffer<float> col_buf : register(u1);
RWStructuredBuffer<float> bias_buf: register(u2);
RWStructuredBuffer<float> Ybuf    : register(u3);

cbuffer GEMMTiled8Params : register(b0) {
    int push_constant_1_0;  // M
    int push_constant_1_1;  // N（语义参考）
    int push_constant_1_2;  // Kdim
    int push_constant_1_3;  // n_offset
    int push_constant_1_4;  // n_count
    int push_constant_1_5;  // has_bias
    int push_constant_1_6;  // OH*OW
    int push_constant_1_7;  // placeholder (alignment)
}

groupshared float sW[8][8];
groupshared float sCol[8][8];

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID, uint3 GroupID : SV_GroupID) {
    int M    = push_constant_1_0;
    int N    = push_constant_1_1;
    int Kdim = push_constant_1_2;
    int offset = push_constant_1_3;
    int count  = push_constant_1_4;
    int has_bias = push_constant_1_5;
    int OH_OW = push_constant_1_6;

    int lx = int(DTid.x) & 7;
    int ly = int(DTid.y) & 7;

    int row = int(GroupID.x) * 8 + lx;
    int col_idx = int(GroupID.y) * 8 + ly + offset;

    bool row_ok = row < M;
    bool col_ok = col_idx < offset + count;
    float acc = 0.0;

    for (int kk = 0; kk < Kdim; kk += 8) {
        sW[lx][ly] = (row_ok && kk + ly < Kdim) ? Wbuf[row * Kdim + kk + ly] : 0.0;
        sCol[lx][ly] = (col_ok && kk + lx < Kdim) ? col_buf[(kk + lx) * count + (col_idx - offset)] : 0.0;
        GroupMemoryBarrierWithGroupSync();

        for (int i = 0; i < 8; i++) {
            acc += sW[lx][i] * sCol[i][ly];
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (row_ok && col_ok) {
        int b = col_idx / OH_OW;
        int hw = col_idx % OH_OW;
        Ybuf[(b * M + row) * OH_OW + hw] = acc + (has_bias != 0 ? bias_buf[row] : 0.0);
    }
}
)";

} // namespace AI::neural_network::gpu::shaders

