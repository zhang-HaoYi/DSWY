// concat_shader.h - Concat 算子 GPU 计算着色器（GLSL）
//
// 职责：
// - 沿指定维度拼接多个输入张量（每线程一个输出元素）
// - 反向把输出梯度按同一 [p][c][s] 分解拆回各输入梯度（每线程一个梯度元素）
// - 支持最多 8 个输入（超出回退 CPU）
//
// 算法（必须与 CPU 版 concat_operator.cpp 的 [p][c][s] 布局逐字对齐）：
//   把输出线性下标 gid 还原为 [p][c][s]：
//     p = gid / (total_dim * suffix)          // prefix 维（最外层）
//     c = (gid / suffix) % total_dim          // concat 维（0..total_dim-1，跨输入连续）
//     s = gid % suffix                        // 后缀维
//   再由 c 定位所属输入 i（cum_i <= c < cum_i + ds_i），输入内索引：
//     src = (p * ds_i + (c - cum_i)) * suffix + s
//   ⇒ out[gid] = in_i[src]
//
// 反向算法（前向的精确逆，k_concat_backward_*）：
//   同一条 [p][c][s] 分解作用在传入梯度 grad 上（grad 布局=前向输出布局），
//   由 c 定位所属输入 i 后改为**写侧变多输出**：
//     dst = (p * ds_i + (c - cum_i)) * suffix + s
//   ⇒ out_i[dst] = grad[gid]
//   写侧与前向同为双射（宿主保证 total_dim == Σ dim_sizes ⇒ 每线程恰写一个输出元素，
//   每个输出元素恰被一个线程写一次），fp16 写侧因此可按 dst 直接 pack 落盘；
//   但相邻 odd/even 线程可写同一 packed word 的两半（dst 与 dst+1 同字）⇒ 仍须原子
//   半字写（与前向 fp16 写侧纪律相同）。
//
// 【注意】早期版本按「每个输入占一段连续 gid（[i][p][c_i][s]）」枚举，并用
// `src = row * prefix + col` 取源 —— 两者在 prefix == 1 时都还看不太出来，
// 但在 prefix > 1 时**写侧与读侧同时错**，且既不回退也不报错（静默错值）。
//
// 【约束】uniform 必须命名为 push_constant_1_N，全部为 int 类型；
//   因此 total_elems / total_dim / suffix / dim_sizes[*] **必须 < 2^31**
//   （宿主以 uint32_t 打包、核内按 int 读取）。若某维长 ≥ 2^31 会解析为负数 ⇒
//   守卫判真 ⇒ 全线程提前 return ⇒ 输出保留垃圾而算子仍返回 success
//   （与本次修复同类的静默错值）。实际由 SSBO 上限与 16M 元素预算挡住，故不改为
//   uint（uniform 类型变更会牵动两个后端的 push constant 绑定路径，收益不成比例）。

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Concat 前向：沿 dim 拼接 N 个输入
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0..7]=输入缓冲（最多8个，未用的绑到输出缓冲）, [8]=输出缓冲
// push_constants:
//   [0]=total_elems, [1]=num_inputs, [2]=total_dim, [3]=suffix,
//   [4..11]=dim_sizes[0..7]（各输入在 concat 维度的大小）
//   注：[2] 原为 prefix（核内从不读取的死槽位）⇒ 现改为 total_dim（= Σ dim_sizes），
//       由宿主在**唯一打包点** `concat_operator.cpp` 计算，核内不再逐线程求和。
//       8 路 dim_sizes 表格**不可删** —— 匹配循环仍需 ds[i] 才能定位 c 落在哪个输入。
inline const char* k_concat_forward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer In0  { float d[]; } in0;
layout(std430, binding = 1) buffer In1  { float d[]; } in1;
layout(std430, binding = 2) buffer In2  { float d[]; } in2;
layout(std430, binding = 3) buffer In3  { float d[]; } in3;
layout(std430, binding = 4) buffer In4  { float d[]; } in4;
layout(std430, binding = 5) buffer In5  { float d[]; } in5;
layout(std430, binding = 6) buffer In6  { float d[]; } in6;
layout(std430, binding = 7) buffer In7  { float d[]; } in7;
layout(std430, binding = 8) buffer Out  { float d[]; } out_buf;

