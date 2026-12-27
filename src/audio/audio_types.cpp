/**
 * @file audio_types.cpp
 * @brief 音频模块类型相关非内联实现
 *
 * 对应 include/audio/audio_types.h：采样规格计算、配置默认值与数据容器辅助方法。
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================
#include "audio/audio_types.h"

// ==============================================================================
// 变量别名向后兼容区（本实现 TU 无局部别名，旧名由头文件别名区统一映射）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace audio {

int audio_spec::bytes_per_frame() const {
    int bytes_per_sample = 2;  // 默认 16 位 = 2 字节
    switch (format) {
    case audio_format::u8:
    case audio_format::s8:
        bytes_per_sample = 1;
        break;
    case audio_format::u16:
    case audio_format::s16:
    case audio_format::u16_be:
    case audio_format::s16_be:
        bytes_per_sample = 2;
        break;
    case audio_format::s32:
    case audio_format::s32_be:
    case audio_format::f32:
    case audio_format::f32_be:
        bytes_per_sample = 4;
        break;
    default:
        bytes_per_sample = 2;
        break;
    }
    return bytes_per_sample * channels;
}

int audio_spec::samples_in_buffer() const {
    const int frame_bytes = bytes_per_frame();
    if (frame_bytes <= 0) {
        return 0;
    }
    return buffer_size / frame_bytes;
}

audio_config audio_config::create_default() {
    audio_config config;
    config.output_spec = audio_spec{};
    config.input_spec.sample_rate = 44100;
    config.input_spec.channels = 1;
    config.input_spec.format = audio_format::s16;
    return config;
}

audio_config audio_config::for_sdl2_window() {
    audio_config config;
    config.backend = audio_backend_type::sdl2;
    config.framework = window_framework::sdl2;
    return config;
}

audio_config audio_config::for_glfw_window() {
    audio_config config;
    config.backend = audio_backend_type::sdl2;  // GLFW 可以使用 SDL2 音频
    config.framework = window_framework::glfw;
    return config;
}

bool audio_data::is_valid() const {
    return !samples.empty() && spec.sample_rate > 0 && spec.channels > 0;
}

size_t audio_data::total_samples() const {
    const int frame_bytes = spec.bytes_per_frame();
    if (frame_bytes <= 0) {
        return 0;
    }
    return samples.size() / static_cast<size_t>(frame_bytes);
}

void audio_data::clear() {
    samples.clear();
    duration = 0.0;
}

} // namespace audio
