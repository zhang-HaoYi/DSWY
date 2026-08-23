// shader_registry.h - 着色器注册表（双后端：GLSL / HLSL）
//
// ═══════════════════════════════════════════════════════════════════════════
// 【重要约束 · GLSL 路径】GL 计算着色器 uniform 必须遵循以下命名规则：
//
// 1. uniform 名称必须为 push_constant_1_N（N=0,1,2,...）格式
//    原因：gl_command.h 的 set_compute_root_constants 通过
//    glGetUniformLocation(program, "push_constant_1_N") 查找 uniform
//    如果命名不匹配，uniform 值永远为 0，着色器无效
//
// 2. 所有 uniform 必须声明为 int 类型（即使语义上是 float）
//    原因：set_compute_root_constants 内部只调用 glProgramUniform1i
//    float 值应在 shader 内用 intBitsToFloat() 转换
//
// 3. push_constants 向量的传递顺序：
//    dispatcher 的 push_constants[0] → push_constant_1_0
//    push_constants[1] → push_constant_1_1，依此类推
//
// ═══════════════════════════════════════════════════════════════════════════
// 【重要约束 · HLSL 路径】DX12 计算着色器必须遵循以下规则：
//
// 1. 资源绑定：RWStructuredBuffer<float> name : register(uN)
//    N 必须与 dispatcher 的 descriptor_binding 序号一致（0 起递增）。
//    所有 buffer 一律 float[]（RWStructuredBuffer<float>），
//    与 GL std430 float[] 语义一一对应。
//
// 2. 根常量（push_constants）：全部打包进单个 cbuffer，register(b0)：
//      cbuffer XxxParams : register(b0) { int f0; int f1; ...; };
//    字段顺序必须与 dispatcher push_constants 向量一致；
//    cbuffer 按 16 字节对齐（DX12 根常量限制），字段数不足 4 的倍数时
//    末尾补 int padding 字段（dispatcher 侧 push_constants 必须填满对齐，
//    参照 test_rhi_dx12 的 direct_hlsl 传 {count,0,0,0}）。
//
// 3. 线程：void main(uint3 tid : SV_DispatchThreadID)
//    需要本地索引时追加 uint3 gtid : SV_GroupThreadID、uint3 gid : SV_GroupID。
//    gl_GlobalInvocationID → tid，gl_LocalInvocationID → gtid，
//    gl_WorkGroupID → gid。
//
// 4. 共享内存：groupshared float name[size]; 同步用 GroupMemoryBarrierWithGroupSync()
//    （GL shared / barrier() 一一对应）。
//
// 5. 位转换：intBitsToFloat(x) → asfloat(x)；floatBitsToInt(x) → asint(x)。
//    无 GL 内置变量（gl_*），无 GL 预处理（#version / layout(...)）。
//
// 6. 文件与常量命名：HLSL 文件 * 与 GL 同名单文件，后缀 _dx.h（如
//    conv2d_forward_dx.h），常量名 XXX_DX（如 CONV2D_FORWARD_DX）。
//
// ═══════════════════════════════════════════════════════════════════════════
// getter 均带 gpu_backend_type 参数：directx12 → HLSL；其他（opengl）→ GLSL。
// 缺 HLSL 的算子（softmax 等）默认返回 GLSL（由 dx12_shader 翻译器处理，
// 已知翻译器不完善，此类算子 DX12 路径应回退 CPU）。

#pragma once

// 计算后端类型（由 compute_shaders.h 迁移至此，供 shaders 命名空间及外部使用）
namespace AI::network::gpu {
enum class gpu_backend_type {
    none,
    directx12,
    opengl,
    vulkan,
    metal
};
} // namespace AI::network::gpu