uniform int push_constant_1_0;   // total_elems
uniform int push_constant_1_1;   // num_inputs
uniform int push_constant_1_2;   // total_dim（= Σ dim_sizes，宿主算好；核内不再求和）
uniform int push_constant_1_3;   // suffix
uniform int push_constant_1_4;   // dim_sizes[0]
uniform int push_constant_1_5;   // dim_sizes[1]
uniform int push_constant_1_6;   // dim_sizes[2]
uniform int push_constant_1_7;   // dim_sizes[3]
uniform int push_constant_1_8;   // dim_sizes[4]
uniform int push_constant_1_9;   // dim_sizes[5]
uniform int push_constant_1_10;  // dim_sizes[6]
uniform int push_constant_1_11;  // dim_sizes[7]

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_0)) return;

    int num_inputs = push_constant_1_1;
    int total_dim  = push_constant_1_2;
    int suffix     = push_constant_1_3;
    if (num_inputs <= 0 || num_inputs > 8 || suffix <= 0 || total_dim <= 0) return;

    // 各输入在 concat 维上的大小（i < num_inputs 才有意义）
    int ds[8] = int[8](push_constant_1_4, push_constant_1_5, push_constant_1_6, push_constant_1_7,
                       push_constant_1_8, push_constant_1_9, push_constant_1_10, push_constant_1_11);

    // 输出布局 [p][c][s]（与 CPU 版一致）
    uint p = gid / (uint(total_dim) * uint(suffix));
    uint c = (gid / uint(suffix)) % uint(total_dim);
    uint s = gid % uint(suffix);

    // 由 c 定位所属输入：cum <= c < cum + ds
    int cum = 0;
    for (int i = 0; i < num_inputs; ++i) {
        int dim_size = ds[i];
        if (c < uint(cum + dim_size)) {
            uint src = (p * uint(dim_size) + (c - uint(cum))) * uint(suffix) + s;
            float val;
            if (i == 0) val = in0.d[src];
            else if (i == 1) val = in1.d[src];
            else if (i == 2) val = in2.d[src];
            else if (i == 3) val = in3.d[src];
            else if (i == 4) val = in4.d[src];
            else if (i == 5) val = in5.d[src];
            else if (i == 6) val = in6.d[src];
            else val = in7.d[src];
            out_buf.d[gid] = val;
            return;
        }
        cum += dim_size;
    }

    // 循环后不收尾（本分支在当前宿主下**不可达**）：宿主在唯一打包点保证
    //   total_dim == Σ_{i < num_inputs} dim_sizes[i] 且 num_inputs <= 8，
    // 而 c ∈ [0, total_dim) 与 cum_i 的单调覆盖区间 [0, Σ dim_sizes) 是同一个区间
    // ⇒ 每个线程**恰好写一次**，不存在「线程静默不写、输出保留垃圾」的情形
    //（这正是本次修复相对旧式的关键增益：写侧枚举与读侧定位都由同一条不变式约束）。
    // 刻意**不**追加 `out_buf.d[gid] = 0.0f;` 兜底：若宿主打包被改坏，写 0 只会把
    // 「打包错误」伪装成一个看起来合法的全 0 输出（同样是静默错值），保留「不写」
    // 反而不会把错值形态粉饰成合理结果。
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Concat 前向 HLSL（DX12 原生）：沿 dim 拼接 N 个输入
// binding: u0..u7=输入缓冲（最多8个），u8=输出缓冲
// push_constants: [0]=total_elems,[1]=num_inputs,[2]=total_dim,[3]=suffix,
//                 [4..11]=dim_sizes[0..7]（与 GLSL 同布局；[2] 同为 total_dim）
//
// 算法与 GLSL 版逐字一致（输出布局 [p][c][s]，见上方 GLSL 注释）：
// total_dim 由宿主打包进 [2]，不再逐线程求和。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_concat_forward_hlsl = R"(
RWStructuredBuffer<float> in0_buf : register(u0);
RWStructuredBuffer<float> in1_buf : register(u1);
RWStructuredBuffer<float> in2_buf : register(u2);
RWStructuredBuffer<float> in3_buf : register(u3);
RWStructuredBuffer<float> in4_buf : register(u4);
RWStructuredBuffer<float> in5_buf : register(u5);
RWStructuredBuffer<float> in6_buf : register(u6);
RWStructuredBuffer<float> in7_buf : register(u7);
RWStructuredBuffer<float> out_buf  : register(u8);

cbuffer ConcatParams : register(b0) {
    int push_constant_1_0;   // total_elems
    int push_constant_1_1;   // num_inputs
    int push_constant_1_2;   // total_dim（= Σ dim_sizes，宿主算好；核内不再求和）
    int push_constant_1_3;   // suffix
    int push_constant_1_4;   // dim_sizes[0]
    int push_constant_1_5;   // dim_sizes[1]
    int push_constant_1_6;   // dim_sizes[2]
    int push_constant_1_7;   // dim_sizes[3]
    int push_constant_1_8;   // dim_sizes[4]
    int push_constant_1_9;   // dim_sizes[5]
    int push_constant_1_10;  // dim_sizes[6]
    int push_constant_1_11;  // dim_sizes[7]
}

