#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Backward — im2col融合 + shared memory tiling（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 conv2d_backward_gl.h 的三个常量语义一一对应。
//
// binding: 每个常量独立声明（见各常量注释），与 dispatcher descriptor_binding 序号一致
// push_constants（cbuffer，register(b0)，16 字节对齐，全部 int）：
//   字段顺序与 GL push_constant_1_N 的 N 顺序一致；跳号按 N 完整覆盖。
//
// 【HLSL 约束】见 shader_registry.h 头部：RWStructuredBuffer register(uN)、
// cbuffer register(b0)、SV_DispatchThreadID / SV_GroupThreadID / SV_GroupID、
// groupshared + GroupMemoryBarrierWithGroupSync、asfloat 位转换。

// ═══════════════════════════════════════════════════════════════════════════
// Mode 0: grad_input — C[IC, OH*OW] = W^T[IC, OC*K*K] × G[OC, OH*OW]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=W(OC,IC,K,K), [1]=G(OC,OH,OW), [2]=C(IC,OH*OW)
// push_constants（12 个 int）：
//   [0]=IC, [1]=OC, [2]=K, [3]=OH, [4]=OW, [5]=OC*K*K(KK，本模式未用),
//   [6]=S(stride), [7]=P(padding), [8]=IH, [9]=IW,
//   [10]=ic_tile_count（本块 IC 行数）, [11]=ic_offset（IC 行起始偏移）

inline const char* CONV2D_BACKWARD_INPUT_DX = R"(
RWStructuredBuffer<float> W : register(u0);
RWStructuredBuffer<float> G : register(u1);
RWStructuredBuffer<float> C : register(u2);

cbuffer Conv2dBackwardInputParams : register(b0) {
    int ic;             // push_constant_1_0: IC
    int oc;             // push_constant_1_1: OC
    int k;              // push_constant_1_2: K
    int oh;             // push_constant_1_3: OH
    int ow;             // push_constant_1_4: OW
    int kk;             // push_constant_1_5: OC*K*K（本模式未使用）
    int s;              // push_constant_1_6: S (stride)
    int p;              // push_constant_1_7: P (padding)
    int ih;             // push_constant_1_8: IH (input height)
    int iw;             // push_constant_1_9: IW (input width)
    int ic_tile_count;  // push_constant_1_10: 本块 IC 行数
    int ic_offset;      // push_constant_1_11: IC 行起始偏移
};

