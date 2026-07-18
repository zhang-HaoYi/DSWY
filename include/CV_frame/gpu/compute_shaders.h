#pragma once

#include <cstdint>

namespace CV {
namespace gpu {

enum class gpu_backend_type {
    none,
    directx12,
    opengl,
    vulkan,
    cpu
};

namespace shaders {

inline const char* lanczos_upscale_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba8, binding = 0) uniform readonly image2D input_image;
layout(rgba8, binding = 1) uniform writeonly image2D output_image;

uniform int src_width;
uniform int src_height;
uniform int dst_width;
uniform int dst_height;
uniform int window_size;

const float PI = 3.14159265359;

float lanczos_kernel(float x, int window) {
    if (abs(x) < 0.0001) return 1.0;
    if (abs(x) >= float(window)) return 0.0;
    float pi_x = PI * x;
    return float(window) * sin(pi_x) * sin(pi_x / float(window)) / (pi_x * pi_x);
}

void main() {
    ivec2 dst_coord = ivec2(gl_GlobalInvocationID.xy);
    if (dst_coord.x >= dst_width || dst_coord.y >= dst_height) return;
    
    float x_ratio = float(src_width) / float(dst_width);
    float y_ratio = float(src_height) / float(dst_height);
    float src_x = (float(dst_coord.x) + 0.5) * x_ratio - 0.5;
    float src_y = (float(dst_coord.y) + 0.5) * y_ratio - 0.5;
    
    int x_start = int(floor(src_x)) - window_size + 1;
    int y_start = int(floor(src_y)) - window_size + 1;
    
    vec4 sum = vec4(0.0);
    float total_weight = 0.0;
    float total_weight_abs = 0.0;
    
    for (int ky = 0; ky < 2 * window_size; ++ky) {
        int src_y_idx_raw = y_start + ky;
        float wy = lanczos_kernel(src_y - float(src_y_idx_raw), window_size);
        int src_y_idx = clamp(src_y_idx_raw, 0, src_height - 1);
        
        for (int kx = 0; kx < 2 * window_size; ++kx) {
            int src_x_idx_raw = x_start + kx;
            float wx = lanczos_kernel(src_x - float(src_x_idx_raw), window_size);
            int src_x_idx = clamp(src_x_idx_raw, 0, src_width - 1);
            
            float weight = wx * wy;
            vec4 pixel = imageLoad(input_image, ivec2(src_x_idx, src_y_idx));
            sum += pixel * weight;
            total_weight += weight;
            total_weight_abs += abs(weight);
        }
    }
    
    vec4 result_color;
    if (total_weight_abs > 0.0) {
        result_color = (abs(total_weight) > 0.01) ? sum / total_weight : sum / total_weight_abs;
    } else {
        result_color = imageLoad(input_image, ivec2(clamp(int(src_x), 0, src_width-1), 
                                                     clamp(int(src_y), 0, src_height-1)));
    }
    imageStore(output_image, dst_coord, clamp(result_color, 0.0, 1.0));
}
)";

inline const char* lanczos_upscale_hlsl = R"(
RWTexture2D<float4> input_image : register(u0);
RWTexture2D<float4> output_image : register(u1);

cbuffer UpscaleParams : register(b0) {
    int src_width;
    int src_height;
    int dst_width;
    int dst_height;
    int window_size;
};

static const float PI = 3.14159265359;

float lanczos_kernel(float x, int window) {
    if (abs(x) < 0.0001) return 1.0;
    if (abs(x) >= float(window)) return 0.0;
    float pi_x = PI * x;
    return float(window) * sin(pi_x) * sin(pi_x / float(window)) / (pi_x * pi_x);
}

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 dst_coord = int2(DTid.xy);
    if (dst_coord.x >= dst_width || dst_coord.y >= dst_height) return;
    