float load_input(int i, uint src) {
    if (i == 0) return in0_buf[src];
    else if (i == 1) return in1_buf[src];
    else if (i == 2) return in2_buf[src];
    else if (i == 3) return in3_buf[src];
    else if (i == 4) return in4_buf[src];
    else if (i == 5) return in5_buf[src];
    else if (i == 6) return in6_buf[src];
    else return in7_buf[src];
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_0)) return;

    int num_inputs = push_constant_1_1;
    int total_dim  = push_constant_1_2;
    int suffix     = push_constant_1_3;
    if (num_inputs <= 0 || num_inputs > 8 || suffix <= 0 || total_dim <= 0) return;

    // 各输入在 concat 维上的大小（i < num_inputs 才有意义）
    int ds[8] = {push_constant_1_4, push_constant_1_5, push_constant_1_6, push_constant_1_7,
                 push_constant_1_8, push_constant_1_9, push_constant_1_10, push_constant_1_11};

    // 输出布局 [p][c][s]（与 CPU 版一致）
    uint p = gid / (uint(total_dim) * uint(suffix));
    uint c = (gid / uint(suffix)) % uint(total_dim);
    uint s = gid % uint(suffix);

    // 由 c 定位所属输入：cum <= c < cum + ds
    int cum = 0;
    for (int i = 0; i < num_inputs; ++i) {
        int dim_size = ds[i];
        if (c < uint(cum + dim_size)) {
            uint src = (p * uint(dim_size) + (c - uint(cum))) * uint(suffix) + s;
            out_buf[gid] = load_input(i, src);
            return;
        }
        cum += dim_size;
    }

    // 循环后不收尾（不可达）：同 GLSL —— 宿主的唯一打包点保证
    // total_dim == Σ dim_sizes 且 num_inputs <= 8、c ∈ [0, total_dim) ⇒ 每线程恰好写一次。
    // 不追加兜底写 0，理由见上方 GLSL 注释。
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// P2 路线 A · fp16 packed 变体（约定同 conv2d_gemm_shader.h P2 块）。
// 纯搬运：读端 unpack→float、写端原子 pack；**布局逻辑 [p][c][s] 与 fp32 版
// 逐 token 相同**——1.14.27 前缀布局静默错值史 ⇒ ON 轨必须复跑
// test_gpu_concat_layout 14 用例（方案 §10 P2 ⑤）。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_concat_forward_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer In0  { uint d[]; } in0;
layout(std430, binding = 1) buffer In1  { uint d[]; } in1;
layout(std430, binding = 2) buffer In2  { uint d[]; } in2;
layout(std430, binding = 3) buffer In3  { uint d[]; } in3;
layout(std430, binding = 4) buffer In4  { uint d[]; } in4;
layout(std430, binding = 5) buffer In5  { uint d[]; } in5;
layout(std430, binding = 6) buffer In6  { uint d[]; } in6;
layout(std430, binding = 7) buffer In7  { uint d[]; } in7;
layout(std430, binding = 8) buffer Out  { uint d[]; } out_buf;

uniform int push_constant_1_0;   // total_elems
uniform int push_constant_1_1;   // num_inputs
uniform int push_constant_1_2;   // total_dim（= Σ dim_sizes）
uniform int push_constant_1_3;   // suffix
uniform int push_constant_1_4;   // dim_sizes[0]
uniform int push_constant_1_5;   // dim_sizes[1]
uniform int push_constant_1_6;   // dim_sizes[2]
uniform int push_constant_1_7;   // dim_sizes[3]
uniform int push_constant_1_8;   // dim_sizes[4]
uniform int push_constant_1_9;   // dim_sizes[5]
uniform int push_constant_1_10;  // dim_sizes[6]
uniform int push_constant_1_11;  // dim_sizes[7]

