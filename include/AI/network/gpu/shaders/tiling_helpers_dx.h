#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Tiling Helpers — SplitTensor / ConcatTiles / CopyTensor / FillZero（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 tiling_helpers_gl.h 的 SPLIT_TENSOR_BY_CHANNELS_GL / CONCAT_TILES_GL /
// COPY_TENSOR_GL / FILL_ZERO_GL 一一对应。均为 256 线程逐元素操作。
//
// push_constants（cbuffer，16 字节对齐，字段不足 4 的倍数时补 padding）：
//   SPLIT_TENSOR_BY_CHANNELS: [0]=total_elements [1]=channels
//     [2]=elements_per_channel [3]=start_channel [4]=num_channels（补 3 个 padding）
//   CONCAT_TILES: [0]=tile0_size [1]=tile1_size [2]=total_output（补 1 个 padding）
//   COPY_TENSOR:  [0]=element_count（补 3 个 padding）
//   FILL_ZERO:    [0]=element_count（补 3 个 padding）
//
// 【HLSL 约束】见 shader_registry.h 头部：RWStructuredBuffer register(uN)、
// cbuffer register(b0)、SV_DispatchThreadID。

// ═══════════════ SplitTensorByChannels ═══════════════
// binding: [0]=data_in, [1]=data_out
// 从第 start_channel 个通道起，复制 num_channels 个通道到输出（每通道 elements_per_channel 元素）。
inline const char* SPLIT_TENSOR_BY_CHANNELS_DX = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer SplitTensorParams : register(b0) {
    int total_elements;
    int channels;
    int elements_per_channel;
    int start_channel;
    int num_channels;
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int idx = int(tid.x);
    if (idx >= num_channels * elements_per_channel) return;

    int local_c = idx / elements_per_channel;
    int spatial = idx % elements_per_channel;
    int src_c = start_channel + local_c;
    int src_idx = src_c * elements_per_channel + spatial;

    if (src_idx < total_elements) {
        data_out[idx] = data_in[src_idx];
    }
}
)";

// ═══════════════ ConcatTiles ═══════════════
// binding: [0]=tile0, [1]=tile1, [2]=data_out
// 将 tile0 与 tile1 首尾相接写入 data_out（总长 total_output）。
inline const char* CONCAT_TILES_DX = R"(
RWStructuredBuffer<float> tile0 : register(u0);
RWStructuredBuffer<float> tile1 : register(u1);
RWStructuredBuffer<float> data_out : register(u2);

cbuffer ConcatTilesParams : register(b0) {
    int tile0_size;
    int tile1_size;
    int total_output;
    int padding0;
};

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int idx = int(tid.x);
    if (idx >= total_output) return;

    if (idx < tile0_size) {
        data_out[idx] = tile0[idx];
    } else if (idx < tile0_size + tile1_size) {
        data_out[idx] = tile1[idx - tile0_size];
    }
}
)";

// ═══════════════ CopyTensor ═══════════════
// binding: [0]=src, [1]=dst
// 将 src 前 element_count 个元素复制到 dst。
inline const char* COPY_TENSOR_DX = R"(
RWStructuredBuffer<float> src : register(u0);
RWStructuredBuffer<float> dst : register(u1);

cbuffer CopyTensorParams : register(b0) {
    int element_count;
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int idx = int(tid.x);
    if (idx < element_count) {
        dst[idx] = src[idx];
    }
}
)";

// ═══════════════ FillZero ═══════════════
// binding: [0]=data
// 将 data 前 element_count 个元素清零。
inline const char* FILL_ZERO_DX = R"(
RWStructuredBuffer<float> data : register(u0);

cbuffer FillZeroParams : register(b0) {
    int element_count;
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int idx = int(tid.x);
    if (idx < element_count) {
        data[idx] = 0.0;
    }
}
)";

} // namespace AI::network::gpu::shaders