#include "conv2d_backward_gl.h"
#include "conv2d_forward_gl.h"
#include "conv2d_gemm_tiled_gl.h"
#include "activation_forward_gl.h"
#include "pool_forward_gl.h"
#include "concat_forward_gl.h"
#include "upsample_forward_gl.h"
#include "pool_backward_gl.h"
#include "activation_backward_gl.h"
#include "norm_backward_gl.h"
#include "elementwise_gl.h"
#include "tiling_helpers_gl.h"
#include "batch_stats_forward_gl.h"
#include "bn_output_gl.h"
#include "clip_gpu_gl.h"

// DX12/HLSL 版本（与 *_gl.h 一一对应）
#include "conv2d_backward_dx.h"
#include "conv2d_forward_dx.h"
#include "conv2d_gemm_tiled_dx.h"
#include "activation_forward_dx.h"
#include "pool_forward_dx.h"
#include "concat_forward_dx.h"
#include "upsample_forward_dx.h"
#include "pool_backward_dx.h"
#include "activation_backward_dx.h"
#include "norm_backward_dx.h"
#include "elementwise_dx.h"
#include "tiling_helpers_dx.h"
#include "batch_stats_forward_dx.h"
#include "bn_output_dx.h"
#include "clip_gpu_dx.h"
#include "matmul_dx.h"

#include <string>

namespace AI::network::gpu::shaders {

// 根据后端选择着色器源码：directx12 → HLSL（_DX），其余（opengl）→ GLSL（_GL）
// 缺 HLSL 的算子（softmax 等）默认返回 GLSL（由 dx12_shader 翻译器处理，
// 已知翻译器不完善，此类算子 DX12 路径应回退 CPU）
inline const char* pick_shader(const char* glsl, const char* hlsl, gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12 && hlsl) ? hlsl : glsl;
}

// 反向传播着色器获取函数

inline std::string get_conv2d_forward_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CONV2D_FORWARD_GL, CONV2D_FORWARD_DX, backend);
}

// 融合 BN + Activation 的 CONV forward shader
inline std::string get_conv2d_forward_fused_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CONV2D_FORWARD_FUSED_GL, CONV2D_FORWARD_FUSED_DX, backend);
}

// Task 7 真 GEMM 两阶段 shader：im2col 展开 + 共享内存分块 GEMM
inline std::string get_conv2d_im2col_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CONV2D_IM2COL_GL, CONV2D_IM2COL_DX, backend);
}

inline std::string get_conv2d_gemm_tiled_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CONV2D_GEMM_TILED_GL, CONV2D_GEMM_TILED_DX, backend);
}

// 融合 BN + Activation 的 CONV forward shader（双输出：final + pre-BN GEMM）
inline std::string get_conv2d_forward_fused_dual_output_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CONV2D_FORWARD_FUSED_DUAL_OUTPUT_GL, CONV2D_FORWARD_FUSED_DUAL_OUTPUT_DX, backend);
}

// 2-pass 优化：GEMM only（训练模式第1步，跳过 BN+Act）
inline std::string get_conv2d_gemm_only_dual_output_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CONV2D_GEMM_ONLY_DUAL_OUTPUT_GL, CONV2D_GEMM_ONLY_DUAL_OUTPUT_DX, backend);
}

// 2-pass 优化：BN + Activation + BN Output 融合（训练模式第2步）
inline std::string get_conv2d_bn_act_fused_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CONV2D_BN_ACT_FUSED_GL, CONV2D_BN_ACT_FUSED_DX, backend);
}

// Batch Normalization Statistics Forward shader
inline std::string get_batch_stats_forward_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(BATCH_STATS_FORWARD_GL, BATCH_STATS_FORWARD_DX, backend);
}

// 重建 BN 输出（Activation 输入）：bn_out = gamma * normalized + beta
inline std::string get_bn_output_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(BN_OUTPUT_GL, BN_OUTPUT_DX, backend);
}

inline std::string get_activation_forward_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(ACTIVATION_FORWARD_GL, ACTIVATION_FORWARD_DX, backend);
}

inline std::string get_maxpool_forward_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(MAXPOOL_FORWARD_GL, MAXPOOL_FORWARD_DX, backend);
}

