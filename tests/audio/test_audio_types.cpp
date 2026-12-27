/**
 * @file test_audio_types.cpp
 * @brief audio 基础类型测试（debug::test）
 *
 * 覆盖 audio_types.h 的枚举字符串转换、audio_spec 帧字节计算、
 * audio_config 默认值与工厂方法、audio_data 容器与 audio_error 异常。
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================
#include <debug/test.hpp>

#include "audio/audio_types.h"

#include <string>
#include <vector>

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace {

struct BackendNameCase {
    audio::audio_backend_type type_;
    const char* name_;
};

} // namespace

DEBUG_TEST(audio_types, backend_string_roundtrip) {
    const BackendNameCase cases[] = {
        {audio::audio_backend_type::none, "none"},
        {audio::audio_backend_type::sdl2, "sdl2"},
        {audio::audio_backend_type::openal, "openal"},
        {audio::audio_backend_type::wasapi, "wasapi"},
        {audio::audio_backend_type::coreaudio, "coreaudio"},
        {audio::audio_backend_type::pulseaudio, "pulseaudio"},
    };

    for (const auto& item : cases) {
        const std::string name = audio::to_string(item.type_);
        DEBUG_EXPECT_STREQ(name.c_str(), item.name_);
        DEBUG_EXPECT_TRUE(audio::backend_from_string(std::string(item.name_)) == item.type_);
    }

    // 未登记名称与大小写敏感解析均回落 none
    DEBUG_EXPECT_TRUE(audio::backend_from_string("SDL2") == audio::audio_backend_type::none);
    DEBUG_EXPECT_TRUE(audio::backend_from_string("unknown") == audio::audio_backend_type::none);
    DEBUG_EXPECT_TRUE(audio::backend_from_string("") == audio::audio_backend_type::none);
    DEBUG_EXPECT_STREQ(audio::to_string(static_cast<audio::audio_backend_type>(99)).c_str(), "none");
}

DEBUG_TEST(audio_types, spec_defaults_and_frame_size) {
    audio::audio_spec spec;
    DEBUG_EXPECT_EQ(spec.sample_rate, 44100);
    DEBUG_EXPECT_EQ(spec.channels, 2);
    DEBUG_EXPECT_TRUE(spec.format == audio::audio_format::s16);
    DEBUG_EXPECT_EQ(spec.buffer_size, 4096);

    // 默认 16 位立体声：每帧 4 字节，4096 字节缓冲容纳 1024 帧
    DEBUG_EXPECT_EQ(spec.bytes_per_frame(), 4);
    DEBUG_EXPECT_EQ(spec.samples_in_buffer(), 1024);

    // 各采样格式的字节宽度（单声道）
    audio::audio_spec mono;
    mono.channels = 1;
    mono.format = audio::audio_format::u8;
    DEBUG_EXPECT_EQ(mono.bytes_per_frame(), 1);
    mono.format = audio::audio_format::s8;
    DEBUG_EXPECT_EQ(mono.bytes_per_frame(), 1);
    mono.format = audio::audio_format::u16;
    DEBUG_EXPECT_EQ(mono.bytes_per_frame(), 2);
    mono.format = audio::audio_format::s16_be;
    DEBUG_EXPECT_EQ(mono.bytes_per_frame(), 2);
    mono.format = audio::audio_format::s32;
    DEBUG_EXPECT_EQ(mono.bytes_per_frame(), 4);
    mono.format = audio::audio_format::f32_be;
    DEBUG_EXPECT_EQ(mono.bytes_per_frame(), 4);
    mono.format = audio::audio_format::unknown;
    DEBUG_EXPECT_EQ(mono.bytes_per_frame(), 2);

    // 字节数随声道数线性放大
    audio::audio_spec stereo;
    stereo.channels = 2;
    stereo.format = audio::audio_format::f32;
    DEBUG_EXPECT_EQ(stereo.bytes_per_frame(), 8);
    DEBUG_EXPECT_EQ(stereo.samples_in_buffer(), 512);

    // 声道数非法时不发生除零，采样帧数返回 0
    audio::audio_spec invalid_channels;
    invalid_channels.channels = 0;
    DEBUG_EXPECT_EQ(invalid_channels.bytes_per_frame(), 0);
    DEBUG_EXPECT_EQ(invalid_channels.samples_in_buffer(), 0);
}

DEBUG_TEST(audio_types, config_defaults_and_factories) {
    audio::audio_config config;
    DEBUG_EXPECT_TRUE(config.backend == audio::audio_backend_type::sdl2);
    DEBUG_EXPECT_TRUE(config.framework == audio::window_framework::none);
    DEBUG_EXPECT_FALSE(config.enable_input);
    DEBUG_EXPECT_TRUE(config.device_name.empty());
    DEBUG_EXPECT_EQ(config.output_spec.sample_rate, 44100);
    DEBUG_EXPECT_EQ(config.output_spec.channels, 2);
    DEBUG_EXPECT_EQ(config.input_spec.channels, 2);

    const audio::audio_config default_config = audio::audio_config::create_default();
    DEBUG_EXPECT_TRUE(default_config.backend == audio::audio_backend_type::sdl2);
    DEBUG_EXPECT_TRUE(default_config.framework == audio::window_framework::none);
    DEBUG_EXPECT_EQ(default_config.output_spec.sample_rate, 44100);
    DEBUG_EXPECT_EQ(default_config.output_spec.channels, 2);
    DEBUG_EXPECT_TRUE(default_config.output_spec.format == audio::audio_format::s16);
    DEBUG_EXPECT_EQ(default_config.input_spec.sample_rate, 44100);
    DEBUG_EXPECT_EQ(default_config.input_spec.channels, 1);
    DEBUG_EXPECT_TRUE(default_config.input_spec.format == audio::audio_format::s16);
    DEBUG_EXPECT_FALSE(default_config.enable_input);

    const audio::audio_config sdl2_config = audio::audio_config::for_sdl2_window();
    DEBUG_EXPECT_TRUE(sdl2_config.backend == audio::audio_backend_type::sdl2);
    DEBUG_EXPECT_TRUE(sdl2_config.framework == audio::window_framework::sdl2);

    // GLFW 窗口也选择 SDL2 音频后端
    const audio::audio_config glfw_config = audio::audio_config::for_glfw_window();
    DEBUG_EXPECT_TRUE(glfw_config.backend == audio::audio_backend_type::sdl2);
    DEBUG_EXPECT_TRUE(glfw_config.framework == audio::window_framework::glfw);
}

DEBUG_TEST(audio_types, data_container) {
    audio::audio_data data;
    DEBUG_EXPECT_FALSE(data.is_valid());
    DEBUG_EXPECT_EQ(data.total_samples(), static_cast<size_t>(0));
    DEBUG_EXPECT_FLOAT_EQ(data.duration, 0.0, 1e-12);
    DEBUG_EXPECT_TRUE(data.format == audio::audio_file_format::unknown);

    data.samples = {1, 2, 3, 4, 5, 6, 7, 8};
    data.spec.sample_rate = 44100;
    data.spec.channels = 2;
    data.spec.format = audio::audio_format::s16;
    data.duration = 1.5;
    data.format = audio::audio_file_format::wav;

    DEBUG_EXPECT_TRUE(data.is_valid());
    DEBUG_EXPECT_EQ(data.total_samples(), static_cast<size_t>(2));
    DEBUG_EXPECT_FLOAT_EQ(data.duration, 1.5, 1e-12);

    data.clear();
    DEBUG_EXPECT_TRUE(data.samples.empty());
    DEBUG_EXPECT_FLOAT_EQ(data.duration, 0.0, 1e-12);
    DEBUG_EXPECT_FALSE(data.is_valid());

    // 规格非法时不应发生除零
    audio::audio_data bad_spec;
    bad_spec.samples = {1, 2};
    bad_spec.spec.channels = 0;
    DEBUG_EXPECT_FALSE(bad_spec.is_valid());
    DEBUG_EXPECT_EQ(bad_spec.total_samples(), static_cast<size_t>(0));

    audio::audio_data bad_rate;
    bad_rate.samples = {1, 2, 3, 4};
    bad_rate.spec.sample_rate = 0;
    DEBUG_EXPECT_FALSE(bad_rate.is_valid());

    audio::audio_device_info info;
    DEBUG_EXPECT_TRUE(info.name.empty());
    DEBUG_EXPECT_FALSE(info.is_default);
    DEBUG_EXPECT_FALSE(info.is_input);
    DEBUG_EXPECT_EQ(info.spec.sample_rate, 44100);
}

DEBUG_TEST(audio_types, error_messages) {
    const audio::audio_error plain("初始化失败");
    DEBUG_EXPECT_STREQ(plain.what(), "初始化失败");

    const audio::audio_error with_backend("设备不可用", audio::audio_backend_type::openal);
    DEBUG_EXPECT_STREQ(with_backend.what(), "[openal] 设备不可用");

    // 可按 std::runtime_error 捕获
    bool caught = false;
    try {
        throw audio::audio_error("播放失败", audio::audio_backend_type::sdl2);
    } catch (const std::runtime_error& e) {
        caught = std::string(e.what()) == "[sdl2] 播放失败";
    }
    DEBUG_EXPECT_TRUE(caught);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
