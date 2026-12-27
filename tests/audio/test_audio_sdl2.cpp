/**
 * @file test_audio_sdl2.cpp
 * @brief SDL2 音频后端非设备路径测试（debug::test）
 *
 * 仅在 dswy_audio 编入 SDL2 后端时构建。覆盖无需打开音频设备的确定性行为：
 * 片段对象默认态、音量钳制、回调触发，设备规格判断，混音器轨道管理，
 * 系统未初始化时的安全返回。真实设备初始化不在自动测试内进行（避免无声卡
 * 环境卡死或把环境故障伪装为通过）。
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================
#include <debug/test.hpp>

#include "audio/audio_factory.h"
#include "audio/sdl2/sdl2_audio.h"

#include <memory>

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
DEBUG_TEST(audio_sdl2, clip_default_state_and_controls) {
    audio::sdl2_audio_clip clip;

    DEBUG_EXPECT_FALSE(clip.is_valid());
    DEBUG_EXPECT_TRUE(clip.get_chunk() == nullptr);
    DEBUG_EXPECT_TRUE(clip.get_music() == nullptr);
    DEBUG_EXPECT_FALSE(clip.is_music());
    DEBUG_EXPECT_EQ(clip.get_channel(), -1);
    DEBUG_EXPECT_GT(clip.get_id(), 0);
    DEBUG_EXPECT_FLOAT_EQ(clip.get_duration(), 0.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(clip.get_position(), 0.0, 1e-12);
    DEBUG_EXPECT_TRUE(clip.get_state() == audio::audio_state::stopped);
    DEBUG_EXPECT_FALSE(clip.is_playing());
    DEBUG_EXPECT_FALSE(clip.is_looping());
    DEBUG_EXPECT_EQ(clip.get_spec().sample_rate, 44100);

    // 音量钳制到 0.0 ~ 1.0，未加载资源时只更新成员状态
    clip.set_volume(2.0f);
    DEBUG_EXPECT_FLOAT_EQ(clip.get_volume(), 1.0, 1e-6);
    clip.set_volume(-1.0f);
    DEBUG_EXPECT_FLOAT_EQ(clip.get_volume(), 0.0, 1e-6);
    clip.set_volume(0.5f);
    DEBUG_EXPECT_FLOAT_EQ(clip.get_volume(), 0.5, 1e-6);

    clip.set_loop(true);
    DEBUG_EXPECT_TRUE(clip.is_looping());
    clip.set_loop(false);
    DEBUG_EXPECT_FALSE(clip.is_looping());

    // 无效片段 play 不改变状态
    clip.play();
    DEBUG_EXPECT_TRUE(clip.get_state() == audio::audio_state::stopped);

    // 片段 ID 全进程单调递增且互不相同
    audio::sdl2_audio_clip second;
    DEBUG_EXPECT_GT(second.get_id(), clip.get_id());
}

DEBUG_TEST(audio_sdl2, clip_callback_and_unsupported_stream) {
    audio::sdl2_audio_clip clip;

    int callback_id = -1;
    clip.set_complete_callback([&callback_id](int id) { callback_id = id; });
    clip.on_playback_complete();
    DEBUG_EXPECT_EQ(callback_id, clip.get_id());
    DEBUG_EXPECT_TRUE(clip.get_state() == audio::audio_state::stopped);

    // 流式回调播放当前未实现，必须如实返回 false
    DEBUG_EXPECT_FALSE(clip.load_from_callback(nullptr, audio::audio_spec{}));
}

DEBUG_TEST(audio_sdl2, device_spec_support_without_open) {
    audio::sdl2_audio_device device;

    DEBUG_EXPECT_FALSE(device.is_initialized());
    DEBUG_EXPECT_TRUE(device.get_backend_type() == audio::audio_backend_type::sdl2);
    DEBUG_EXPECT_EQ(device.get_master_volume(), 1.0f);

    audio::audio_spec good;
    good.sample_rate = 48000;
    good.channels = 2;
    DEBUG_EXPECT_TRUE(device.is_spec_supported(good));

    audio::audio_spec mono = good;
    mono.channels = 1;
    DEBUG_EXPECT_TRUE(device.is_spec_supported(mono));

    audio::audio_spec too_many = good;
    too_many.channels = 3;
    DEBUG_EXPECT_FALSE(device.is_spec_supported(too_many));

    audio::audio_spec no_channels = good;
    no_channels.channels = 0;
    DEBUG_EXPECT_FALSE(device.is_spec_supported(no_channels));

    audio::audio_spec bad_rate = good;
    bad_rate.sample_rate = 0;
    DEBUG_EXPECT_FALSE(device.is_spec_supported(bad_rate));

    // 未打开设备时关闭为空操作
    device.shutdown();
    DEBUG_EXPECT_FALSE(device.is_initialized());
}

DEBUG_TEST(audio_sdl2, mixer_track_management) {
    audio::sdl2_audio_mixer mixer;

    DEBUG_EXPECT_EQ(mixer.get_track_count(), 0);
    const int first = mixer.create_track();
    const int second = mixer.create_track();
    DEBUG_EXPECT_EQ(first, 0);
    DEBUG_EXPECT_EQ(second, 1);
    DEBUG_EXPECT_EQ(mixer.get_track_count(), 2);

    DEBUG_EXPECT_FLOAT_EQ(mixer.get_track_volume(first), 1.0, 1e-6);
    mixer.set_track_volume(first, 2.0f);
    DEBUG_EXPECT_FLOAT_EQ(mixer.get_track_volume(first), 1.0, 1e-6);
    mixer.set_track_volume(first, 0.25f);
    DEBUG_EXPECT_FLOAT_EQ(mixer.get_track_volume(first), 0.25, 1e-6);

    mixer.set_global_volume(0.5f);
    DEBUG_EXPECT_FLOAT_EQ(mixer.get_global_volume(), 0.5, 1e-6);
    mixer.set_global_volume(-3.0f);
    DEBUG_EXPECT_FLOAT_EQ(mixer.get_global_volume(), 0.0, 1e-6);

    // 不存在的轨道：控制与查询返回失败值
    DEBUG_EXPECT_FALSE(mixer.play_on_track(999, nullptr));
    DEBUG_EXPECT_FLOAT_EQ(mixer.get_track_volume(999), 0.0, 1e-6);
    DEBUG_EXPECT_FALSE(mixer.is_track_playing(999));
    mixer.pause_track(999);
    mixer.resume_track(999);
    mixer.stop_track(999);
    mixer.set_track_volume(999, 0.1f);
    mixer.remove_track(999);
    DEBUG_EXPECT_EQ(mixer.get_track_count(), 2);

    // 有效轨道上挂无效片段：轨道成立但片段本身不播放
    audio::sdl2_audio_clip clip;
    clip.set_volume(1.0f);
    mixer.set_global_volume(1.0f);
    mixer.set_track_volume(first, 0.5f);
    DEBUG_EXPECT_TRUE(mixer.play_on_track(first, &clip));
    DEBUG_EXPECT_FLOAT_EQ(clip.get_volume(), 0.5, 1e-6);
    DEBUG_EXPECT_FALSE(mixer.is_track_playing(first));

    mixer.pause_all();
    mixer.resume_all();
    mixer.stop_all();

    mixer.remove_track(first);
    DEBUG_EXPECT_EQ(mixer.get_track_count(), 1);
    mixer.remove_track(second);
    DEBUG_EXPECT_EQ(mixer.get_track_count(), 0);
}

DEBUG_TEST(audio_sdl2, system_not_initialized_is_safe) {
    audio::sdl2_audio_system system;

    DEBUG_EXPECT_FALSE(system.is_initialized());
    DEBUG_EXPECT_TRUE(system.get_backend_type() == audio::audio_backend_type::sdl2);
    DEBUG_EXPECT_TRUE(system.get_window_framework() == audio::window_framework::none);
    DEBUG_EXPECT_TRUE(system.get_device() != nullptr);
    DEBUG_EXPECT_TRUE(system.get_mixer() != nullptr);

    // 未初始化时播放直接失败返回 -1，不访问音频设备
    DEBUG_EXPECT_EQ(system.play_sound("missing.wav", 1.0f, false), -1);
    DEBUG_EXPECT_FLOAT_EQ(system.get_master_volume(), 1.0, 1e-6);
    system.set_master_volume(0.3f);
    DEBUG_EXPECT_FLOAT_EQ(system.get_master_volume(), 0.3, 1e-6);
    system.stop_sound(1);
    system.shutdown();
    DEBUG_EXPECT_FALSE(system.is_initialized());
}

DEBUG_TEST(audio_sdl2, registered_backend_creates_sdl2_system) {
    audio::register_builtin_backends();
    DEBUG_EXPECT_TRUE(audio::audio_factory::is_backend_available(audio::audio_backend_type::sdl2));

    auto system = audio::audio_factory::create(audio::audio_backend_type::sdl2);
    DEBUG_EXPECT_TRUE(system != nullptr);
    if (system) {
        DEBUG_EXPECT_TRUE(system->get_backend_type() == audio::audio_backend_type::sdl2);
        DEBUG_EXPECT_FALSE(system->is_initialized());
    }
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