inline std::string get_concat_forward_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CONCAT_FORWARD_GL, CONCAT_FORWARD_DX, backend);
}

inline std::string get_upsample_forward_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(UPSAMPLE_FORWARD_GL, UPSAMPLE_FORWARD_DX, backend);
}

inline std::string get_conv2d_backward_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CONV2D_BACKWARD_GL, CONV2D_BACKWARD_DX, backend);
}

// GEMM tiled 着色器获取函数
inline std::string get_conv2d_backward_input_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CONV2D_BACKWARD_INPUT_GL, CONV2D_BACKWARD_INPUT_DX, backend);
}

inline std::string get_conv2d_backward_weights_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CONV2D_BACKWARD_WEIGHTS_GL, CONV2D_BACKWARD_WEIGHTS_DX, backend);
}

inline std::string get_conv2d_backward_bias_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CONV2D_BACKWARD_BIAS_GL, CONV2D_BACKWARD_BIAS_DX, backend);
}

inline std::string get_pool_backward_shader(bool is_max, gpu_backend_type backend = gpu_backend_type::opengl) {
    if (backend == gpu_backend_type::directx12) {
        return is_max ? MAXPOOL_BACKWARD_DX : AVGPOOL_BACKWARD_DX;
    }
    return is_max ? MAXPOOL_BACKWARD_GL : AVGPOOL_BACKWARD_GL;
}

inline std::string get_activation_backward_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(ACTIVATION_BACKWARD_GL, ACTIVATION_BACKWARD_DX, backend);
}

inline std::string get_norm_backward_shader(bool is_batch_norm, gpu_backend_type backend = gpu_backend_type::opengl) {
    if (backend == gpu_backend_type::directx12) {
        return is_batch_norm ? BATCHNORM_BACKWARD_DX : LAYERNORM_BACKWARD_DX;
    }
    return is_batch_norm ? BATCHNORM_BACKWARD_GL : LAYERNORM_BACKWARD_GL;
}

inline std::string get_elementwise_add_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(ELEMENTWISE_ADD_GL, ELEMENTWISE_ADD_DX, backend);
}

inline std::string get_elementwise_mul_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(ELEMENTWISE_MUL_GL, ELEMENTWISE_MUL_DX, backend);
}

// GPU 层间梯度裁剪：reduce 求 max_abs + 就地 scale
inline std::string get_clip_gpu_reduce_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CLIP_GPU_REDUCE_GL, CLIP_GPU_REDUCE_DX, backend);
}

inline std::string get_clip_gpu_scale_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CLIP_GPU_SCALE_GL, CLIP_GPU_SCALE_DX, backend);
}

// Tiling 辅助着色器获取函数

inline std::string get_split_tensor_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(SPLIT_TENSOR_BY_CHANNELS_GL, SPLIT_TENSOR_BY_CHANNELS_DX, backend);
}

inline std::string get_concat_tiles_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(CONCAT_TILES_GL, CONCAT_TILES_DX, backend);
}

inline std::string get_copy_tensor_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(COPY_TENSOR_GL, COPY_TENSOR_DX, backend);
}

inline std::string get_fill_zero_shader(gpu_backend_type backend = gpu_backend_type::opengl) {
    return pick_shader(FILL_ZERO_GL, FILL_ZERO_DX, backend);
}

// ==================== 从 compute_shaders.h 迁移：MatMul ====================

inline const char* matmul_compute_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer MatrixA { float data_a[]; };
layout(std430, binding = 1) buffer MatrixB { float data_b[]; };
layout(std430, binding = 2) buffer MatrixC { float data_c[]; };

uniform int push_constant_1_0; // M
uniform int push_constant_1_1; // N
uniform int push_constant_1_2; // K
uniform int push_constant_1_3;

shared float tile_a[16][16];
shared float tile_b[16][16];