float load0(uint i) { uint w = in0.d[i >> 1]; return unpackHalf2x16((i & 1u) == 0u ? w : (w >> 16)).x; }
float load1(uint i) { uint w = in1.d[i >> 1]; return unpackHalf2x16((i & 1u) == 0u ? w : (w >> 16)).x; }
float load2(uint i) { uint w = in2.d[i >> 1]; return unpackHalf2x16((i & 1u) == 0u ? w : (w >> 16)).x; }
float load3(uint i) { uint w = in3.d[i >> 1]; return unpackHalf2x16((i & 1u) == 0u ? w : (w >> 16)).x; }
float load4(uint i) { uint w = in4.d[i >> 1]; return unpackHalf2x16((i & 1u) == 0u ? w : (w >> 16)).x; }
float load5(uint i) { uint w = in5.d[i >> 1]; return unpackHalf2x16((i & 1u) == 0u ? w : (w >> 16)).x; }
float load6(uint i) { uint w = in6.d[i >> 1]; return unpackHalf2x16((i & 1u) == 0u ? w : (w >> 16)).x; }
float load7(uint i) { uint w = in7.d[i >> 1]; return unpackHalf2x16((i & 1u) == 0u ? w : (w >> 16)).x; }

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_0)) return;

    int num_inputs = push_constant_1_1;
    int total_dim  = push_constant_1_2;
    int suffix     = push_constant_1_3;
    if (num_inputs <= 0 || num_inputs > 8 || suffix <= 0 || total_dim <= 0) return;

    int ds[8] = int[8](push_constant_1_4, push_constant_1_5, push_constant_1_6, push_constant_1_7,
                       push_constant_1_8, push_constant_1_9, push_constant_1_10, push_constant_1_11);

    // 输出布局 [p][c][s]（与 fp32 版/CPU 版逐 token 相同）
    uint p = gid / (uint(total_dim) * uint(suffix));
    uint c = (gid / uint(suffix)) % uint(total_dim);
    uint s = gid % uint(suffix);

    int cum = 0;
    for (int i = 0; i < num_inputs; ++i) {
        int dim_size = ds[i];
        if (c < uint(cum + dim_size)) {
            uint src = (p * uint(dim_size) + (c - uint(cum))) * uint(suffix) + s;
            float val;
            if (i == 0) val = load0(src);
            else if (i == 1) val = load1(src);
            else if (i == 2) val = load2(src);
            else if (i == 3) val = load3(src);
            else if (i == 4) val = load4(src);
            else if (i == 5) val = load5(src);
            else if (i == 6) val = load6(src);
            else val = load7(src);
            uint h = packHalf2x16(vec2(val, 0.0)) & 0xFFFFu;
            uint wi = gid >> 1;
            if ((gid & 1u) == 0u) { atomicAnd(out_buf.d[wi], 0xFFFF0000u); atomicOr(out_buf.d[wi], h); }
            else                  { atomicAnd(out_buf.d[wi], 0x0000FFFFu); atomicOr(out_buf.d[wi], h << 16); }
            return;
        }
        cum += dim_size;
    }
    // 不可达分支处置与 fp32 版相同：不兜底写 0（理由见 fp32 版注释）
}
)";

inline const char* k_concat_forward_fp16_hlsl = R"(
RWStructuredBuffer<uint> in0_buf : register(u0);
RWStructuredBuffer<uint> in1_buf : register(u1);
RWStructuredBuffer<uint> in2_buf : register(u2);
RWStructuredBuffer<uint> in3_buf : register(u3);
RWStructuredBuffer<uint> in4_buf : register(u4);
RWStructuredBuffer<uint> in5_buf : register(u5);
RWStructuredBuffer<uint> in6_buf : register(u6);
RWStructuredBuffer<uint> in7_buf : register(u7);
RWStructuredBuffer<uint> out_buf  : register(u8);

cbuffer ConcatParams : register(b0) {
    int push_constant_1_0;   // total_elems
    int push_constant_1_1;   // num_inputs
    int push_constant_1_2;   // total_dim
    int push_constant_1_3;   // suffix
    int push_constant_1_4;   // dim_sizes[0]
    int push_constant_1_5;   // dim_sizes[1]
    int push_constant_1_6;   // dim_sizes[2]
    int push_constant_1_7;   // dim_sizes[3]
    int push_constant_1_8;   // dim_sizes[4]
    int push_constant_1_9;   // dim_sizes[5]
    int push_constant_1_10;  // dim_sizes[6]
    int push_constant_1_11;  // dim_sizes[7]
}

