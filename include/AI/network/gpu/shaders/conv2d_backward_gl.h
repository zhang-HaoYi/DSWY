#pragma once

namespace AI::network::gpu::shaders {

// 【约束】uniform 必须命名为 push_constant_1_N，且全部为 int 类型
// 详见 shader_registry.h 头部注释
//
// 优化策略：
// - grad_input:  逐元素计算（dispatch维度为 x=W,y=H,z=IC），修复batch硬编码
// - grad_weights: 逐元素计算（dispatch维度为 x=K,y=K,z=OC），修复batch硬编码
// - grad_bias:   shared memory并行归约（dispatch维度为 x=OC*256）
//               每个oc由256个线程并行sum OH*OW个元素，然后归约

inline const char* CONV2D_BACKWARD_GL = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(std430, binding = 0) buffer Input { float data_in[]; };
layout(std430, binding = 1) buffer Weights { float data_w[]; };
layout(std430, binding = 2) buffer GradOutput { float grad_out[]; };
layout(std430, binding = 3) buffer GradInput { float grad_in[]; };
layout(std430, binding = 4) buffer GradWeights { float grad_w[]; };
layout(std430, binding = 5) buffer GradBias { float grad_b[]; };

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
uniform int push_constant_1_10; // mode (0=grad_input, 1=grad_weights, 2=grad_bias)

// Shared memory for bias reduction: 16x16 = 256 threads per workgroup
shared float sm_partial[256];

void main() {
    int tx = int(gl_LocalInvocationID.x);
    int ty = int(gl_LocalInvocationID.y);
    int gx = int(gl_GlobalInvocationID.x);
    int gy = int(gl_GlobalInvocationID.y);
    int gz = int(gl_GlobalInvocationID.z);
    int lid = ty * 16 + tx;  // 0..255

    int B = push_constant_1_0;
    int IC = push_constant_1_1;
    int OC = push_constant_1_2;
    int H = push_constant_1_3;
    int W = push_constant_1_4;
    int K = push_constant_1_5;
    int S = push_constant_1_6;
    int P = push_constant_1_7;
    int OH = push_constant_1_8;
    int OW = push_constant_1_9;
    int mode = push_constant_1_10;

    if (mode == 0) {
        // ========== grad_input ==========
        // C[ic,h,w] = sum_oy_ox_sum_oc_sum_ky_kx( G[oc,oy,ox] * W[oc,ic,ky,kx] )
        // dispatch: gx=w(0..W-1), gy=h(0..H-1), gz=ic(0..IC-1)
        if (gx >= W || gy >= H || gz >= IC) return;

        int ic = gz;
        float sum = 0.0;
        for (int oc = 0; oc < OC; oc++) {
            for (int ky = 0; ky < K; ky++) {
                for (int kx = 0; kx < K; kx++) {
                    int out_y_pos = (gy + P - ky);
                    int out_x_pos = (gx + P - kx);
                    if (out_y_pos >= 0 && out_y_pos % S == 0 && out_x_pos >= 0 && out_x_pos % S == 0) {
                        int oy = out_y_pos / S;
                        int ox = out_x_pos / S;
                        if (oy < OH && ox < OW) {
                            int go_idx = ((B * OC + oc) * OH + oy) * OW + ox;
                            int w_idx = ((oc * IC + ic) * K + ky) * K + kx;
                            sum += grad_out[go_idx] * data_w[w_idx];
                        }
                    }
                }
            }
        }
        int in_idx = ((B * IC + ic) * H + gy) * W + gx;
        grad_in[in_idx] = sum;

    } else if (mode == 1) {
        // ========== grad_weights ==========
        // dW[oc,ic,ky,kx] = sum_oy_ox( X[b,ic,oy*S+ky-P,ox*S+kx-P] * G[b,oc,oy,ox] )
        // dispatch: gx=kx(0..K-1), gy=ky(0..K-1), gz=oc(0..OC-1)
        if (gx >= K || gy >= K || gz >= OC) return;

        int oc = gz;
        int ky = gy;
        int kx = gx;

        float sum = 0.0;
        for (int ic = 0; ic < IC; ic++) {
            for (int oy = 0; oy < OH; oy++) {
                for (int ox = 0; ox < OW; ox++) {
                    int in_y = oy * S + ky - P;
                    int in_x = ox * S + kx - P;
                    if (in_y >= 0 && in_y < H && in_x >= 0 && in_x < W) {
                        int in_idx = ((B * IC + ic) * H + in_y) * W + in_x;
                        int go_idx = ((B * OC + oc) * OH + oy) * OW + ox;
                        sum += data_in[in_idx] * grad_out[go_idx];
                    }
                }
            }
        }
        int w_idx = ((oc * IC + 0) * K + ky) * K + kx;
        grad_w[w_idx] = sum;

    } else if (mode == 2) {
        // ========== grad_bias (shared memory parallel reduction) ==========
        // db[oc] = sum_oy_ow( G[b,oc,oy,ox] )
        // dispatch: 1D, total = OC * 256, local_size = 256
        int total_threads = OC * 256;
        int flat_idx = gx;  // gx is the 1D global thread id
        if (flat_idx >= total_threads) return;

        int oc = flat_idx / 256;
        int tid = flat_idx % 256;

        // 每个线程处理一部分元素
        int total_spatial = OH * OW;
        float local_sum = 0.0;
        for (int i = tid; i < total_spatial; i += 256) {
            int oy = i / OW;
            int ox = i % OW;
            int go_idx = ((B * OC + oc) * OH + oy) * OW + ox;
            local_sum += grad_out[go_idx];
        }

        // Shared memory归约
        sm_partial[lid] = local_sum;
        barrier();

        // 16x16 workgroup中，按行归约（ty维度归约）
        for (int stride = 8; stride >= 1; stride >>= 1) {
            if (ty < stride) {
                sm_partial[lid] += sm_partial[lid + stride * 16];
            }
            barrier();
        }

        // ty==0的线程写入结果
        if (ty == 0) {
            atomicAdd(grad_b[oc], sm_partial[tx]);
        }
    }
}
)";

} // namespace AI::network::gpu::shaders
