/**
 * @file test_audio_factory.cpp
 * @brief audio 工厂、注册中心与全局管理器测试（debug::test）
 *
 * 覆盖内置后端注册（SDL2 条件）、后端注册与创建、重复注册忽略、
 * 未知与无后端错误路径、配置解析与后端选择、初始化失败路径与清理恢复。
 * 本测试不打开真实音频设备：SDL2 后端只做不初始化设备的创建与探测。
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================
#include <debug/test.hpp>

#include "audio/audio_factory.h"
#include "audio/audio_interface.h"
#include "audio/audio_types.h"

#include <memory>
#include <string>
#include <vector>

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace {

// 测试用内存后端：不接触任何真实设备，可控制初始化结果
class FakeSystem : public audio::audio_system {
public:
    FakeSystem(audio::audio_backend_type type, bool initialize_result)
        : type_(type), initialize_result_(initialize_result) {}

    bool initialize(const audio::audio_config& config) override {
        config_ = config;
        initialized_ = initialize_result_;
        return initialize_result_;
    }

    void shutdown() override {
        initialized_ = false;
    }

    bool is_initialized() const override {
        return initialized_;
    }

    audio::audio_device* get_device() override {
        return nullptr;
    }

    audio::audio_mixer* get_mixer() override {
        return nullptr;
    }

    int play_sound(const std::string& file_path, float volume, bool loop) override {
        (void)file_path;
        (void)volume;
        (void)loop;
        return initialized_ ? kPlaySoundResult : -1;
    }

    void stop_sound(int clip_id) override {
        last_stopped_clip_ = clip_id;
    }

    void set_master_volume(float volume) override {
        master_volume_ = volume;
    }

    float get_master_volume() const override {
        return master_volume_;
    }

    audio::audio_backend_type get_backend_type() const override {
        return type_;
    }

    audio::window_framework get_window_framework() const override {
        return config_.framework;
    }

    static constexpr int kPlaySoundResult = 7;

private:
    audio::audio_backend_type type_;
    bool initialize_result_ = false;
    bool initialized_ = false;
    audio::audio_config config_;
    float master_volume_ = 1.0f;
    int last_stopped_clip_ = -1;
};

std::unique_ptr<audio::audio_system> make_openal_success() {
    return std::make_unique<FakeSystem>(audio::audio_backend_type::openal, true);
}

std::unique_ptr<audio::audio_system> make_wasapi_failure() {
    return std::make_unique<FakeSystem>(audio::audio_backend_type::wasapi, false);
}

void ensure_fake_backends() {
    auto& registry = audio::audio_backend_registry::instance();
    registry.register_backend(audio::audio_backend_type::openal, make_openal_success);
    registry.register_backend(audio::audio_backend_type::wasapi, make_wasapi_failure);
}

bool contains_backend(const std::vector<audio::audio_backend_type>& types, audio::audio_backend_type type) {
    for (const auto& item : types) {
        if (item == type) {
            return true;
        }
    }
    return false;
}

} // namespace

DEBUG_TEST(audio_factory, builtin_backend_registration) {
    audio::register_builtin_backends();

#if defined(DSWY_AUDIO_HAS_SDL2)
    DEBUG_EXPECT_TRUE(audio::audio_factory::is_backend_available(audio::audio_backend_type::sdl2));
    DEBUG_EXPECT_TRUE(contains_backend(audio::audio_factory::get_available_backends(),
                                       audio::audio_backend_type::sdl2));

    // 创建 SDL2 系统不初始化设备，不接触真实声卡
    auto system = audio::audio_factory::create(audio::audio_backend_type::sdl2);
    DEBUG_EXPECT_TRUE(system != nullptr);
    if (system) {
        DEBUG_EXPECT_TRUE(system->get_backend_type() == audio::audio_backend_type::sdl2);
        DEBUG_EXPECT_FALSE(system->is_initialized());
        DEBUG_EXPECT_TRUE(system->get_device() != nullptr);
        DEBUG_EXPECT_TRUE(system->get_mixer() != nullptr);
    }
#else
    // 未编入 SDL2 后端：默认后端不可用，默认创建走无后端错误路径
    DEBUG_EXPECT_FALSE(audio::audio_factory::is_backend_available(audio::audio_backend_type::sdl2));
    DEBUG_EXPECT_THROW(audio::audio_factory::create(audio::audio_backend_type::sdl2), audio::audio_error);
    DEBUG_EXPECT_THROW(audio::audio_factory::create_default(), audio::audio_error);
#endif
}

DEBUG_TEST(audio_factory, register_and_create) {
    ensure_fake_backends();

    DEBUG_EXPECT_TRUE(audio::audio_factory::is_backend_available(audio::audio_backend_type::openal));
    DEBUG_EXPECT_TRUE(contains_backend(audio::audio_backend_registry::instance().get_registered_types(),
                                       audio::audio_backend_type::openal));

    // create(type) 只构造不初始化
    auto system = audio::audio_factory::create(audio::audio_backend_type::openal);
    DEBUG_EXPECT_TRUE(system != nullptr);
    if (system) {
        DEBUG_EXPECT_FALSE(system->is_initialized());
        DEBUG_EXPECT_TRUE(system->get_backend_type() == audio::audio_backend_type::openal);
    }
}

DEBUG_TEST(audio_factory, auto_register_helper) {
    audio::audio_backend_auto_register registration(
        audio::audio_backend_type::coreaudio,
        []() -> std::unique_ptr<audio::audio_system> {
            return std::make_unique<FakeSystem>(audio::audio_backend_type::coreaudio, true);
        });

    DEBUG_EXPECT_TRUE(audio::audio_factory::is_backend_available(audio::audio_backend_type::coreaudio));
    auto system = audio::audio_factory::create(audio::audio_backend_type::coreaudio);
    DEBUG_EXPECT_TRUE(system != nullptr);
    if (system) {
        DEBUG_EXPECT_TRUE(system->get_backend_type() == audio::audio_backend_type::coreaudio);
    }
}

DEBUG_TEST(audio_factory, duplicate_registration_ignored) {
    ensure_fake_backends();

    // wasapi 已登记为“初始化必失败”的工厂；重复登记一个空工厂必须被忽略
    audio::audio_backend_registry::instance().register_backend(
        audio::audio_backend_type::wasapi,
        []() -> std::unique_ptr<audio::audio_system> { return nullptr; });

    auto system = audio::audio_factory::create(audio::audio_backend_type::wasapi);
    DEBUG_EXPECT_TRUE(system != nullptr);
    if (system) {
        DEBUG_EXPECT_FALSE(system->is_initialized());
        DEBUG_EXPECT_TRUE(system->get_backend_type() == audio::audio_backend_type::wasapi);
    }
}

DEBUG_TEST(audio_factory, unknown_backend_errors) {
    DEBUG_EXPECT_FALSE(audio::audio_factory::is_backend_available(audio::audio_backend_type::pulseaudio));
    DEBUG_EXPECT_FALSE(audio::audio_factory::is_backend_available(audio::audio_backend_type::none));

    DEBUG_EXPECT_THROW(audio::audio_factory::create(audio::audio_backend_type::pulseaudio), audio::audio_error);
    DEBUG_EXPECT_THROW(audio::audio_factory::create(audio::audio_backend_type::none), audio::audio_error);
    DEBUG_EXPECT_THROW(audio::audio_backend_registry::instance().create_system(audio::audio_backend_type::pulseaudio),
                       audio::audio_error);

    // 异常文本包含未注册后端名，便于定位
    std::string message;
    try {
        audio::audio_factory::create(audio::audio_backend_type::pulseaudio);
    } catch (const audio::audio_error& e) {
        message = e.what();
    }
    DEBUG_EXPECT_TRUE(message.find("pulseaudio") != std::string::npos);
}

DEBUG_TEST(audio_factory, config_parsing_and_backend_selection) {
    ensure_fake_backends();

    // 字符串解析：openal 映射到对应后端并驱动后端选择
    const audio::audio_backend_type parsed = audio::backend_from_string("openal");
    DEBUG_EXPECT_TRUE(parsed == audio::audio_backend_type::openal);

    audio::audio_config config = audio::audio_config::create_default();
    config.backend = parsed;
    config.framework = audio::window_framework::glfw;
    config.output_spec.sample_rate = 48000;
    config.output_spec.channels = 2;

    auto system = audio::audio_factory::create(config);
    DEBUG_EXPECT_TRUE(system != nullptr);
    if (system) {
        DEBUG_EXPECT_TRUE(system->get_backend_type() == audio::audio_backend_type::openal);
        DEBUG_EXPECT_TRUE(system->is_initialized());
        DEBUG_EXPECT_TRUE(system->get_window_framework() == audio::window_framework::glfw);
    }

    // 未登记后端的配置在创建阶段抛 audio_error
    // DEBUG_EXPECT_THROW 内部 lambda 不捕获局部变量，故直接构造配置实参
    DEBUG_EXPECT_THROW(
        audio::audio_factory::create(audio::audio_config{audio::backend_from_string("pulseaudio")}),
        audio::audio_error);

    // 已登记但初始化失败的后端同样抛 audio_error
    DEBUG_EXPECT_THROW(
        audio::audio_factory::create(audio::audio_config{audio::audio_backend_type::wasapi}),
        audio::audio_error);
}

DEBUG_TEST(audio_factory, manager_lifecycle_and_forwarding) {
    ensure_fake_backends();
    auto& manager = audio::audio_manager::instance();
    manager.shutdown();

    DEBUG_EXPECT_FALSE(manager.is_initialized());
    DEBUG_EXPECT_TRUE(manager.get_system() == nullptr);
    DEBUG_EXPECT_EQ(manager.play_sound("missing.wav"), -1);

    audio::audio_config config = audio::audio_config::create_default();
    config.backend = audio::audio_backend_type::openal;
    DEBUG_EXPECT_TRUE(manager.initialize(config));
    DEBUG_EXPECT_TRUE(manager.is_initialized());
    DEBUG_EXPECT_TRUE(manager.get_system() != nullptr);

    // 便捷方法转发到全局系统
    DEBUG_EXPECT_EQ(manager.play_sound("missing.wav"), FakeSystem::kPlaySoundResult);
    manager.set_master_volume(0.25f);
    DEBUG_EXPECT_FLOAT_EQ(manager.get_master_volume(), 0.25, 1e-6);
    manager.stop_sound(123);

    // 已初始化时重复 initialize 直接成功
    DEBUG_EXPECT_TRUE(manager.initialize(config));

    manager.shutdown();
    DEBUG_EXPECT_FALSE(manager.is_initialized());
    DEBUG_EXPECT_TRUE(manager.get_system() == nullptr);
    DEBUG_EXPECT_EQ(manager.play_sound("missing.wav"), -1);

    // 初始化失败：manager 捕获 audio_error 并返回 false
    audio::audio_config failing = audio::audio_config::create_default();
    failing.backend = audio::audio_backend_type::wasapi;
    DEBUG_EXPECT_FALSE(manager.initialize(failing));
    DEBUG_EXPECT_FALSE(manager.is_initialized());
    manager.shutdown();
}

DEBUG_TEST(audio_factory, clear_and_restore_backends) {
    auto& registry = audio::audio_backend_registry::instance();
    registry.clear();

    // 无后端路径：注册中心为空，所有创建均抛 audio_error
    DEBUG_EXPECT_TRUE(registry.get_registered_types().empty());
    DEBUG_EXPECT_FALSE(audio::audio_factory::is_backend_available(audio::audio_backend_type::sdl2));
    DEBUG_EXPECT_FALSE(audio::audio_factory::is_backend_available(audio::audio_backend_type::openal));
    DEBUG_EXPECT_THROW(audio::audio_factory::create(audio::audio_backend_type::sdl2), audio::audio_error);
    DEBUG_EXPECT_THROW(audio::audio_factory::create(audio::audio_backend_type::openal), audio::audio_error);

    // 恢复内置后端与测试用后端，避免影响后续用例与同级测试
    audio::register_builtin_backends();
    ensure_fake_backends();

#if defined(DSWY_AUDIO_HAS_SDL2)
    DEBUG_EXPECT_TRUE(audio::audio_factory::is_backend_available(audio::audio_backend_type::sdl2));
#else
    DEBUG_EXPECT_FALSE(audio::audio_factory::is_backend_available(audio::audio_backend_type::sdl2));
#endif
    DEBUG_EXPECT_TRUE(audio::audio_factory::is_backend_available(audio::audio_backend_type::openal));
    DEBUG_EXPECT_TRUE(audio::audio_factory::is_backend_available(audio::audio_backend_type::wasapi));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