float unpack1(uint w, uint idx) {
    return f16tof32(((idx & 1u) == 0u) ? (w & 0xFFFFu) : (w >> 16));
}
float load_input(int i, uint src) {
    if (i == 0) return unpack1(in0_buf[src >> 1], src);
    else if (i == 1) return unpack1(in1_buf[src >> 1], src);
    else if (i == 2) return unpack1(in2_buf[src >> 1], src);
    else if (i == 3) return unpack1(in3_buf[src >> 1], src);
    else if (i == 4) return unpack1(in4_buf[src >> 1], src);
    else if (i == 5) return unpack1(in5_buf[src >> 1], src);
    else if (i == 6) return unpack1(in6_buf[src >> 1], src);
    else return unpack1(in7_buf[src >> 1], src);
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_0)) return;

    int num_inputs = push_constant_1_1;
    int total_dim  = push_constant_1_2;
    int suffix     = push_constant_1_3;
    if (num_inputs <= 0 || num_inputs > 8 || suffix <= 0 || total_dim <= 0) return;

    int ds[8] = {push_constant_1_4, push_constant_1_5, push_constant_1_6, push_constant_1_7,
                 push_constant_1_8, push_constant_1_9, push_constant_1_10, push_constant_1_11};

    uint p = gid / (uint(total_dim) * uint(suffix));
    uint c = (gid / uint(suffix)) % uint(total_dim);
    uint s = gid % uint(suffix);

    int cum = 0;
    for (int i = 0; i < num_inputs; ++i) {
        int dim_size = ds[i];
        if (c < uint(cum + dim_size)) {
            uint src = (p * uint(dim_size) + (c - uint(cum))) * uint(suffix) + s;
            float val = load_input(i, src);
            uint h = f32tof16(val) & 0xFFFFu;
            uint wi = gid >> 1;
            if ((gid & 1u) == 0u) { InterlockedAnd(out_buf[wi], 0xFFFF0000u); InterlockedOr(out_buf[wi], h); }
            else                  { InterlockedAnd(out_buf[wi], 0x0000FFFFu); InterlockedOr(out_buf[wi], h << 16); }
            return;
        }
        cum += dim_size;
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Concat 反向 fp32 GLSL：把输出梯度按 [p][c][s] 分解拆回各输入梯度
// 前向的精确逆（算法见文件头「反向算法」节）
// binding: [0..7]=各输入的梯度输出（最多8个，未用的绑到 grad 缓冲避免 validation error）,
//          [8]=传入梯度 grad
// push_constants 与前向**同布局**：
//   [0]=total_elems(=B*total_dim*suffix 即 grad 元素数), [1]=num_inputs,
//   [2]=total_dim, [3]=suffix, [4..11]=dim_sizes[0..7]
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_concat_backward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Out0 { float d[]; } out0;
layout(std430, binding = 1) buffer Out1 { float d[]; } out1;
layout(std430, binding = 2) buffer Out2 { float d[]; } out2;
layout(std430, binding = 3) buffer Out3 { float d[]; } out3;
layout(std430, binding = 4) buffer Out4 { float d[]; } out4;
layout(std430, binding = 5) buffer Out5 { float d[]; } out5;
layout(std430, binding = 6) buffer Out6 { float d[]; } out6;
layout(std430, binding = 7) buffer Out7 { float d[]; } out7;
layout(std430, binding = 8) buffer Grad { float d[]; } grad_buf;

uniform int push_constant_1_0;   // total_elems（grad 元素数）
uniform int push_constant_1_1;   // num_inputs
uniform int push_constant_1_2;   // total_dim（= Σ dim_sizes，宿主算好；核内不再求和）
uniform int push_constant_1_3;   // suffix
uniform int push_constant_1_4;   // dim_sizes[0]
uniform int push_constant_1_5;   // dim_sizes[1]
uniform int push_constant_1_6;   // dim_sizes[2]
uniform int push_constant_1_7;   // dim_sizes[3]
uniform int push_constant_1_8;   // dim_sizes[4]
uniform int push_constant_1_9;   // dim_sizes[5]
uniform int push_constant_1_10;  // dim_sizes[6]
uniform int push_constant_1_11;  // dim_sizes[7]

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_0)) return;

    int num_inputs = push_constant_1_1;
    int total_dim  = push_constant_1_2;
    int suffix     = push_constant_1_3;
    if (num_inputs <= 0 || num_inputs > 8 || suffix <= 0 || total_dim <= 0) return;

    // 各输入在 concat 维上的大小（i < num_inputs 才有意义）
    int ds[8] = int[8](push_constant_1_4, push_constant_1_5, push_constant_1_6, push_constant_1_7,
                       push_constant_1_8, push_constant_1_9, push_constant_1_10, push_constant_1_11);

    // grad 布局 [p][c][s]（= 前向输出布局，与 CPU 版一致）
    uint p = gid / (uint(total_dim) * uint(suffix));
    uint c = (gid / uint(suffix)) % uint(total_dim);
    uint s = gid % uint(suffix);

    // 由 c 定位所属输入：cum <= c < cum + ds（与前向同一分解）
    int cum = 0;
    for (int i = 0; i < num_inputs; ++i) {
        int dim_size = ds[i];
        if (c < uint(cum + dim_size)) {
            // 写侧变多输出：dst = 输入内线性下标（前向 src 的逆映射）
            uint dst = (p * uint(dim_size) + (c - uint(cum))) * uint(suffix) + s;
            float val = grad_buf.d[gid];
            if (i == 0) out0.d[dst] = val;
            else if (i == 1) out1.d[dst] = val;
            else if (i == 2) out2.d[dst] = val;
            else if (i == 3) out3.d[dst] = val;
            else if (i == 4) out4.d[dst] = val;
            else if (i == 5) out5.d[dst] = val;
            else if (i == 6) out6.d[dst] = val;
            else out7.d[dst] = val;
            return;
        }
        cum += dim_size;
    }

    // 循环后不收尾（不可达）：同前向 —— 宿主唯一打包点保证 total_dim == Σ dim_sizes
    // 且 num_inputs <= 8、c ∈ [0, total_dim) ⇒ 每线程恰好写一次。不兜底写 0（理由同前向）。
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Concat 反向 HLSL（DX12 原生）：与 GLSL 版逐字同构
// binding: u0..u7=各输入的梯度输出（最多8个），u8=传入梯度 grad
// push_constants: 与前向同布局（[0]=total_elems,[1]=num_inputs,[2]=total_dim,
//                 [3]=suffix,[4..11]=dim_sizes[0..7]）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_concat_backward_hlsl = R"(
RWStructuredBuffer<float> out0_buf : register(u0);
RWStructuredBuffer<float> out1_buf : register(u1);
RWStructuredBuffer<float> out2_buf : register(u2);
RWStructuredBuffer<float> out3_buf : register(u3);
RWStructuredBuffer<float> out4_buf : register(u4);
RWStructuredBuffer<float> out5_buf : register(u5);
RWStructuredBuffer<float> out6_buf : register(u6);
RWStructuredBuffer<float> out7_buf : register(u7);
RWStructuredBuffer<float> grad_buf  : register(u8);