void main() {
    int M = push_constant_1_0;
    int N = push_constant_1_1;
    int K = push_constant_1_2;
    int row = int(gl_GlobalInvocationID.x);
    int col = int(gl_GlobalInvocationID.y);
    int local_x = int(gl_LocalInvocationID.x);
    int local_y = int(gl_LocalInvocationID.y);
    float sum = 0.0;
    int num_tiles = (K + 15) / 16;

    for (int t = 0; t < num_tiles; t++) {
        int tile_col = t * 16 + local_y;
        if (row < M && tile_col < K) {
            tile_a[local_x][local_y] = data_a[row * K + tile_col];
        } else {
            tile_a[local_x][local_y] = 0.0;
        }

        int tile_row = t * 16 + local_x;
        if (tile_row < K && col < N) {
            tile_b[local_x][local_y] = data_b[tile_row * N + col];
        } else {
            tile_b[local_x][local_y] = 0.0;
        }

        memoryBarrierShared();
        barrier();

        for (int i = 0; i < 16; i++) {
            sum += tile_a[local_x][i] * tile_b[i][local_y];
        }

        memoryBarrierShared();
        barrier();
    }

    if (row < M && col < N) {
        data_c[row * N + col] = sum;
    }
}
)";

inline const char* matmul_compute_shader_hlsl = R"(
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
void main(uint3 DTid : SV_DispatchThreadID, uint3 Gid : SV_GroupID, uint3 GTid : SV_GroupThreadID) {
    int row = int(DTid.x);
    int col = int(DTid.y);
    float sum = 0.0;
    int num_tiles = (K + 15) / 16;

    for (int t = 0; t < num_tiles; t++) {
        int tile_col = t * 16 + int(GTid.y);
        if (row < M && tile_col < K) {
            tile_a[GTid.x][GTid.y] = data_a[row * K + tile_col];
        } else {
            tile_a[GTid.x][GTid.y] = 0.0;
        }

        int tile_row = t * 16 + int(GTid.x);
        if (tile_row < K && col < N) {
            tile_b[GTid.x][GTid.y] = data_b[tile_row * N + col];
        } else {
            tile_b[GTid.x][GTid.y] = 0.0;
        }

        GroupMemoryBarrierWithGroupSync();

        for (int i = 0; i < 16; i++) {
            sum += tile_a[GTid.x][i] * tile_b[i][GTid.y];
        }

        GroupMemoryBarrierWithGroupSync();
    }

    if (row < M && col < N) {
        data_c[row * N + col] = sum;
    }
}
)";

// ==================== 从 compute_shaders.h 迁移：Activation ====================

inline const char* relu_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // act_type
uniform int push_constant_1_2; // alpha (as uint bits)
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        data_out[idx] = max(data_in[idx], 0.0);
    }
}
)";

inline const char* relu_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        data_out[idx] = max(x, 0.0);
    }
}
)";

inline const char* leaky_relu_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float alpha;
    float padding1;
    uint padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        float result = (x > 0.0) ? x : (alpha * x);
        data_out[idx] = result;
    }
}
)";

inline const char* sigmoid_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float padding1;
    float padding2;
    uint padding3;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        data_out[idx] = 1.0 / (1.0 + exp(-data_in[idx]));
    }
}
)";

inline const char* tanh_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float padding1;
    float padding2;
    uint padding3;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        data_out[idx] = tanh(x);
    }
}
)";

inline const char* elu_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float alpha;
    float padding1;
    uint padding2;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        float result = (x > 0.0) ? x : (alpha * (exp(x) - 1.0));
        data_out[idx] = result;
    }
}
)";

inline const char* selu_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float alpha;
    float scale;
    uint padding;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        float val = (x > 0.0) ? x : (alpha * (exp(x) - 1.0));
        data_out[idx] = scale * val;
    }
}
)";

inline const char* swish_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float padding1;
    float padding2;
    uint padding3;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        data_out[idx] = x / (1.0 + exp(-x));
    }
}
)";