    float x_ratio = float(src_width) / float(dst_width);
    float y_ratio = float(src_height) / float(dst_height);
    float src_x = (float(dst_coord.x) + 0.5) * x_ratio - 0.5;
    float src_y = (float(dst_coord.y) + 0.5) * y_ratio - 0.5;
    
    int x_start = int(floor(src_x)) - window_size + 1;
    int y_start = int(floor(src_y)) - window_size + 1;
    
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float total_weight = 0.0;
    float total_weight_abs = 0.0;
    
    for (int ky = 0; ky < 2 * window_size; ++ky) {
        int src_y_idx_raw = y_start + ky;
        float wy = lanczos_kernel(src_y - float(src_y_idx_raw), window_size);
        int src_y_idx = clamp(src_y_idx_raw, 0, src_height - 1);
        
        for (int kx = 0; kx < 2 * window_size; ++kx) {
            int src_x_idx_raw = x_start + kx;
            float wx = lanczos_kernel(src_x - float(src_x_idx_raw), window_size);
            int src_x_idx = clamp(src_x_idx_raw, 0, src_width - 1);
            
            float weight = wx * wy;
            float4 pixel = input_image[int2(src_x_idx, src_y_idx)];
            sum += pixel * weight;
            total_weight += weight;
            total_weight_abs += abs(weight);
        }
    }
    
    float4 result_color;
    if (total_weight_abs > 0.0) {
        result_color = (abs(total_weight) > 0.01) ? sum / total_weight : sum / total_weight_abs;
    } else {
        result_color = input_image[int2(clamp(int(src_x), 0, src_width-1), 
                                        clamp(int(src_y), 0, src_height-1))];
    }
    output_image[dst_coord] = clamp(result_color, float4(0.0, 0.0, 0.0, 0.0), float4(1.0, 1.0, 1.0, 1.0));
}
)";

inline const char* cas_sharpen_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba8, binding = 0) uniform readonly image2D input_image;
layout(rgba8, binding = 1) uniform writeonly image2D output_image;

uniform int width;
uniform int height;
uniform float sharpness;
uniform float contrast;

void main() {
    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= width || coord.y >= height) return;
    
    if (coord.x < 1 || coord.x >= width - 1 || coord.y < 1 || coord.y >= height - 1) {
        imageStore(output_image, coord, imageLoad(input_image, coord));
        return;
    }
    
    vec4 center = imageLoad(input_image, coord);
    
    vec4 sum = vec4(0.0);
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            sum += imageLoad(input_image, coord + ivec2(dx, dy));
        }
    }
    vec4 avg = sum / 9.0;
    
    vec4 diff = center - avg;
    vec4 sharpened = center + sharpness * diff;
    
    if (contrast > 0.0) {
        float mid = 0.5;
        sharpened = mid + (sharpened - mid) * (1.0 + contrast * 0.5);
    }
    
    imageStore(output_image, coord, clamp(sharpened, 0.0, 1.0));
}
)";

inline const char* cas_sharpen_hlsl = R"(
RWTexture2D<float4> input_image : register(u0);
RWTexture2D<float4> output_image : register(u1);

cbuffer SharpenParams : register(b0) {
    int width;
    int height;
    float sharpness;
    float contrast;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(DTid.xy);
    if (coord.x >= width || coord.y >= height) return;
    
    if (coord.x < 1 || coord.x >= width - 1 || coord.y < 1 || coord.y >= height - 1) {
        output_image[coord] = input_image[coord];
        return;
    }
    
    float4 center = input_image[coord];
    
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            sum += input_image[coord + int2(dx, dy)];
        }
    }
    float4 avg = sum / 9.0;
    
    float4 diff = center - avg;
    float4 sharpened = center + sharpness * diff;
    
    if (contrast > 0.0) {
        float mid = 0.5;
        sharpened = mid + (sharpened - mid) * (1.0 + contrast * 0.5);
    }
    
    output_image[coord] = clamp(sharpened, float4(0.0, 0.0, 0.0, 0.0), float4(1.0, 1.0, 1.0, 1.0));
}
)";

