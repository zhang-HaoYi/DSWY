#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Pool Backward — MaxPool / AvgPool 梯度回传（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 pool_backward_gl.h 的两个常量语义一一对应。
//
// push_constants（cbuffer，register(b0)，16 字节对齐，全部 int）：
//   字段顺序与 GL push_constant_1_N 的 N 顺序一致；9 个实际字段，
//   末尾补 3 个 padding 到 12（4 的倍数）。

// ═══════════════════════════════════════════════════════════════════════════
// MaxPool Backward — argmax 梯度回传
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=data_in(输入，argmax 定位用), [1]=grad_out, [2]=grad_in
// push_constants（9 个 int + 3 padding）：
//   [0]=channels, [1]=height, [2]=width, [3]=pool_size, [4]=stride,
//   [5]=out_height, [6]=out_width, [7]=grad_in_size, [8]=channel_offset
//
// 注：grad_in[max_idx] += ... 为常规读写（与 GL 非原子 += 语义一致）；
//     stride 与 pool_size 相等时窗口不重叠、无写冲突。

inline const char* MAXPOOL_BACKWARD_DX = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> grad_out : register(u1);
RWStructuredBuffer<float> grad_in : register(u2);

cbuffer MaxPoolBackwardParams : register(b0) {
    int channels;         // push_constant_1_0: 全局通道总数
    int height;           // push_constant_1_1: H
    int width;            // push_constant_1_2: W
    int pool_size;        // push_constant_1_3: pool_size
    int stride;           // push_constant_1_4: stride
    int out_height;       // push_constant_1_5: out_height
    int out_width;        // push_constant_1_6: out_width
    int grad_in_size;     // push_constant_1_7: grad_in_size
    int channel_offset;   // push_constant_1_8: 分块起始通道（整块为 0）
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int out_x = int(tid.x);
    int out_y = int(tid.y);
    int c = int(tid.z) + channel_offset;  // 全局通道（分块偏移）

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    // same padding：必须与 forward 池化 `in = out*S + ky - pad` 窗口语义一致，
    // 否则 argmax 定位错位 → 梯度写错位置。pad = pool_size/2。
    int pad = pool_size / 2;

    float max_val = -1e38;
    int max_idx = -1;

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py - pad;
            int in_x = out_x * stride + px - pad;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                if (data_in[in_idx] > max_val) {
                    max_val = data_in[in_idx];
                    max_idx = in_idx;
                }
            }
        }
    }

    int go_idx = (c * out_height + out_y) * out_width + out_x;
    if (max_idx >= 0 && max_idx < grad_in_size) {
        grad_in[max_idx] += grad_out[go_idx];
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// AvgPool Backward — 梯度均匀分摊
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=grad_out, [1]=grad_in
// push_constants（9 个 int + 3 padding，同 MaxPool）

inline const char* AVGPOOL_BACKWARD_DX = R"(
RWStructuredBuffer<float> grad_out : register(u0);
RWStructuredBuffer<float> grad_in : register(u1);

cbuffer AvgPoolBackwardParams : register(b0) {
    int channels;         // push_constant_1_0: 全局通道总数
    int height;           // push_constant_1_1: H
    int width;            // push_constant_1_2: W
    int pool_size;        // push_constant_1_3: pool_size
    int stride;           // push_constant_1_4: stride
    int out_height;       // push_constant_1_5: out_height
    int out_width;        // push_constant_1_6: out_width
    int grad_in_size;     // push_constant_1_7: grad_in_size
    int channel_offset;   // push_constant_1_8: 分块起始通道（整块为 0）
    int padding0;
    int padding1;
    int padding2;
};

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int out_x = int(tid.x);
    int out_y = int(tid.y);
    int c = int(tid.z) + channel_offset;  // 全局通道（分块偏移）

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    // same padding：与 forward 池化窗口语义一致
    int pad = pool_size / 2;

    int count = 0;
    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py - pad;
            int in_x = out_x * stride + px - pad;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                count++;
            }
        }
    }

    if (count == 0) return;

    float grad_val = grad_out[(c * out_height + out_y) * out_width + out_x] / float(count);

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py - pad;
            int in_x = out_x * stride + px - pad;
            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                if (in_idx >= 0 && in_idx < grad_in_size) {
                    grad_in[in_idx] += grad_val;
                }
            }
        }
    }
}
)";

} // namespace AI::network::gpu::shaders