cbuffer ConcatParams : register(b0) {
    int push_constant_1_0;   // total_elems（grad 元素数）
    int push_constant_1_1;   // num_inputs
    int push_constant_1_2;   // total_dim（= Σ dim_sizes，宿主算好；核内不再求和）
    int push_constant_1_3;   // suffix
    int push_constant_1_4;   // dim_sizes[0]
    int push_constant_1_5;   // dim_sizes[1]
    int push_constant_1_6;   // dim_sizes[2]
    int push_constant_1_7;   // dim_sizes[3]
    int push_constant_1_8;   // dim_sizes[4]
    int push_constant_1_9;   // dim_sizes[5]
    int push_constant_1_10;  // dim_sizes[6]
    int push_constant_1_11;  // dim_sizes[7]
}

void store_input(int i, uint dst, float val) {
    if (i == 0) out0_buf[dst] = val;
    else if (i == 1) out1_buf[dst] = val;
    else if (i == 2) out2_buf[dst] = val;
    else if (i == 3) out3_buf[dst] = val;
    else if (i == 4) out4_buf[dst] = val;
    else if (i == 5) out5_buf[dst] = val;
    else if (i == 6) out6_buf[dst] = val;
    else out7_buf[dst] = val;
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_0)) return;

    int num_inputs = push_constant_1_1;
    int total_dim  = push_constant_1_2;
    int suffix     = push_constant_1_3;
    if (num_inputs <= 0 || num_inputs > 8 || suffix <= 0 || total_dim <= 0) return;

    int ds[8] = {push_constant_1_4, push_constant_1_5, push_constant_1_6, push_constant_1_7,
                 push_constant_1_8, push_constant_1_9, push_constant_1_10, push_constant_1_11};

    // grad 布局 [p][c][s]（= 前向输出布局）
    uint p = gid / (uint(total_dim) * uint(suffix));
    uint c = (gid / uint(suffix)) % uint(total_dim);
    uint s = gid % uint(suffix);

    int cum = 0;
    for (int i = 0; i < num_inputs; ++i) {
        int dim_size = ds[i];
        if (c < uint(cum + dim_size)) {
            uint dst = (p * uint(dim_size) + (c - uint(cum))) * uint(suffix) + s;
            store_input(i, dst, grad_buf[gid]);
            return;
        }
        cum += dim_size;
    }
    // 不可达分支处置与 GLSL 版相同：不兜底写 0
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Concat 反向 fp16 packed 变体（约定同前向 fp16 块 / conv2d_gemm_shader.h P2 块）。
// 纯搬运：读端（grad）unpack→float、写端（out_i）原子 pack。
// **布局逻辑 [p][c][s] 与 fp32 反向版逐 token 相同**。
// 写侧纪律：每个输出元素恰被一个线程写一次（双射同前向）⇒ 无跨线程覆盖；
// 但相邻 dst 与 dst+1 落同一 packed word 的 odd/even 两半 ⇒ 仍须原子半字写。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_concat_backward_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Out0 { uint d[]; } out0;
layout(std430, binding = 1) buffer Out1 { uint d[]; } out1;
layout(std430, binding = 2) buffer Out2 { uint d[]; } out2;
layout(std430, binding = 3) buffer Out3 { uint d[]; } out3;
layout(std430, binding = 4) buffer Out4 { uint d[]; } out4;
layout(std430, binding = 5) buffer Out5 { uint d[]; } out5;
layout(std430, binding = 6) buffer Out6 { uint d[]; } out6;
layout(std430, binding = 7) buffer Out7 { uint d[]; } out7;
layout(std430, binding = 8) buffer Grad { uint d[]; } grad_buf;

uniform int push_constant_1_0;   // total_elems（grad 元素数）
uniform int push_constant_1_1;   // num_inputs
uniform int push_constant_1_2;   // total_dim（= Σ dim_sizes）
uniform int push_constant_1_3;   // suffix
uniform int push_constant_1_4;   // dim_sizes[0]
uniform int push_constant_1_5;   // dim_sizes[1]
uniform int push_constant_1_6;   // dim_sizes[2]
uniform int push_constant_1_7;   // dim_sizes[3]
uniform int push_constant_1_8;   // dim_sizes[4]
uniform int push_constant_1_9;   // dim_sizes[5]
uniform int push_constant_1_10;  // dim_sizes[6]
uniform int push_constant_1_11;  // dim_sizes[7]

