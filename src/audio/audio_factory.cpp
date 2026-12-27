/**
 * @file audio_factory.cpp
 * @brief 音频后端注册中心、工厂与全局管理器的实现
 *
 * 对应 include/audio/audio_factory.h。
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================
#include "audio/audio_factory.h"

#if defined(DSWY_AUDIO_HAS_SDL2)
#  include "audio/sdl2/sdl2_audio.h"
#endif

#include <utility>

// ==============================================================================
// 变量别名向后兼容区（本实现 TU 无局部别名，旧名由头文件别名区统一映射）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace audio {

namespace {

// 将随库编译进来的内置后端登记到指定注册中心；未编入 SDL2 时为空操作。
void register_builtin_backends_into(audio_backend_registry& registry) {
#if defined(DSWY_AUDIO_HAS_SDL2)
    registry.register_backend(
        audio_backend_type::sdl2,
        []() -> std::unique_ptr<audio_system> {
            return std::make_unique<sdl2_audio_system>();
        });
#else
    (void)registry;
#endif
}

} // namespace

void register_builtin_backends() {
    register_builtin_backends_into(audio_backend_registry::instance());
}

audio_backend_registry& audio_backend_registry::instance() {
    static audio_backend_registry registry;
    // 惰性登记内置后端：仅在注册中心单例首次构造后执行一次，
    // 保证静态库链接时 sdl2_audio 目标文件被拉入；clear() 之后不再自动恢复。
    static const bool builtin_registered = []() {
        register_builtin_backends_into(registry);
        return true;
    }();
    (void)builtin_registered;
    return registry;
}

void audio_backend_registry::register_backend(audio_backend_type type, audio_system_creator creator) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (creators_.find(type) == creators_.end()) {
        creators_.emplace(type, std::move(creator));
    }
}

bool audio_backend_registry::is_backend_registered(audio_backend_type type) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return creators_.find(type) != creators_.end();
}

std::unique_ptr<audio_system> audio_backend_registry::create_system(audio_backend_type type) {
    audio_system_creator creator;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = creators_.find(type);
        if (it != creators_.end()) {
            creator = it->second;
        }
    }
    if (!creator) {
        throw audio_error("未注册的音频后端类型: " + to_string(type));
    }
    // 工厂函数在锁外调用，避免后端构造过程回调注册中心造成死锁。
    return creator();
}

std::vector<audio_backend_type> audio_backend_registry::get_registered_types() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<audio_backend_type> types;
    types.reserve(creators_.size());
    for (const auto& pair : creators_) {
        types.push_back(pair.first);
    }
    return types;
}

void audio_backend_registry::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    creators_.clear();
}

audio_backend_auto_register::audio_backend_auto_register(
    audio_backend_type type, audio_backend_registry::audio_system_creator creator) {
    audio_backend_registry::instance().register_backend(type, std::move(creator));
}

std::unique_ptr<audio_system> audio_factory::create(audio_backend_type type) {
    return audio_backend_registry::instance().create_system(type);
}

std::unique_ptr<audio_system> audio_factory::create(const audio_config& config) {
    auto system = audio_backend_registry::instance().create_system(config.backend);
    if (system && !system->initialize(config)) {
        throw audio_error("音频系统初始化失败", config.backend);
    }
    return system;
}

std::unique_ptr<audio_system> audio_factory::create_default() {
    return create(audio_config::create_default());
}

std::unique_ptr<audio_system> audio_factory::create_for_sdl2_window() {
    return create(audio_config::for_sdl2_window());
}

std::unique_ptr<audio_system> audio_factory::create_for_glfw_window() {
    return create(audio_config::for_glfw_window());
}

bool audio_factory::is_backend_available(audio_backend_type type) {
    return audio_backend_registry::instance().is_backend_registered(type);
}

std::vector<audio_backend_type> audio_factory::get_available_backends() {
    return audio_backend_registry::instance().get_registered_types();
}

audio_manager& audio_manager::instance() {
    static audio_manager manager;
    return manager;
}

bool audio_manager::initialize(const audio_config& config) {
    if (system_ && system_->is_initialized()) {
        return true;  // 已初始化
    }
    try {
        system_ = audio_factory::create(config);
        return system_ && system_->is_initialized();
    } catch (const audio_error&) {
        return false;
    }
}

bool audio_manager::initialize_default() {
    return initialize(audio_config::create_default());
}

void audio_manager::shutdown() {
    if (system_) {
        system_->shutdown();
        system_.reset();
    }
}

audio_system* audio_manager::get_system() {
    return system_.get();
}

bool audio_manager::is_initialized() const {
    return system_ && system_->is_initialized();
}

int audio_manager::play_sound(const std::string& file_path, float volume, bool loop) {
    if (system_) {
        return system_->play_sound(file_path, volume, loop);
    }
    return -1;
}

void audio_manager::stop_sound(int clip_id) {
    if (system_) {
        system_->stop_sound(clip_id);
    }
}

void audio_manager::set_master_volume(float volume) {
    if (system_) {
        system_->set_master_volume(volume);
    }
}

float audio_manager::get_master_volume() const {
    if (system_) {
        return system_->get_master_volume();
    }
    return 0.0f;
}

} // namespace audio