inline const char* mish_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float padding1;
    float padding2;
    uint padding3;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        float softplus = log(1.0 + exp(x));
        float tanh_soft = tanh(softplus);
        data_out[idx] = x * tanh_soft;
    }
}
)";

inline const char* softplus_activation_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ActivationParams : register(b0) {
    uint element_count;
    float padding1;
    float padding2;
    uint padding3;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx < element_count) {
        float x = data_in[idx];
        data_out[idx] = log(1.0 + exp(x));
    }
}
)";

inline const char* leaky_relu_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // act_type
uniform int push_constant_1_2; // alpha (as uint bits)
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        float x = data_in[idx];
        float a = uintBitsToFloat(uint(push_constant_1_2));
        data_out[idx] = (x > 0.0) ? x : (a * x);
    }
}
)";

inline const char* sigmoid_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        data_out[idx] = 1.0 / (1.0 + exp(-data_in[idx]));
    }
}
)";

inline const char* tanh_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        data_out[idx] = tanh(data_in[idx]);
    }
}
)";

inline const char* elu_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // act_type
uniform int push_constant_1_2; // alpha (as uint bits)
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        float x = data_in[idx];
        float a = uintBitsToFloat(uint(push_constant_1_2));
        data_out[idx] = (x > 0.0) ? x : (a * (exp(x) - 1.0));
    }
}
)";

inline const char* selu_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // act_type
uniform int push_constant_1_2; // alpha (as uint bits)
uniform int push_constant_1_3; // scale (as uint bits)

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        float x = data_in[idx];
        float a = uintBitsToFloat(uint(push_constant_1_2));
        float s = uintBitsToFloat(uint(push_constant_1_3));
        float val = (x > 0.0) ? x : (a * (exp(x) - 1.0));
        data_out[idx] = s * val;
    }
}
)";

inline const char* swish_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        float x = data_in[idx];
        data_out[idx] = x / (1.0 + exp(-x));
    }
}
)";

inline const char* mish_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        float x = data_in[idx];
        float softplus = log(1.0 + exp(x));
        float tanh_soft = tanh(softplus);
        data_out[idx] = x * tanh_soft;
    }
}
)";

inline const char* softmax_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

shared float max_val[256];
shared float sum_val[256];

void main() {
    uint idx = gl_GlobalInvocationID.x;
    uint local_id = gl_LocalInvocationID.x;
    uint group_id = gl_WorkGroupID.x;
    uint element_count = uint(push_constant_1_0);

    if (idx < element_count) {
        max_val[local_id] = data_in[idx];
    }

    barrier();

    if (local_id == 0) {
        float local_max = max_val[0];
        for (uint i = 1; i < gl_WorkGroupSize.x && i < element_count - group_id * 256; i++) {
            local_max = max(local_max, max_val[i]);
        }
        max_val[0] = local_max;
    }

    barrier();

    if (idx < element_count) {
        float exp_val = exp(data_in[idx] - max_val[0]);
        sum_val[local_id] = exp_val;
    }

    barrier();

    if (local_id == 0) {
        float local_sum = 0.0;
        for (uint i = 0; i < gl_WorkGroupSize.x && i < element_count - group_id * 256; i++) {
            local_sum += sum_val[i];
        }
        sum_val[0] = local_sum;
    }

    barrier();

    if (idx < element_count) {
        data_out[idx] = exp(data_in[idx] - max_val[0]) / sum_val[0];
    }
}
)";

inline const char* softplus_activation_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1;
uniform int push_constant_1_2;
uniform int push_constant_1_3;

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx < uint(push_constant_1_0)) {
        data_out[idx] = log(1.0 + exp(data_in[idx]));
    }
}
)";

// ==================== 从 compute_shaders.h 迁移：Conv2D ====================

inline const char* conv2d_compute_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Weights { float data_w[]; };
layout(std430, binding = 2) buffer Bias { float data_b[]; };
layout(std430, binding = 3) buffer Output { float data_out[]; };