[numthreads(16, 16, 1)]
void main(uint3 gtid : SV_GroupThreadID, uint3 gid : SV_GroupID) {
    int tx = int(gtid.x);
    int ty = int(gtid.y);
    // 必须用 gid（gl_WorkGroupID）：tid 已含本地偏移，再乘 16 会索引跳跃
    int gx = int(gid.x);
    int gy = int(gid.y);

    int OH_OW = oh * ow;
    int IH_IW = ih * iw;

    int col = gx * 16 + tx;                // 列索引: 输入空间位置 IH*IW
    int row = ic_offset + gy * 16 + ty;    // 行索引: 全局 IC（分块偏移）

    if (row >= ic_offset + ic_tile_count || col >= IH_IW) return;

    int ih_ = col / iw;
    int iw_ = col % iw;

    // col2im 融合：C[ic][ih][iw] = sum_{oc,ky,kx} W[oc][ic][ky][kx] * G[oc][oh][ow]
    // 其中 oh=(ih+P-ky)/S、ow=(iw+P-kx)/S（需整除且越界）；K=1/S=1/P=0 时退化为
    // 原"同位" GEMM。注意：B=1 语义（batch 维度为已知限制，与既有 shader 一致）。
    float acc = 0.0;
    for (int ky = 0; ky < k; ++ky) {
        int t = ih_ + p - ky;
        if (t < 0 || (t % s) != 0) continue;
        int oh_ = t / s;
        if (oh_ >= oh) continue;
        for (int kx = 0; kx < k; ++kx) {
            int u = iw_ + p - kx;
            if (u < 0 || (u % s) != 0) continue;
            int ow_ = u / s;
            if (ow_ >= ow) continue;
            for (int oc_ = 0; oc_ < oc; ++oc_) {
                float w = W[((oc_ * ic + row) * k + ky) * k + kx];
                acc += w * G[oc_ * OH_OW + oh_ * ow + ow_];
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
// push_constants（12 个 int）：
//   [0]=OC(M), [1]=IC, [2]=K, [3]=OH, [4]=OW, [5]=IC*K*K(N, 列维度),
//   [6]=S(stride), [7]=P(padding), [8]=IH, [9]=IW,
//   [10]=n_tile_count（本块列数）, [11]=n_offset（列起始偏移）
//
// im2col融合: iXT[n][flat_k] = X[ic][oy*S+ky-P][ox*S+kx-P]（含边界检查）

inline const char* CONV2D_BACKWARD_WEIGHTS_DX = R"(
RWStructuredBuffer<float> G : register(u0);
RWStructuredBuffer<float> X : register(u1);
RWStructuredBuffer<float> dW : register(u2);

cbuffer Conv2dBackwardWeightsParams : register(b0) {
    int m;             // push_constant_1_0: OC (M)
    int ic;            // push_constant_1_1: IC
    int k;             // push_constant_1_2: K
    int oh;            // push_constant_1_3: OH
    int ow;            // push_constant_1_4: OW
    int n;             // push_constant_1_5: IC*K*K (N, 列维度)
    int s;             // push_constant_1_6: S (stride)
    int p;             // push_constant_1_7: P (padding)
    int ih;            // push_constant_1_8: IH (input height)
    int iw;            // push_constant_1_9: IW (input width)
    int n_tile_count;  // push_constant_1_10: 本块列数
    int n_offset;      // push_constant_1_11: 列起始偏移
};

groupshared float sA[16][16];
groupshared float sB[16][16];

[numthreads(16, 16, 1)]
void main(uint3 gtid : SV_GroupThreadID, uint3 gid : SV_GroupID) {
    int tx = int(gtid.x);
    int ty = int(gtid.y);
    // 同 grad_input：必须用 gid，避免与本地偏移重复累加
    int gx = int(gid.x);
    int gy = int(gid.y);

    int OH_OW = oh * ow;
    int KK = OH_OW;               // GEMM的K维度 = OH*OW

    int col = n_offset + gx * 16 + tx;  // 列索引: 全局 IC*K*K（分块偏移）
    int row = gy * 16 + ty;             // 行索引: OC 范围

    float acc = 0.0;
    int numTiles = (KK + 16 - 1) / 16;

    for (int t = 0; t < numTiles; t++) {
        int kk = t * 16;

        // sA[ty][tx] = G^T[row][kk+tx] = G[row][kk+tx]（G按行存储）
        sA[ty][tx] = 0.0;
        int hw_a = kk + tx;
        if (row < m && hw_a < KK) {
            sA[ty][tx] = G[row * KK + hw_a];
        }

        // sB[ty][tx] = im2col_X_T[kk+ty][col]
        // im2col融合: iXT[n][flat_k] = X[ic][in_y][in_x]
        sB[ty][tx] = 0.0;
        int hw_b = kk + ty;
        if (col < n_offset + n_tile_count && hw_b < KK) {
            int ic_ = col / (k * k);
            int rem = col % (k * k);
            int ky  = rem / k;
            int kx  = rem % k;
            int oy  = hw_b / ow;
            int ox  = hw_b % ow;
            int in_y = oy * s + ky - p;
            int in_x = ox * s + kx - p;
            if (in_y >= 0 && in_y < ih && in_x >= 0 && in_x < iw) {
                sB[ty][tx] = X[(ic_ * ih + in_y) * iw + in_x];
            }
        }

        GroupMemoryBarrierWithGroupSync();
        for (int kk2 = 0; kk2 < 16; kk2++) {
            acc += sA[ty][kk2] * sB[kk2][tx];
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (row < m && col < n_offset + n_tile_count) {
        dW[row * n + col] = acc;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Mode 2: grad_bias — db[OC] = sum_oy_ox(G[oc,oy,ox])
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=G(OC,OH,OW), [1]=db(OC)
// push_constants（4 个 int）：
//   [0]=OC, [1]=OH, [2]=OW, [3]=batch*OH*OW

inline const char* CONV2D_BACKWARD_BIAS_DX = R"(
RWStructuredBuffer<float> G : register(u0);
RWStructuredBuffer<float> db : register(u1);

cbuffer Conv2dBackwardBiasParams : register(b0) {
    int oc_count;       // push_constant_1_0: OC
    int out_height;     // push_constant_1_1: OH
    int out_width;      // push_constant_1_2: OW
    int total_elements; // push_constant_1_3: batch*OH*OW
};

groupshared float partial[256];

[numthreads(256, 1, 1)]
void main(uint3 gtid : SV_GroupThreadID, uint3 gid : SV_GroupID) {
    uint oc = gid.x;
    uint tid = gtid.x;
    uint OC = uint(oc_count);
    uint OH_OW = uint(out_height) * uint(out_width);
    uint total = uint(total_elements);

    if (oc >= OC) return;

    // 实际布局 G[(b*OC + oc)*OH_OW + hw]（NCHW），按 [b][hw] 遍历累加
    float sum = 0.0;
    for (uint i = tid; i < total; i += 256u) {
        uint b = i / OH_OW;
        uint hw = i % OH_OW;
        sum += G[(b * OC + oc) * OH_OW + hw];
    }

    partial[tid] = sum;
    GroupMemoryBarrierWithGroupSync();

    for (uint s = 128u; s > 0u; s >>= 1u) {
        if (tid < s) {
            float a = partial[tid];
            float b = partial[tid + s];
            partial[tid] = a + b;
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (tid == 0u) {
        db[oc] = partial[0];
    }
}
)";

// ── 向后兼容 ──
inline const char* CONV2D_BACKWARD_DX = CONV2D_BACKWARD_INPUT_DX;

} // namespace AI::network::gpu::shaders
