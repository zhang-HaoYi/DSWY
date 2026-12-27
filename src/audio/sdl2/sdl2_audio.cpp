/**
 * @file sdl2_audio.cpp
 * @brief SDL2 音频后端实现
 *
 * 对应 include/audio/sdl2/sdl2_audio.h。
 * 仅在构建时同时找到 SDL2 与 SDL2_mixer 才编入 dswy_audio。
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================
#include "audio/sdl2/sdl2_audio.h"

#include "message/print.hpp"

#include <algorithm>
#include <atomic>
#include <string>
#include <utility>

// ==============================================================================
// 变量别名向后兼容区（本实现 TU 无局部别名，旧名由头文件别名区统一映射）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace audio {

namespace {

// 音频片段编号全进程单调递增
std::atomic<int> g_clip_id_counter{0};

} // namespace

// ------------------------------------------------------------------------------
// sdl2_audio_clip
// ------------------------------------------------------------------------------

sdl2_audio_clip::sdl2_audio_clip()
    : id_(++g_clip_id_counter) {}

sdl2_audio_clip::~sdl2_audio_clip() {
    stop();
    if (chunk_) {
        Mix_FreeChunk(chunk_);
        chunk_ = nullptr;
    }
    if (music_) {
        Mix_FreeMusic(music_);
        music_ = nullptr;
    }
}

bool sdl2_audio_clip::load_from_file(const std::string& file_path) {
    // 先尝试作为音效加载
    chunk_ = Mix_LoadWAV(file_path.c_str());
    if (chunk_) {
        is_music_ = false;
        duration_ = calculate_chunk_duration(chunk_);
        print(MES::_inf, "<SDL2_Audio> 音效加载成功: " + file_path);
        return true;
    }

    // 尝试作为音乐加载
    music_ = Mix_LoadMUS(file_path.c_str());
    if (music_) {
        is_music_ = true;
        // 音乐时长需要播放后才能获取，这里设为 0
        duration_ = 0.0;
        print(MES::_inf, "<SDL2_Audio> 音乐加载成功: " + file_path);
        return true;
    }

    print(MES::_err, "<SDL2_Audio> 加载音频失败: " + file_path + " - " + std::string(Mix_GetError()));
    return false;
}

bool sdl2_audio_clip::load_from_data(const audio_data& data) {
    if (!data.is_valid()) {
        return false;
    }

    // 从内存创建音频
    SDL_RWops* rw = SDL_RWFromMem(const_cast<uint8_t*>(data.samples.data()),
                                  static_cast<int>(data.samples.size()));
    if (!rw) {
        print(MES::_err, "<SDL2_Audio> 创建内存 RWops 失败");
        return false;
    }

    chunk_ = Mix_LoadWAV_RW(rw, 1);  // 1 表示由 SDL_mixer 自动释放 rw
    if (chunk_) {
        is_music_ = false;
        duration_ = data.duration;
        spec_ = data.spec;
        print(MES::_inf, "<SDL2_Audio> 从内存数据创建音频成功");
        return true;
    }

    print(MES::_err, "<SDL2_Audio> 从内存数据创建音频失败: " + std::string(Mix_GetError()));
    return false;
}

bool sdl2_audio_clip::load_from_callback(audio_data_callback callback, const audio_spec& spec) {
    // 流式播放暂不实现
    (void)callback;
    (void)spec;
    print(MES::_war, "<SDL2_Audio> 流式播放暂不支持");
    return false;
}

double sdl2_audio_clip::get_duration() const {
    return duration_;
}

double sdl2_audio_clip::get_position() const {
    // SDL_mixer 不直接支持获取播放位置
    return 0.0;
}

void sdl2_audio_clip::set_position(double position) {
    // SDL_mixer 对音效不支持定位
    (void)position;
    if (is_music_ && music_) {
        Mix_RewindMusic();
        // Mix_SetMusicPosition 需要特定格式支持
    }
}

audio_spec sdl2_audio_clip::get_spec() const {
    return spec_;
}

float sdl2_audio_clip::get_volume() const {
    return volume_;
}

void sdl2_audio_clip::set_volume(float volume) {
    volume_ = std::clamp(volume, 0.0f, 1.0f);
    if (chunk_) {
        // SDL_mixer 音量范围是 0-128
        Mix_VolumeChunk(chunk_, static_cast<int>(volume_ * MIX_MAX_VOLUME));
    }
}

int sdl2_audio_clip::get_id() const {
    return id_;
}

bool sdl2_audio_clip::is_valid() const {
    return chunk_ != nullptr || music_ != nullptr;
}

void sdl2_audio_clip::play() {
    if (!is_valid()) return;

    if (is_music_ && music_) {
        Mix_PlayMusic(music_, loop_ ? -1 : 0);
    } else if (chunk_) {
        channel_ = Mix_PlayChannel(-1, chunk_, 0);
        if (channel_ >= 0) {
            Mix_Volume(channel_, static_cast<int>(volume_ * MIX_MAX_VOLUME));
        }
    }
    state_ = audio_state::playing;
}

void sdl2_audio_clip::pause() {
    if (state_ != audio_state::playing) return;

    if (is_music_) {
        Mix_PauseMusic();
    } else if (channel_ >= 0) {
        Mix_Pause(channel_);
    }
    state_ = audio_state::paused;
}

void sdl2_audio_clip::stop() {
    if (is_music_) {
        Mix_HaltMusic();
    } else if (channel_ >= 0) {
        Mix_HaltChannel(channel_);
        channel_ = -1;
    }
    state_ = audio_state::stopped;
}

audio_state sdl2_audio_clip::get_state() const {
    return state_;
}

bool sdl2_audio_clip::is_playing() const {
    if (is_music_) {
        return Mix_PlayingMusic() != 0;
    } else if (channel_ >= 0) {
        return Mix_Playing(channel_) != 0;
    }
    return false;
}

void sdl2_audio_clip::set_loop(bool loop) {
    loop_ = loop;
}

bool sdl2_audio_clip::is_looping() const {
    return loop_;
}

void sdl2_audio_clip::set_complete_callback(playback_complete_callback callback) {
    complete_callback_ = std::move(callback);
}

void sdl2_audio_clip::on_playback_complete() {
    state_ = audio_state::stopped;
    if (complete_callback_) {
        complete_callback_(id_);
    }
}

double sdl2_audio_clip::calculate_chunk_duration(Mix_Chunk* chunk) {
    if (!chunk || !chunk->abuf) return 0.0;

    // 获取音频格式
    int frequency = 0;
    Uint16 format = 0;
    int channels = 0;
    Mix_QuerySpec(&frequency, &format, &channels);

    if (frequency == 0) return 0.0;

    // 计算每采样字节数
    int bytes_per_sample = 2;  // 默认 16 位
    switch (format) {
    case AUDIO_U8:
    case AUDIO_S8:
        bytes_per_sample = 1;
        break;
    case AUDIO_U16:
    case AUDIO_S16:
    case AUDIO_U16MSB:
    case AUDIO_S16MSB:
        bytes_per_sample = 2;
        break;
    case AUDIO_S32:
    case AUDIO_S32MSB:
    case AUDIO_F32:
    case AUDIO_F32MSB:
        bytes_per_sample = 4;
        break;
    default:
        break;
    }

    int bytes_per_frame = bytes_per_sample * channels;
    if (bytes_per_frame == 0) return 0.0;

    return static_cast<double>(chunk->alen) / (frequency * bytes_per_frame);
}

// ------------------------------------------------------------------------------
// sdl2_audio_device
// ------------------------------------------------------------------------------

sdl2_audio_device::~sdl2_audio_device() {
    shutdown();
}

bool sdl2_audio_device::initialize(const audio_config& config) {
    if (initialized_) {
        return true;
    }

    config_ = config;
    window_framework_ = config.framework;

    // 根据窗口框架决定初始化方式
    bool sdl_audio_inited = false;

    if (config.framework == window_framework::sdl2) {
        // SDL2 窗口模式：音频子系统可能已由 sdl2_init 初始化
        sdl_audio_inited = (SDL_WasInit(SDL_INIT_AUDIO) != 0);
        if (!sdl_audio_inited) {
            // 单独初始化音频子系统
            if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
                print(MES::_err, "<SDL2_Audio_Device> SDL 音频子系统初始化失败: " + std::string(SDL_GetError()));
                return false;
            }
            sdl_audio_inited = true;
            owns_sdl_audio_ = true;
        }
    } else if (config.framework == window_framework::glfw) {
        // GLFW 窗口模式：需要单独初始化 SDL 音频
        if (SDL_WasInit(SDL_INIT_AUDIO) == 0) {
            if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
                print(MES::_err, "<SDL2_Audio_Device> SDL 音频子系统初始化失败: " + std::string(SDL_GetError()));
                return false;
            }
            owns_sdl_audio_ = true;
        }
    } else {
        // 独立模式：初始化整个 SDL（仅音频）
        if (SDL_Init(SDL_INIT_AUDIO) != 0) {
            print(MES::_err, "<SDL2_Audio_Device> SDL 初始化失败: " + std::string(SDL_GetError()));
            return false;
        }
        owns_sdl_audio_ = true;
    }

    // 初始化 SDL_mixer
    int frequency = config.output_spec.sample_rate;
    Uint16 format = AUDIO_S16;  // 默认 16 位有符号
    int channels = config.output_spec.channels;
    int chunksize = config.output_spec.buffer_size;

    if (Mix_OpenAudio(frequency, format, channels, chunksize) != 0) {
        print(MES::_err, "<SDL2_Audio_Device> SDL_mixer 初始化失败: " + std::string(Mix_GetError()));
        // 失败路径回收本设备持有的 SDL 音频子系统，避免析构提前返回造成泄漏
        if (owns_sdl_audio_) {
            if (window_framework_ == window_framework::none) {
                SDL_Quit();
            } else {
                SDL_QuitSubSystem(SDL_INIT_AUDIO);
            }
            owns_sdl_audio_ = false;
        }
        return false;
    }

    // 设置混音通道数
    Mix_AllocateChannels(32);  // 支持 32 个同时播放的音效

    // 设置音频完成回调
    Mix_ChannelFinished(channel_finished_callback);
    Mix_HookMusicFinished(music_finished_callback);

    initialized_ = true;
    print(MES::_inf, "<SDL2_Audio_Device> 初始化成功");
    return true;
}

void sdl2_audio_device::shutdown() {
    if (!initialized_) return;

    // 停止所有音频
    Mix_HaltChannel(-1);
    Mix_HaltMusic();

    // 关闭 SDL_mixer
    Mix_CloseAudio();

    // 如果拥有 SDL 音频子系统，则关闭它
    if (owns_sdl_audio_) {
        if (window_framework_ == window_framework::none) {
            SDL_Quit();
        } else {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
        }
        owns_sdl_audio_ = false;
    }

    initialized_ = false;
    print(MES::_inf, "<SDL2_Audio_Device> 已关闭");
}

bool sdl2_audio_device::is_initialized() const {
    return initialized_;
}

audio_backend_type sdl2_audio_device::get_backend_type() const {
    return audio_backend_type::sdl2;
}

window_framework sdl2_audio_device::get_window_framework() const {
    return window_framework_;
}

std::vector<audio_device_info> sdl2_audio_device::get_output_devices() {
    std::vector<audio_device_info> devices;

    // SDL_mixer 不直接支持枚举设备，返回默认设备
    audio_device_info default_device;
    default_device.name = "Default Audio Device";
    default_device.is_default = true;
    default_device.is_input = false;

    int frequency = 0;
    Uint16 format = 0;
    int channels = 0;
    if (initialized_ && Mix_QuerySpec(&frequency, &format, &channels)) {
        default_device.spec.sample_rate = frequency;
        default_device.spec.channels = channels;
    }

    devices.push_back(default_device);
    return devices;
}

std::vector<audio_device_info> sdl2_audio_device::get_input_devices() {
    // SDL_mixer 不支持录音
    return {};
}

audio_device_info sdl2_audio_device::get_current_output_device() const {
    audio_device_info info;
    info.name = "Default Audio Device";
    info.is_default = true;
    info.is_input = false;

    int frequency = 0;
    Uint16 format = 0;
    int channels = 0;
    if (initialized_ && Mix_QuerySpec(&frequency, &format, &channels)) {
        info.spec.sample_rate = frequency;
        info.spec.channels = channels;
    }

    return info;
}

bool sdl2_audio_device::set_output_device(const std::string& device_name) {
    // SDL_mixer 不支持动态切换设备
    (void)device_name;
    print(MES::_war, "<SDL2_Audio_Device> 不支持动态切换音频设备");
    return false;
}

std::unique_ptr<audio_clip> sdl2_audio_device::create_clip() {
    return std::make_unique<sdl2_audio_clip>();
}

std::unique_ptr<audio_clip> sdl2_audio_device::create_clip_from_file(const std::string& file_path) {
    auto clip = std::make_unique<sdl2_audio_clip>();
    if (clip->load_from_file(file_path)) {
        return clip;
    }
    return nullptr;
}

float sdl2_audio_device::get_master_volume() const {
    return master_volume_;
}

void sdl2_audio_device::set_master_volume(float volume) {
    master_volume_ = std::clamp(volume, 0.0f, 1.0f);
    if (!initialized_) {
        return;  // 未打开音频设备时不调用 SDL_mixer
    }
    // 设置所有通道的音量
    Mix_Volume(-1, static_cast<int>(master_volume_ * MIX_MAX_VOLUME));
    // 设置音乐音量
    Mix_VolumeMusic(static_cast<int>(master_volume_ * MIX_MAX_VOLUME));
}

void sdl2_audio_device::pause_all() {
    if (!initialized_) {
        return;
    }
    Mix_Pause(-1);  // 暂停所有通道
    Mix_PauseMusic();
}

void sdl2_audio_device::resume_all() {
    if (!initialized_) {
        return;
    }
    Mix_Resume(-1);  // 恢复所有通道
    Mix_ResumeMusic();
}

void sdl2_audio_device::stop_all() {
    if (!initialized_) {
        return;
    }
    Mix_HaltChannel(-1);  // 停止所有通道
    Mix_HaltMusic();
}

audio_spec sdl2_audio_device::get_output_spec() const {
    audio_spec spec;
    if (!initialized_) {
        return spec;  // 未打开音频设备时返回默认规格
    }
    int frequency = 0;
    Uint16 format = 0;
    int channels = 0;
    if (Mix_QuerySpec(&frequency, &format, &channels)) {
        spec.sample_rate = frequency;
        spec.channels = channels;
        spec.format = sdl_format_to_audio_format(format);
    }
    return spec;
}

bool sdl2_audio_device::is_spec_supported(const audio_spec& spec) const {
    // SDL_mixer 支持常见规格
    return spec.sample_rate > 0 && spec.channels > 0 && spec.channels <= 2;
}

audio_format sdl2_audio_device::sdl_format_to_audio_format(Uint16 sdl_format) {
    switch (sdl_format) {
    case AUDIO_U8:     return audio_format::u8;
    case AUDIO_S8:     return audio_format::s8;
    case AUDIO_U16:    return audio_format::u16;
    case AUDIO_S16:    return audio_format::s16;
    case AUDIO_U16MSB: return audio_format::u16_be;
    case AUDIO_S16MSB: return audio_format::s16_be;
    case AUDIO_S32:    return audio_format::s32;
    case AUDIO_S32MSB: return audio_format::s32_be;
    case AUDIO_F32:    return audio_format::f32;
    case AUDIO_F32MSB: return audio_format::f32_be;
    default:           return audio_format::unknown;
    }
}

void sdl2_audio_device::channel_finished_callback(int channel) {
    print(MES::_inf, "<SDL2_Audio> 通道 " + std::to_string(channel) + " 播放完成");
}

void sdl2_audio_device::music_finished_callback() {
    print(MES::_inf, "<SDL2_Audio> 音乐播放完成");
}

// ------------------------------------------------------------------------------
// sdl2_audio_mixer
// ------------------------------------------------------------------------------

sdl2_audio_mixer::~sdl2_audio_mixer() {
    stop_all();
}

int sdl2_audio_mixer::create_track() {
    std::lock_guard<std::mutex> lock(mutex_);
    int track_id = next_track_id_++;
    tracks_[track_id] = TrackInfo{};
    return track_id;
}

void sdl2_audio_mixer::remove_track(int track_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tracks_.find(track_id);
    if (it != tracks_.end()) {
        // 停止该轨道的播放
        if (it->second.clip_) {
            it->second.clip_->stop();
        }
        tracks_.erase(it);
    }
}

int sdl2_audio_mixer::get_track_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<int>(tracks_.size());
}

bool sdl2_audio_mixer::play_on_track(int track_id, audio_clip* clip) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tracks_.find(track_id);
    if (it == tracks_.end()) {
        return false;
    }

    // 停止当前播放
    if (it->second.clip_) {
        it->second.clip_->stop();
    }

    it->second.clip_ = clip;
    it->second.playing_ = true;

    if (clip) {
        clip->set_volume(it->second.volume_ * global_volume_);
        clip->play();
    }

    return true;
}

void sdl2_audio_mixer::pause_track(int track_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tracks_.find(track_id);
    if (it != tracks_.end() && it->second.clip_) {
        it->second.clip_->pause();
        it->second.playing_ = false;
    }
}

void sdl2_audio_mixer::resume_track(int track_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tracks_.find(track_id);
    if (it != tracks_.end() && it->second.clip_) {
        it->second.clip_->play();
        it->second.playing_ = true;
    }
}

void sdl2_audio_mixer::stop_track(int track_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tracks_.find(track_id);
    if (it != tracks_.end() && it->second.clip_) {
        it->second.clip_->stop();
        it->second.playing_ = false;
    }
}

void sdl2_audio_mixer::set_track_volume(int track_id, float volume) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tracks_.find(track_id);
    if (it != tracks_.end()) {
        it->second.volume_ = std::clamp(volume, 0.0f, 1.0f);
        if (it->second.clip_) {
            it->second.clip_->set_volume(it->second.volume_ * global_volume_);
        }
    }
}

float sdl2_audio_mixer::get_track_volume(int track_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tracks_.find(track_id);
    if (it != tracks_.end()) {
        return it->second.volume_;
    }
    return 0.0f;
}

bool sdl2_audio_mixer::is_track_playing(int track_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tracks_.find(track_id);
    if (it != tracks_.end() && it->second.clip_) {
        return it->second.clip_->is_playing();
    }
    return false;
}

void sdl2_audio_mixer::set_global_volume(float volume) {
    std::lock_guard<std::mutex> lock(mutex_);
    global_volume_ = std::clamp(volume, 0.0f, 1.0f);

    // 更新所有轨道音量
    for (auto& entry : tracks_) {
        TrackInfo& track = entry.second;
        if (track.clip_) {
            track.clip_->set_volume(track.volume_ * global_volume_);
        }
    }
}

float sdl2_audio_mixer::get_global_volume() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return global_volume_;
}

void sdl2_audio_mixer::pause_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& entry : tracks_) {
        TrackInfo& track = entry.second;
        if (track.clip_) {
            track.clip_->pause();
            track.playing_ = false;
        }
    }
}

void sdl2_audio_mixer::resume_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& entry : tracks_) {
        TrackInfo& track = entry.second;
        if (track.clip_ && track.playing_) {
            track.clip_->play();
        }
    }
}

void sdl2_audio_mixer::stop_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& entry : tracks_) {
        TrackInfo& track = entry.second;
        if (track.clip_) {
            track.clip_->stop();
            track.playing_ = false;
        }
    }
}

// ------------------------------------------------------------------------------
// sdl2_audio_system
// ------------------------------------------------------------------------------

sdl2_audio_system::sdl2_audio_system() {
    device_ = std::make_unique<sdl2_audio_device>();
    mixer_ = std::make_unique<sdl2_audio_mixer>();
}

sdl2_audio_system::~sdl2_audio_system() {
    shutdown();
}

bool sdl2_audio_system::initialize(const audio_config& config) {
    if (initialized_) {
        return true;
    }

    if (!device_->initialize(config)) {
        return false;
    }

    config_ = config;
    initialized_ = true;
    print(MES::_inf, "<SDL2_Audio_System> 初始化成功");
    return true;
}

void sdl2_audio_system::shutdown() {
    if (!initialized_) return;

    // 停止所有音频
    stop_all_sounds();

    // 关闭设备
    device_->shutdown();

    initialized_ = false;
    print(MES::_inf, "<SDL2_Audio_System> 已关闭");
}

bool sdl2_audio_system::is_initialized() const {
    return initialized_;
}

audio_device* sdl2_audio_system::get_device() {
    return device_.get();
}

audio_mixer* sdl2_audio_system::get_mixer() {
    return mixer_.get();
}

int sdl2_audio_system::play_sound(const std::string& file_path, float volume, bool loop) {
    if (!initialized_) return -1;

    auto clip = device_->create_clip_from_file(file_path);
    if (!clip) return -1;

    int clip_id = clip->get_id();
    clip->set_volume(volume);
    clip->set_loop(loop);
    clip->play();

    // 存储音频片段
    {
        std::lock_guard<std::mutex> lock(mutex_);
        active_clips_[clip_id] = std::move(clip);
    }

    return clip_id;
}

void sdl2_audio_system::stop_sound(int clip_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = active_clips_.find(clip_id);
    if (it != active_clips_.end()) {
        it->second->stop();
        active_clips_.erase(it);
    }
}

void sdl2_audio_system::set_master_volume(float volume) {
    if (device_) {
        device_->set_master_volume(volume);
    }
}

float sdl2_audio_system::get_master_volume() const {
    if (device_) {
        return device_->get_master_volume();
    }
    return 0.0f;
}

audio_backend_type sdl2_audio_system::get_backend_type() const {
    return audio_backend_type::sdl2;
}

window_framework sdl2_audio_system::get_window_framework() const {
    return config_.framework;
}

void sdl2_audio_system::stop_all_sounds() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& entry : active_clips_) {
        if (entry.second) {
            entry.second->stop();
        }
    }
    active_clips_.clear();
}

// ------------------------------------------------------------------------------
// SDL2 音频后端自动注册
// ------------------------------------------------------------------------------

void register_sdl2_audio_backend() {
    audio_backend_registry::instance().register_backend(
        audio_backend_type::sdl2,
        []() -> std::unique_ptr<audio_system> {
            return std::make_unique<sdl2_audio_system>();
        });
}

namespace {

// 静态初始化阶段自动登记 SDL2 后端；注册中心内部亦会惰性登记内置后端。
audio_backend_auto_register g_sdl2_audio_registration(
    audio_backend_type::sdl2,
    []() -> std::unique_ptr<audio_system> {
        return std::make_unique<sdl2_audio_system>();
    });

} // namespace

} // namespace audio