uniform int push_constant_1_0;  // batch
uniform int push_constant_1_1;  // in_channels
uniform int push_constant_1_2;  // out_channels
uniform int push_constant_1_3;  // height
uniform int push_constant_1_4;  // width
uniform int push_constant_1_5;  // kernel_size
uniform int push_constant_1_6;  // stride
uniform int push_constant_1_7;  // padding
uniform int push_constant_1_8;  // out_height
uniform int push_constant_1_9;  // out_width
uniform int push_constant_1_10;
uniform int push_constant_1_11;

void main() {
    int batch = push_constant_1_0;
    int in_channels = push_constant_1_1;
    int out_channels = push_constant_1_2;
    int height = push_constant_1_3;
    int width = push_constant_1_4;
    int kernel_size = push_constant_1_5;
    int stride = push_constant_1_6;
    int padding = push_constant_1_7;
    int out_height = push_constant_1_8;
    int out_width = push_constant_1_9;
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int out_c = int(gl_GlobalInvocationID.z);

    if (out_x >= out_width || out_y >= out_height || out_c >= out_channels) return;

    float sum = 0.0;
    for (int ic = 0; ic < in_channels; ic++) {
        for (int ky = 0; ky < kernel_size; ky++) {
            for (int kx = 0; kx < kernel_size; kx++) {
                int in_y = out_y * stride + ky - padding;
                int in_x = out_x * stride + kx - padding;

                if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                    int in_idx = ((batch * in_channels + ic) * height + in_y) * width + in_x;
                    int w_idx = ((out_c * in_channels + ic) * kernel_size + ky) * kernel_size + kx;
                    sum += data_in[in_idx] * data_w[w_idx];
                }
            }
        }
    }

    int out_idx = ((batch * out_channels + out_c) * out_height + out_y) * out_width + out_x;
    data_out[out_idx] = sum + data_b[out_c];
}
)";

inline const char* conv2d_compute_shader_hlsl = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_w : register(u1);
RWStructuredBuffer<float> data_b : register(u2);
RWStructuredBuffer<float> data_out : register(u3);

cbuffer Conv2dParams : register(b0) {
    int batch;
    int in_channels;
    int out_channels;
    int height;
    int width;
    int kernel_size;
    int stride;
    int padding;
    int out_height;
    int out_width;
    int padding1;
    int padding2;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int out_x = int(DTid.x);
    int out_y = int(DTid.y);
    int out_c = int(DTid.z);

    if (out_x >= out_width || out_y >= out_height || out_c >= out_channels) return;

    float sum = 0.0;
    for (int ic = 0; ic < in_channels; ic++) {
        for (int ky = 0; ky < kernel_size; ky++) {
            for (int kx = 0; kx < kernel_size; kx++) {
                int in_y = out_y * stride + ky - padding;
                int in_x = out_x * stride + kx - padding;

                if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                    int in_idx = ((batch * in_channels + ic) * height + in_y) * width + in_x;
                    int w_idx = ((out_c * in_channels + ic) * kernel_size + ky) * kernel_size + kx;
                    float a = data_in[in_idx];
                    float w = data_w[w_idx];
                    sum += a * w;
                }
            }
        }
    }
    int out_idx = ((batch * out_channels + out_c) * out_height + out_y) * out_width + out_x;
    float b = data_b[out_c];
    data_out[out_idx] = sum + b;
}
)";

// ==================== 从 compute_shaders.h 迁移：Pooling ====================

inline const char* max_pool2d_compute_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // channels
uniform int push_constant_1_1; // height
uniform int push_constant_1_2; // width
uniform int push_constant_1_3; // pool_size
uniform int push_constant_1_4; // stride
uniform int push_constant_1_5; // out_height
uniform int push_constant_1_6; // out_width
uniform int push_constant_1_7;