inline const char* optical_flow_glsl = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(rgba8, binding = 0) uniform readonly image2D prev_frame;
layout(rgba8, binding = 1) uniform readonly image2D curr_frame;
layout(rg16f, binding = 2) uniform writeonly image2D flow_output;

uniform int width;
uniform int height;
uniform int block_size;
uniform float max_disp;

void main() {
    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= width || coord.y >= height) return;
    
    vec2 best_flow = vec2(0.0);
    float min_sad = 1e10;
    int half_block = block_size / 2;
    int search_range = int(max_disp);
    
    for (int sy = -search_range; sy <= search_range; ++sy) {
        for (int sx = -search_range; sx <= search_range; ++sx) {
            float sad = 0.0;
            
            for (int dy = -half_block; dy < half_block; ++dy) {
                for (int dx = -half_block; dx < half_block; ++dx) {
                    ivec2 pp = clamp(coord + ivec2(dx, dy), ivec2(0), ivec2(width-1, height-1));
                    ivec2 cp = clamp(coord + ivec2(dx+sx, dy+sy), ivec2(0), ivec2(width-1, height-1));
                    
                    vec4 prev_p = imageLoad(prev_frame, pp);
                    vec4 curr_p = imageLoad(curr_frame, cp);
                    sad += abs(prev_p.r - curr_p.r) + abs(prev_p.g - curr_p.g) + abs(prev_p.b - curr_p.b);
                }
            }
            
            if (sad < min_sad) {
                min_sad = sad;
                best_flow = vec2(float(sx), float(sy));
            }
        }
    }
    
    imageStore(flow_output, coord, vec4(best_flow, 0.0, 1.0));
}
)";

inline const char* optical_flow_hlsl = R"(
RWTexture2D<float4> prev_frame : register(u0);
RWTexture2D<float4> curr_frame : register(u1);
RWTexture2D<float2> flow_output : register(u2);

cbuffer FlowParams : register(b0) {
    int width;
    int height;
    int block_size;
    float max_disp;
};

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(DTid.xy);
    if (coord.x >= width || coord.y >= height) return;
    
    float2 best_flow = float2(0.0, 0.0);
    float min_sad = 1e10;
    int half_block = block_size / 2;
    int search_range = int(max_disp);
    
    for (int sy = -search_range; sy <= search_range; ++sy) {
        for (int sx = -search_range; sx <= search_range; ++sx) {
            float sad = 0.0;
            
            for (int dy = -half_block; dy < half_block; ++dy) {
                for (int dx = -half_block; dx < half_block; ++dx) {
                    int2 pp = clamp(coord + int2(dx, dy), int2(0, 0), int2(width-1, height-1));
                    int2 cp = clamp(coord + int2(dx+sx, dy+sy), int2(0, 0), int2(width-1, height-1));
                    
                    float4 prev_p = prev_frame[pp];
                    float4 curr_p = curr_frame[cp];
                    sad += abs(prev_p.r - curr_p.r) + abs(prev_p.g - curr_p.g) + abs(prev_p.b - curr_p.b);
                }
            }
            
            if (sad < min_sad) {
                min_sad = sad;
                best_flow = float2(float(sx), float(sy));
            }
        }
    }
    
    flow_output[coord] = best_flow;
}
)";

inline const char* motion_compensate_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba8, binding = 0) uniform readonly image2D input_frame;
layout(rg16f, binding = 1) uniform readonly image2D flow_field;
layout(rgba8, binding = 2) uniform writeonly image2D output_frame;

uniform int width;
uniform int height;
uniform float time_ratio;

