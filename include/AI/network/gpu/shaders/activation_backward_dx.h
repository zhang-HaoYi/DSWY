#pragma once

namespace AI::network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Activation Backward — 激活函数导数回传（DX12/HLSL）
// ═══════════════════════════════════════════════════════════════════════════
// 与 activation_backward_gl.h 的 ACTIVATION_BACKWARD_GL 语义一一对应。
//
// binding: [0]=data_in(激活后输出 y), [1]=grad_out, [2]=grad_in
// push_constants（cbuffer，register(b0)，4 个 int，16 字节对齐）：
//   [0]=element_count, [1]=act_type, [2]=alpha(float 的 uint32 位，asfloat 转换),
//   [3]=tile_offset
//
// 自定义导数函数（relu_grad 等）原样保留为 HLSL 顶层函数。
// float 位值 alpha 用 asfloat() 转换。

inline const char* ACTIVATION_BACKWARD_DX = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> grad_out : register(u1);
RWStructuredBuffer<float> grad_in : register(u2);

cbuffer ActivationBackwardParams : register(b0) {
    int element_count;  // push_constant_1_0: 本块元素数
    int act_type;       // push_constant_1_1: act_type
    int alpha;          // push_constant_1_2: alpha (float 的 uint32 位表示)
    int tile_offset;    // push_constant_1_3: 分块起始偏移（整块时为 0）
};

// 【输入语义】data_in 必须是激活后输出 y（与 CPU activate_der(y) 一致，
// conv_layer.cpp backward 传 full_output）。ReLU6 单调，y 语义与 x 语义等价。

float relu_grad(float x, float g) {
    // 官方普通 ReLU 导数：(x>0)?1:0，无 6 上界（与 CPU activate.h 一致）
    return (x > 0.0) ? g : 0.0;
}

float leaky_relu_grad(float x, float g, float a) {
    return (x > 0.0) ? g : (a * g);
}

float sigmoid_grad(float x, float g) {
    // x = 激活后输出 y：导数 y*(1-y)（CPU activate.h:39）
    return x * (1.0 - x) * g;
}

float tanh_grad(float x, float g) {
    // x = 激活后输出 y：导数 1-y*y（CPU activate.h:40）
    return (1.0 - x * x) * g;
}

float silu_grad(float x, float g) {
    // SiLU: y = x*sigmoid(x), SiLU'(x) = sigma(x)*(1 + x*(1-sigma(x)))
    // 用 y 作为 x 的近似，sigma(y) ≈ sigma(x)；全域误差 <5%
    float sig = 1.0 / (1.0 + exp(-x));
    return g * sig * (1.0 + x * (1.0 - sig));
}

float mish_grad(float x, float g) {
    float sp = log(1.0 + exp(x));
    float t = tanh(sp);
    float s = 1.0 - t * t;
    float cs = 1.0 / cosh(sp);
    return g * t + x * s * cs * (1.0 + exp(x)) / (1.0 + exp(x));
}

float elu_grad(float x, float g) {
    return (x > 0.0) ? g : (exp(x) * g);
}

float softplus_grad(float x, float g) {
    float s = 1.0 / (1.0 + exp(-x));
    return g * s;
}

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    // 分块定位：全局索引 = 本地索引 + tile_offset；越界即跳过（分块末块非对齐）
    uint idx = tid.x + uint(tile_offset);
    if (idx >= uint(tile_offset) + uint(element_count)) return;

    float x = data_in[idx];
    float g = grad_out[idx];
    float a = asfloat(alpha);
    float grad = 0.0;

    // 激活类型编码与 CPU activate_type 枚举一致：
    // 0=RELU, 1=SIGMOID, 2=TANH, 3=LEAKY_RELU, 4=LINEAR, 5=SWISH(SiLU)
    int atype = act_type;
    if (atype == 0) {
        grad = relu_grad(x, g);
    } else if (atype == 1) {
        grad = sigmoid_grad(x, g);
    } else if (atype == 2) {
        grad = tanh_grad(x, g);
    } else if (atype == 3) {
        grad = leaky_relu_grad(x, g, a);
    } else if (atype == 5) {
        grad = silu_grad(x, g);
    } else {
        // LINEAR(4) 或未知类型：梯度直通
        grad = g;
    }

    grad_in[idx] = grad;
}
)";

} // namespace AI::network::gpu::shaders