void main() {
    int channels = push_constant_1_0;
    int height = push_constant_1_1;
    int width = push_constant_1_2;
    int pool_size = push_constant_1_3;
    int stride = push_constant_1_4;
    int out_height = push_constant_1_5;
    int out_width = push_constant_1_6;
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    float max_val = -1e38;

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;

            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                max_val = max(max_val, data_in[in_idx]);
            }
        }
    }

    int out_idx = (c * out_height + out_y) * out_width + out_x;
    data_out[out_idx] = max_val;
}
)";

inline const char* avg_pool2d_compute_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // channels
uniform int push_constant_1_1; // height
uniform int push_constant_1_2; // width
uniform int push_constant_1_3; // pool_size
uniform int push_constant_1_4; // stride
uniform int push_constant_1_5; // out_height
uniform int push_constant_1_6; // out_width
uniform int push_constant_1_7;

void main() {
    int channels = push_constant_1_0;
    int height = push_constant_1_1;
    int width = push_constant_1_2;
    int pool_size = push_constant_1_3;
    int stride = push_constant_1_4;
    int out_height = push_constant_1_5;
    int out_width = push_constant_1_6;
    int out_x = int(gl_GlobalInvocationID.x);
    int out_y = int(gl_GlobalInvocationID.y);
    int c = int(gl_GlobalInvocationID.z);

    if (out_x >= out_width || out_y >= out_height || c >= channels) return;

    float sum = 0.0;
    int count = 0;

    for (int py = 0; py < pool_size; py++) {
        for (int px = 0; px < pool_size; px++) {
            int in_y = out_y * stride + py;
            int in_x = out_x * stride + px;

            if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                int in_idx = (c * height + in_y) * width + in_x;
                sum += data_in[in_idx];
                count++;
            }
        }
    }

    int out_idx = (c * out_height + out_y) * out_width + out_x;
    data_out[out_idx] = (count > 0) ? sum / float(count) : 0.0;
}
)";

// ==================== 从 compute_shaders.h 迁移：Norm ====================

inline const char* batch_norm_compute_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Gamma { float gamma[]; };
layout(std430, binding = 2) buffer Beta { float beta[]; };
layout(std430, binding = 3) buffer Mean { float mean[]; };
layout(std430, binding = 4) buffer Var { float variance[]; };
layout(std430, binding = 5) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // num_features
uniform int push_constant_1_1; // element_count
uniform int push_constant_1_2; // epsilon (as uint bits)

void main() {
    uint idx = gl_GlobalInvocationID.x;
    int num_features = push_constant_1_0;
    int element_count = push_constant_1_1;
    if (idx >= element_count) return;

    int feature_idx = int(idx) % num_features;
    float x = data_in[idx];
    float g = gamma[feature_idx];
    float b = beta[feature_idx];
    float m = mean[feature_idx];
    float v = variance[feature_idx];

    data_out[idx] = g * (x - m) / sqrt(v + 1e-5) + b;
}
)";

inline const char* layer_norm_compute_shader_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Gamma { float gamma[]; };
layout(std430, binding = 2) buffer Beta { float beta[]; };
layout(std430, binding = 3) buffer Output { float data_out[]; };

uniform int push_constant_1_0; // normalized_shape
uniform int push_constant_1_1;
uniform int push_constant_1_2;

shared float shared_sum[256];
shared float shared_sq_sum[256];

void main() {
    uint idx = gl_GlobalInvocationID.x;
    uint local_id = gl_LocalInvocationID.x;
    int normalized_shape = push_constant_1_0;

    uint base_idx = idx - idx % normalized_shape;

    if (idx % normalized_shape < normalized_shape) {
        shared_sum[local_id] = data_in[idx];
        shared_sq_sum[local_id] = data_in[idx] * data_in[idx];
    }

    barrier();

    if (local_id == 0) {
        float sum = 0.0;
        float sq_sum = 0.0;
        for (uint i = 0; i < normalized_shape && i < 256; i++) {
            sum += shared_sum[i];
            sq_sum += shared_sq_sum[i];
        }
        float mean = sum / float(normalized_shape);
        float var = sq_sum / float(normalized_shape) - mean * mean;

        for (uint i = 0; i < normalized_shape && i < 256; i++) {
            uint feat_idx = base_idx + i;
            float x = data_in[feat_idx];
            float g = gamma[i];
            float b = beta[i];
            data_out[feat_idx] = g * (x - mean) / sqrt(var + 1e-5) + b;
        }
    }
}
)";