// 读端：从 grad unpack（纪律同前向 fp16 load*）
float load_grad(uint i) {
    uint w = grad_buf.d[i >> 1];
    return unpackHalf2x16((i & 1u) == 0u ? w : (w >> 16)).x;
}
// 写端：向 out_i 原子 pack 半字（纪律同前向 fp16 写侧：odd/even 同字两半须原子）
void store_packed(int i, uint dst, float val) {
    uint h = packHalf2x16(vec2(val, 0.0)) & 0xFFFFu;
    uint wi = dst >> 1;
    if (i == 0) {
        if ((dst & 1u) == 0u) { atomicAnd(out0.d[wi], 0xFFFF0000u); atomicOr(out0.d[wi], h); }
        else                  { atomicAnd(out0.d[wi], 0x0000FFFFu); atomicOr(out0.d[wi], h << 16); }
    } else if (i == 1) {
        if ((dst & 1u) == 0u) { atomicAnd(out1.d[wi], 0xFFFF0000u); atomicOr(out1.d[wi], h); }
        else                  { atomicAnd(out1.d[wi], 0x0000FFFFu); atomicOr(out1.d[wi], h << 16); }
    } else if (i == 2) {
        if ((dst & 1u) == 0u) { atomicAnd(out2.d[wi], 0xFFFF0000u); atomicOr(out2.d[wi], h); }
        else                  { atomicAnd(out2.d[wi], 0x0000FFFFu); atomicOr(out2.d[wi], h << 16); }
    } else if (i == 3) {
        if ((dst & 1u) == 0u) { atomicAnd(out3.d[wi], 0xFFFF0000u); atomicOr(out3.d[wi], h); }
        else                  { atomicAnd(out3.d[wi], 0x0000FFFFu); atomicOr(out3.d[wi], h << 16); }
    } else if (i == 4) {
        if ((dst & 1u) == 0u) { atomicAnd(out4.d[wi], 0xFFFF0000u); atomicOr(out4.d[wi], h); }
        else                  { atomicAnd(out4.d[wi], 0x0000FFFFu); atomicOr(out4.d[wi], h << 16); }
    } else if (i == 5) {
        if ((dst & 1u) == 0u) { atomicAnd(out5.d[wi], 0xFFFF0000u); atomicOr(out5.d[wi], h); }
        else                  { atomicAnd(out5.d[wi], 0x0000FFFFu); atomicOr(out5.d[wi], h << 16); }
    } else if (i == 6) {
        if ((dst & 1u) == 0u) { atomicAnd(out6.d[wi], 0xFFFF0000u); atomicOr(out6.d[wi], h); }
        else                  { atomicAnd(out6.d[wi], 0x0000FFFFu); atomicOr(out6.d[wi], h << 16); }
    } else {
        if ((dst & 1u) == 0u) { atomicAnd(out7.d[wi], 0xFFFF0000u); atomicOr(out7.d[wi], h); }
        else                  { atomicAnd(out7.d[wi], 0x0000FFFFu); atomicOr(out7.d[wi], h << 16); }
    }
}

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_0)) return;

    int num_inputs = push_constant_1_1;
    int total_dim  = push_constant_1_2;
    int suffix     = push_constant_1_3;
    if (num_inputs <= 0 || num_inputs > 8 || suffix <= 0 || total_dim <= 0) return;

    int ds[8] = int[8](push_constant_1_4, push_constant_1_5, push_constant_1_6, push_constant_1_7,
                       push_constant_1_8, push_constant_1_9, push_constant_1_10, push_constant_1_11);

    // grad 布局 [p][c][s]（与 fp32 反向版/CPU 版逐 token 相同）
    uint p = gid / (uint(total_dim) * uint(suffix));
    uint c = (gid / uint(suffix)) % uint(total_dim);
    uint s = gid % uint(suffix);

    int cum = 0;
    for (int i = 0; i < num_inputs; ++i) {
        int dim_size = ds[i];
        if (c < uint(cum + dim_size)) {
            uint dst = (p * uint(dim_size) + (c - uint(cum))) * uint(suffix) + s;
            store_packed(i, dst, load_grad(gid));
            return;
        }
        cum += dim_size;
    }
    // 不可达分支处置与 fp32 版相同：不兜底写 0
}
)";

inline const char* k_concat_backward_fp16_hlsl = R"(
RWStructuredBuffer<uint> out0_buf : register(u0);
RWStructuredBuffer<uint> out1_buf : register(u1);
RWStructuredBuffer<uint> out2_buf : register(u2);
RWStructuredBuffer<uint> out3_buf : register(u3);
RWStructuredBuffer<uint> out4_buf : register(u4);
RWStructuredBuffer<uint> out5_buf : register(u5);
RWStructuredBuffer<uint> out6_buf : register(u6);
RWStructuredBuffer<uint> out7_buf : register(u7);
RWStructuredBuffer<uint> grad_buf  : register(u8);

