#pragma once

namespace AI::network::gpu::shaders {

// 【约束】uniform 必须命名为 push_constant_1_N，且全部为 int 类型
// 详见 shader_registry.h 头部注释

// 重建 BN 输出（Activation 输入）：bn_out = gamma * normalized + beta
// binding: [0]=normalized(B,C,H,W), [1]=gamma(C), [2]=beta(C), [3]=output(B,C,H,W)
// push_constants: [0]=C, [1]=element_count, [2]=spatial_size(H*W)
// 布局说明：normalized 为 [B*C*H*W]，channel f = (idx / spatial) % C

inline const char* BN_OUTPUT_GL = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Normalized { float data_norm[]; };
layout(std430, binding = 1) buffer Gamma { float gamma[]; };
layout(std430, binding = 2) buffer Beta { float beta[]; };
layout(std430, binding = 3) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // C (num_features)
uniform int push_constant_1_1; // element_count (B*C*H*W)
uniform int push_constant_1_2; // spatial_size (H*W)

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(push_constant_1_1)) return;

    int f = (int(idx) / push_constant_1_2) % push_constant_1_0;
    data_out[idx] = gamma[f] * data_norm[idx] + beta[f];
}
)";

} // namespace AI::network::gpu::shaders