// ==================== 从 compute_shaders.h 迁移：MatMul 反向 ====================

inline const char* matmul_backward_shader_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer InputA { float data_a[]; };
layout(std430, binding = 1) buffer InputB { float data_b[]; };
layout(std430, binding = 2) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 3) buffer GradA { float grad_a[]; };
layout(std430, binding = 4) buffer GradB { float grad_b[]; };

uniform int M, N, K;

void main() {
    int row = int(gl_GlobalInvocationID.x);
    int col = int(gl_GlobalInvocationID.y);

    if (row < M && col < K) {
        float sum = 0.0;
        for (int i = 0; i < N; i++) {
            sum += grad_out[row * N + i] * data_b[col * N + i];
        }
        grad_a[row * K + col] = sum;
    }

    if (row < K && col < N) {
        float sum = 0.0;
        for (int i = 0; i < M; i++) {
            sum += data_a[i * K + row] * grad_out[i * N + col];
        }
        grad_b[row * N + col] = sum;
    }
}
)";

// ==================== 从 compute_shaders.h 迁移的 getter ====================

inline std::string get_matmul_shader(gpu_backend_type backend) {
    switch (backend) {
        case gpu_backend_type::directx12:
            return matmul_compute_shader_hlsl;
        default:
            return matmul_compute_shader_glsl;
    }
}

inline std::string get_conv2d_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12)
        ? conv2d_compute_shader_hlsl : conv2d_compute_shader_glsl;
}

inline std::string get_activation_shader_by_type(int act_type, gpu_backend_type backend) {
    bool hlsl = (backend == gpu_backend_type::directx12);
    switch (act_type) {
        case 0: return hlsl ? relu_activation_shader_hlsl : relu_activation_shader_glsl;
        case 1: return hlsl ? leaky_relu_activation_shader_hlsl : leaky_relu_activation_shader_glsl;
        case 2: return hlsl ? sigmoid_activation_shader_hlsl : sigmoid_activation_shader_glsl;
        case 3: return hlsl ? tanh_activation_shader_hlsl : tanh_activation_shader_glsl;
        case 4: return hlsl ? elu_activation_shader_hlsl : elu_activation_shader_glsl;
        case 5: return hlsl ? selu_activation_shader_hlsl : selu_activation_shader_glsl;
        case 6: return hlsl ? swish_activation_shader_hlsl : swish_activation_shader_glsl;
        case 7: return hlsl ? mish_activation_shader_hlsl : mish_activation_shader_glsl;
        case 8: return softmax_activation_shader_glsl; // softmax 暂用 GLSL 转换
        case 9: return hlsl ? softplus_activation_shader_hlsl : softplus_activation_shader_glsl;
        default: return hlsl ? relu_activation_shader_hlsl : relu_activation_shader_glsl;
    }
}

inline std::string get_pooling_shader(bool is_max, [[maybe_unused]] gpu_backend_type backend) {
    return is_max ? max_pool2d_compute_shader_glsl : avg_pool2d_compute_shader_glsl;
}

inline std::string get_norm_shader(bool is_batch_norm, [[maybe_unused]] gpu_backend_type backend) {
    return is_batch_norm ? batch_norm_compute_shader_glsl : layer_norm_compute_shader_glsl;
}

// 反向传播着色器获取函数
inline std::string get_matmul_backward_shader([[maybe_unused]] gpu_backend_type backend) {
    return matmul_backward_shader_glsl;
}

} // namespace AI::network::gpu::shaders