cbuffer ConcatParams : register(b0) {
    int push_constant_1_0;   // total_elems（grad 元素数）
    int push_constant_1_1;   // num_inputs
    int push_constant_1_2;   // total_dim
    int push_constant_1_3;   // suffix
    int push_constant_1_4;   // dim_sizes[0]
    int push_constant_1_5;   // dim_sizes[1]
    int push_constant_1_6;   // dim_sizes[2]
    int push_constant_1_7;   // dim_sizes[3]
    int push_constant_1_8;   // dim_sizes[4]
    int push_constant_1_9;   // dim_sizes[5]
    int push_constant_1_10;  // dim_sizes[6]
    int push_constant_1_11;  // dim_sizes[7]
}

// 读端：从 grad unpack（纪律同前向 fp16）
float unpack_grad(uint w, uint idx) {
    return f16tof32(((idx & 1u) == 0u) ? (w & 0xFFFFu) : (w >> 16));
}
float load_grad(uint i) { return unpack_grad(grad_buf[i >> 1], i); }
// 写端：向 out_i 原子 pack 半字（纪律同前向 fp16 写侧）
void store_packed(int i, uint dst, float val) {
    uint h = f32tof16(val) & 0xFFFFu;
    uint wi = dst >> 1;
    if (i == 0) {
        if ((dst & 1u) == 0u) { InterlockedAnd(out0_buf[wi], 0xFFFF0000u); InterlockedOr(out0_buf[wi], h); }
        else                  { InterlockedAnd(out0_buf[wi], 0x0000FFFFu); InterlockedOr(out0_buf[wi], h << 16); }
    } else if (i == 1) {
        if ((dst & 1u) == 0u) { InterlockedAnd(out1_buf[wi], 0xFFFF0000u); InterlockedOr(out1_buf[wi], h); }
        else                  { InterlockedAnd(out1_buf[wi], 0x0000FFFFu); InterlockedOr(out1_buf[wi], h << 16); }
    } else if (i == 2) {
        if ((dst & 1u) == 0u) { InterlockedAnd(out2_buf[wi], 0xFFFF0000u); InterlockedOr(out2_buf[wi], h); }
        else                  { InterlockedAnd(out2_buf[wi], 0x0000FFFFu); InterlockedOr(out2_buf[wi], h << 16); }
    } else if (i == 3) {
        if ((dst & 1u) == 0u) { InterlockedAnd(out3_buf[wi], 0xFFFF0000u); InterlockedOr(out3_buf[wi], h); }
        else                  { InterlockedAnd(out3_buf[wi], 0x0000FFFFu); InterlockedOr(out3_buf[wi], h << 16); }
    } else if (i == 4) {
        if ((dst & 1u) == 0u) { InterlockedAnd(out4_buf[wi], 0xFFFF0000u); InterlockedOr(out4_buf[wi], h); }
        else                  { InterlockedAnd(out4_buf[wi], 0x0000FFFFu); InterlockedOr(out4_buf[wi], h << 16); }
    } else if (i == 5) {
        if ((dst & 1u) == 0u) { InterlockedAnd(out5_buf[wi], 0xFFFF0000u); InterlockedOr(out5_buf[wi], h); }
        else                  { InterlockedAnd(out5_buf[wi], 0x0000FFFFu); InterlockedOr(out5_buf[wi], h << 16); }
    } else if (i == 6) {
        if ((dst & 1u) == 0u) { InterlockedAnd(out6_buf[wi], 0xFFFF0000u); InterlockedOr(out6_buf[wi], h); }
        else                  { InterlockedAnd(out6_buf[wi], 0x0000FFFFu); InterlockedOr(out6_buf[wi], h << 16); }
    } else {
        if ((dst & 1u) == 0u) { InterlockedAnd(out7_buf[wi], 0xFFFF0000u); InterlockedOr(out7_buf[wi], h); }
        else                  { InterlockedAnd(out7_buf[wi], 0x0000FFFFu); InterlockedOr(out7_buf[wi], h << 16); }
    }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_0)) return;

    int num_inputs = push_constant_1_1;
    int total_dim  = push_constant_1_2;
    int suffix     = push_constant_1_3;
    if (num_inputs <= 0 || num_inputs > 8 || suffix <= 0 || total_dim <= 0) return;

    int ds[8] = {push_constant_1_4, push_constant_1_5, push_constant_1_6, push_constant_1_7,
                 push_constant_1_8, push_constant_1_9, push_constant_1_10, push_constant_1_11};

    uint p = gid / (uint(total_dim) * uint(suffix));
    uint c = (gid / uint(suffix)) % uint(total_dim);
    uint s = gid % uint(suffix);

    int cum = 0;
    for (int i = 0; i < num_inputs; ++i) {
        int dim_size = ds[i];
        if (c < uint(cum + dim_size)) {
            uint dst = (p * uint(dim_size) + (c - uint(cum))) * uint(suffix) + s;
            store_packed(i, dst, load_grad(gid));
            return;
        }
        cum += dim_size;
    }
    // 不可达分支处置与 GLSL 版相同：不兜底写 0
}
)";

} // namespace AI::neural_network::gpu::shaders