void main() {
    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= width || coord.y >= height) return;
    
    vec2 flow = imageLoad(flow_field, coord).xy;
    vec2 target = vec2(coord) + flow * time_ratio;
    target = clamp(target, vec2(0.0), vec2(width-1, height-1));
    
    ivec2 p0 = ivec2(floor(target));
    vec2 f = fract(target);
    
    vec4 c00 = imageLoad(input_frame, clamp(p0, ivec2(0), ivec2(width-1, height-1)));
    vec4 c10 = imageLoad(input_frame, clamp(p0 + ivec2(1, 0), ivec2(0), ivec2(width-1, height-1)));
    vec4 c01 = imageLoad(input_frame, clamp(p0 + ivec2(0, 1), ivec2(0), ivec2(width-1, height-1)));
    vec4 c11 = imageLoad(input_frame, clamp(p0 + ivec2(1, 1), ivec2(0), ivec2(width-1, height-1)));
    
    vec4 result = mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y);
    imageStore(output_frame, coord, result);
}
)";

inline const char* motion_compensate_hlsl = R"(
RWTexture2D<float4> input_frame : register(u0);
RWTexture2D<float2> flow_field : register(u1);
RWTexture2D<float4> output_frame : register(u2);

cbuffer WarpParams : register(b0) {
    int width;
    int height;
    float time_ratio;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(DTid.xy);
    if (coord.x >= width || coord.y >= height) return;
    
    float2 flow = flow_field[coord];
    float2 target = float2(coord) + flow * time_ratio;
    target = clamp(target, float2(0.0, 0.0), float2(width-1, height-1));
    
    int2 p0 = int2(floor(target));
    float2 f = frac(target);
    
    float4 c00 = input_frame[clamp(p0, int2(0, 0), int2(width-1, height-1))];
    float4 c10 = input_frame[clamp(p0 + int2(1, 0), int2(0, 0), int2(width-1, height-1))];
    float4 c01 = input_frame[clamp(p0 + int2(0, 1), int2(0, 0), int2(width-1, height-1))];
    float4 c11 = input_frame[clamp(p0 + int2(1, 1), int2(0, 0), int2(width-1, height-1))];
    
    float4 result = lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y);
    output_frame[coord] = result;
}
)";

inline const char* frame_blend_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba8, binding = 0) uniform readonly image2D frame1;
layout(rgba8, binding = 1) uniform readonly image2D frame2;
layout(rgba8, binding = 2) uniform writeonly image2D output_frame;

uniform int width;
uniform int height;
uniform float weight1;
uniform float weight2;

void main() {
    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= width || coord.y >= height) return;
    
    vec4 c1 = imageLoad(frame1, coord);
    vec4 c2 = imageLoad(frame2, coord);
    vec4 result = clamp(c1 * weight1 + c2 * weight2, 0.0, 1.0);
    imageStore(output_frame, coord, result);
}
)";

inline const char* frame_blend_hlsl = R"(
RWTexture2D<float4> frame1 : register(u0);
RWTexture2D<float4> frame2 : register(u1);
RWTexture2D<float4> output_frame : register(u2);

cbuffer BlendParams : register(b0) {
    int width;
    int height;
    float weight1;
    float weight2;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(DTid.xy);
    if (coord.x >= width || coord.y >= height) return;
    
    float4 c1 = frame1[coord];
    float4 c2 = frame2[coord];
    float4 result = clamp(c1 * weight1 + c2 * weight2, float4(0.0, 0.0, 0.0, 0.0), float4(1.0, 1.0, 1.0, 1.0));
    output_frame[coord] = result;
}
)";

inline const char* get_lanczos_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ? 
           lanczos_upscale_hlsl : lanczos_upscale_glsl;
}

inline const char* get_cas_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ? 
           cas_sharpen_hlsl : cas_sharpen_glsl;
}

inline const char* get_optical_flow_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ? 
           optical_flow_hlsl : optical_flow_glsl;
}

inline const char* get_motion_compensate_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ? 
           motion_compensate_hlsl : motion_compensate_glsl;
}

inline const char* get_frame_blend_shader(gpu_backend_type backend) {
    return (backend == gpu_backend_type::directx12) ? 
           frame_blend_hlsl : frame_blend_glsl;
}

}

}
}
