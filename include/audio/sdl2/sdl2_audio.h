#pragma once

/**
 * @file sdl2_audio.h
 * @brief SDL2 音频后端实现
 *
 * 实现基于 SDL2 的音频系统，包括：
 * - sdl2_audio_clip: SDL2 音频片段实现
 * - sdl2_audio_device: SDL2 音频设备实现
 * - sdl2_audio_mixer: SDL2 混音器实现
 * - sdl2_audio_system: SDL2 音频系统实现
 *
 * ## 兼容性说明
 *
 * SDL2 音频后端与以下窗口框架兼容：
 * - SDL2 窗口：原生支持，SDL_Init 已包含 SDL_INIT_AUDIO
 * - GLFW 窗口：需要单独初始化 SDL 音频子系统
 *
 * ## 使用示例
 *
 * @code
 * // 使用工厂创建
 * auto system = audio::audio_factory::create_for_sdl2_window();
 * system->play_sound("sound.wav");
 *
 * // 或使用全局管理器
 * audio::audio_manager::instance().initialize_default();
 * audio::audio_manager::instance().play_sound("sound.wav");
 * @endcode
 */

#include "../audio_interface.h"
#include "../audio_factory.h"
#include "../../rhi/sdl2/init.h"
#include "../../message/print.hpp"

#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL2/SDL.h>
#include <SDL2/SDL_mixer.h>

#include <unordered_map>
#include <atomic>
#include <mutex>
#include <queue>

namespace audio {

    // ========== SDL2 音频片段实现 ==========

    /**
     * @brief SDL2 音频片段实现
     *
     * 封装 SDL_mixer 的 Mix_Chunk 和 Mix_Music。
     */
    class sdl2_audio_clip : public audio_clip {
    public:
        sdl2_audio_clip() {
            // 生成唯一ID
            static std::atomic<int> s_id_counter{0};
            m_id = ++s_id_counter;
        }

        ~sdl2_audio_clip() override {
            stop();
            if (m_chunk) {
                Mix_FreeChunk(m_chunk);
                m_chunk = nullptr;
            }
            if (m_music) {
                Mix_FreeMusic(m_music);
                m_music = nullptr;
            }
        }

        // ===== 加载与创建 =====

        bool load_from_file(const std::string& file_path) override {
            // 先尝试作为音效加载
            m_chunk = Mix_LoadWAV(file_path.c_str());
            if (m_chunk) {
                m_is_music = false;
                m_duration = calculate_chunk_duration(m_chunk);
                print(MES::_inf, "<SDL2_Audio> 音效加载成功: " + file_path);
                return true;
            }

            // 尝试作为音乐加载
            m_music = Mix_LoadMUS(file_path.c_str());
            if (m_music) {
                m_is_music = true;
                // 音乐时长需要播放后才能获取，这里设为0
                m_duration = 0.0;
                print(MES::_inf, "<SDL2_Audio> 音乐加载成功: " + file_path);
                return true;
            }

            print(MES::_err, "<SDL2_Audio> 加载音频失败: " + file_path + " - " + std::string(Mix_GetError()));
            return false;
        }

        bool load_from_data(const audio_data& data) override {
            if (!data.is_valid()) {
                return false;
            }

            // 从内存创建音频
            SDL_RWops* rw = SDL_RWFromMem(const_cast<uint8_t*>(data.samples.data()),
                                          static_cast<int>(data.samples.size()));
            if (!rw) {
                print(MES::_err, "<SDL2_Audio> 创建内存RWops失败");
                return false;
            }

            m_chunk = Mix_LoadWAV_RW(rw, 1);  // 1表示自动释放rw
            if (m_chunk) {
                m_is_music = false;
                m_duration = data.duration;
                m_spec = data.spec;
                print(MES::_inf, "<SDL2_Audio> 从内存数据创建音频成功");
                return true;
            }

            print(MES::_err, "<SDL2_Audio> 从内存数据创建音频失败: " + std::string(Mix_GetError()));
            return false;
        }

        bool load_from_callback(audio_data_callback callback, const audio_spec& spec) override {
            // 流式播放暂不实现，返回false
            print(MES::_war, "<SDL2_Audio> 流式播放暂不支持");
            return false;
        }

        // ===== 属性访问 =====

        double get_duration() const override {
            return m_duration;
        }

        double get_position() const override {
            // SDL_mixer 不直接支持获取播放位置
            return 0.0;
        }

        void set_position(double position) override {
            // SDL_mixer 对音效不支持定位
            if (m_is_music && m_music) {
                Mix_RewindMusic();
                // Mix_SetMusicPosition 需要特定格式支持
            }
        }

        audio_spec get_spec() const override {
            return m_spec;
        }

        float get_volume() const override {
            return m_volume;
        }

        void set_volume(float volume) override {
            m_volume = std::clamp(volume, 0.0f, 1.0f);
            if (m_chunk) {
                // SDL_mixer 音量范围是 0-128
                Mix_VolumeChunk(m_chunk, static_cast<int>(m_volume * MIX_MAX_VOLUME));
            }
        }

        int get_id() const override {
            return m_id;
        }

        bool is_valid() const override {
            return m_chunk != nullptr || m_music != nullptr;
        }

        // ===== 播放控制 =====

        void play() override {
            if (!is_valid()) return;

            if (m_is_music && m_music) {
                Mix_PlayMusic(m_music, m_loop ? -1 : 0);
            } else if (m_chunk) {
                m_channel = Mix_PlayChannel(-1, m_chunk, 0);
                if (m_channel >= 0) {
                    // 设置音量
                    Mix_Volume(m_channel, static_cast<int>(m_volume * MIX_MAX_VOLUME));
                }
            }
            m_state = audio_state::playing;
        }

        void pause() override {
            if (m_state != audio_state::playing) return;

            if (m_is_music) {
                Mix_PauseMusic();
            } else if (m_channel >= 0) {
                Mix_Pause(m_channel);
            }
            m_state = audio_state::paused;
        }

        void stop() override {
            if (m_is_music) {
                Mix_HaltMusic();
            } else if (m_channel >= 0) {
                Mix_HaltChannel(m_channel);
                m_channel = -1;
            }
            m_state = audio_state::stopped;
        }

        audio_state get_state() const override {
            return m_state;
        }

        bool is_playing() const override {
            if (m_is_music) {
                return Mix_PlayingMusic() != 0;
            } else if (m_channel >= 0) {
                return Mix_Playing(m_channel) != 0;
            }
            return false;
        }

        void set_loop(bool loop) override {
            m_loop = loop;
        }

        bool is_looping() const override {
            return m_loop;
        }

        void set_complete_callback(playback_complete_callback callback) override {
            m_complete_callback = std::move(callback);
        }

        // ===== SDL2 特有方法 =====

        /**
         * @brief 获取 SDL_mixer 音效指针
         */
        Mix_Chunk* get_chunk() const { return m_chunk; }

        /**
         * @brief 获取 SDL_mixer 音乐指针
         */
        Mix_Music* get_music() const { return m_music; }

        /**
         * @brief 获取播放通道
         */
        int get_channel() const { return m_channel; }

        /**
         * @brief 检查是否为音乐类型
         */
        bool is_music() const { return m_is_music; }

        /**
         * @brief 触发播放完成回调
         */
        void on_playback_complete() {
            m_state = audio_state::stopped;
            if (m_complete_callback) {
                m_complete_callback(m_id);
            }
        }

    private:
        /**
         * @brief 计算音效时长
         */
        static double calculate_chunk_duration(Mix_Chunk* chunk) {
            if (!chunk || !chunk->abuf) return 0.0;

            // 获取音频格式
            int frequency = 0;
            Uint16 format = 0;
            int channels = 0;
            Mix_QuerySpec(&frequency, &format, &channels);

            if (frequency == 0) return 0.0;

            // 计算每采样字节数
            int bytes_per_sample = 2;  // 默认16位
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
            }

            int bytes_per_frame = bytes_per_sample * channels;
            if (bytes_per_frame == 0) return 0.0;

            return static_cast<double>(chunk->alen) / (frequency * bytes_per_frame);
        }

        int m_id = -1;                          // 音频片段ID
        Mix_Chunk* m_chunk = nullptr;           // SDL_mixer 音效
        Mix_Music* m_music = nullptr;           // SDL_mixer 音乐
        int m_channel = -1;                     // 播放通道
        bool m_is_music = false;                // 是否为音乐类型
        bool m_loop = false;                    // 是否循环播放
        float m_volume = 1.0f;                  // 音量
        double m_duration = 0.0;                // 时长
        audio_state m_state = audio_state::stopped;  // 播放状态
        audio_spec m_spec;                      // 音频规格
        playback_complete_callback m_complete_callback;  // 播放完成回调
    };

    // ========== SDL2 音频设备实现 ==========

    /**
     * @brief SDL2 音频设备实现
     */
    class sdl2_audio_device : public audio_device {
    public:
        sdl2_audio_device() = default;

        ~sdl2_audio_device() override {
            shutdown();
        }

        // ===== 初始化与关闭 =====

        bool initialize(const audio_config& config) override {
            if (m_initialized) {
                return true;
            }

            m_config = config;
            m_window_framework = config.framework;

            // 根据窗口框架决定初始化方式
            bool sdl_audio_inited = false;

            if (config.framework == window_framework::sdl2) {
                // SDL2 窗口模式：音频子系统可能已由 sdl2_init 初始化
                sdl_audio_inited = (SDL_WasInit(SDL_INIT_AUDIO) != 0);
                if (!sdl_audio_inited) {
                    // 单独初始化音频子系统
                    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
                        print(MES::_err, "<SDL2_Audio_Device> SDL音频子系统初始化失败: " + std::string(SDL_GetError()));
                        return false;
                    }
                    sdl_audio_inited = true;
                    m_owns_sdl_audio = true;
                }
            } else if (config.framework == window_framework::glfw) {
                // GLFW 窗口模式：需要单独初始化 SDL 音频
                if (SDL_WasInit(SDL_INIT_AUDIO) == 0) {
                    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
                        print(MES::_err, "<SDL2_Audio_Device> SDL音频子系统初始化失败: " + std::string(SDL_GetError()));
                        return false;
                    }
                    m_owns_sdl_audio = true;
                }
            } else {
                // 独立模式：初始化整个 SDL（仅音频）
                if (SDL_Init(SDL_INIT_AUDIO) != 0) {
                    print(MES::_err, "<SDL2_Audio_Device> SDL初始化失败: " + std::string(SDL_GetError()));
                    return false;
                }
                m_owns_sdl_audio = true;
            }

            // 初始化 SDL_mixer
            int frequency = config.output_spec.sample_rate;
            Uint16 format = AUDIO_S16;  // 默认16位有符号
            int channels = config.output_spec.channels;
            int chunksize = config.output_spec.buffer_size;

            if (Mix_OpenAudio(frequency, format, channels, chunksize) != 0) {
                print(MES::_err, "<SDL2_Audio_Device> SDL_mixer初始化失败: " + std::string(Mix_GetError()));
                return false;
            }

            // 设置混音通道数
            Mix_AllocateChannels(32);  // 支持32个同时播放的音效

            // 设置音频完成回调
            Mix_ChannelFinished(channel_finished_callback);
            Mix_HookMusicFinished(music_finished_callback);

            m_initialized = true;
            print(MES::_inf, "<SDL2_Audio_Device> 初始化成功");
            return true;
        }

        void shutdown() override {
            if (!m_initialized) return;

            // 停止所有音频
            Mix_HaltChannel(-1);
            Mix_HaltMusic();

            // 关闭 SDL_mixer
            Mix_CloseAudio();

            // 如果拥有 SDL 音频子系统，则关闭它
            if (m_owns_sdl_audio) {
                if (m_window_framework == window_framework::none) {
                    SDL_Quit();
                } else {
                    SDL_QuitSubSystem(SDL_INIT_AUDIO);
                }
                m_owns_sdl_audio = false;
            }

            m_initialized = false;
            print(MES::_inf, "<SDL2_Audio_Device> 已关闭");
        }

        bool is_initialized() const override {
            return m_initialized;
        }

        audio_backend_type get_backend_type() const override {
            return audio_backend_type::sdl2;
        }

        window_framework get_window_framework() const override {
            return m_window_framework;
        }

        // ===== 设备信息 =====

        std::vector<audio_device_info> get_output_devices() override {
            std::vector<audio_device_info> devices;

            // SDL2 不直接支持枚举设备，返回默认设备
            audio_device_info default_device;
            default_device.name = "Default Audio Device";
            default_device.is_default = true;
            default_device.is_input = false;

            int frequency = 0;
            Uint16 format = 0;
            int channels = 0;
            if (Mix_QuerySpec(&frequency, &format, &channels)) {
                default_device.spec.sample_rate = frequency;
                default_device.spec.channels = channels;
            }

            devices.push_back(default_device);
            return devices;
        }

        std::vector<audio_device_info> get_input_devices() override {
            // SDL_mixer 不支持录音
            return {};
        }

        audio_device_info get_current_output_device() const override {
            audio_device_info info;
            info.name = "Default Audio Device";
            info.is_default = true;
            info.is_input = false;

            int frequency = 0;
            Uint16 format = 0;
            int channels = 0;
            if (Mix_QuerySpec(&frequency, &format, &channels)) {
                info.spec.sample_rate = frequency;
                info.spec.channels = channels;
            }

            return info;
        }

        bool set_output_device(const std::string& device_name) override {
            // SDL_mixer 不支持动态切换设备
            print(MES::_war, "<SDL2_Audio_Device> 不支持动态切换音频设备");
            return false;
        }

        // ===== 音频片段管理 =====

        std::unique_ptr<audio_clip> create_clip() override {
            return std::make_unique<sdl2_audio_clip>();
        }

        std::unique_ptr<audio_clip> create_clip_from_file(const std::string& file_path) override {
            auto clip = std::make_unique<sdl2_audio_clip>();
            if (clip->load_from_file(file_path)) {
                return clip;
            }
            return nullptr;
        }

        // ===== 全局控制 =====

        float get_master_volume() const override {
            return m_master_volume;
        }

        void set_master_volume(float volume) override {
            m_master_volume = std::clamp(volume, 0.0f, 1.0f);
            // 设置所有通道的音量
            Mix_Volume(-1, static_cast<int>(m_master_volume * MIX_MAX_VOLUME));
            // 设置音乐音量
            Mix_VolumeMusic(static_cast<int>(m_master_volume * MIX_MAX_VOLUME));
        }

        void pause_all() override {
            Mix_Pause(-1);  // 暂停所有通道
            Mix_PauseMusic();
        }

        void resume_all() override {
            Mix_Resume(-1);  // 恢复所有通道
            Mix_ResumeMusic();
        }

        void stop_all() override {
            Mix_HaltChannel(-1);  // 停止所有通道
            Mix_HaltMusic();
        }

        // ===== 音频规格 =====

        audio_spec get_output_spec() const override {
            audio_spec spec;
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

        bool is_spec_supported(const audio_spec& spec) const override {
            // SDL_mixer 支持常见规格
            return spec.sample_rate > 0 && spec.channels > 0 && spec.channels <= 2;
        }

    private:
        /**
         * @brief SDL 格式转音频格式
         */
        static audio_format sdl_format_to_audio_format(Uint16 sdl_format) {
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

        /**
         * @brief 通道播放完成回调
         */
        static void channel_finished_callback(int channel) {
            // 可以在这里处理音效播放完成事件
            // 暂时只打印日志
            print(MES::_deb, "<SDL2_Audio> 通道 " + std::to_string(channel) + " 播放完成");
        }

        /**
         * @brief 音乐播放完成回调
         */
        static void music_finished_callback() {
            print(MES::_deb, "<SDL2_Audio> 音乐播放完成");
        }

        bool m_initialized = false;
        bool m_owns_sdl_audio = false;
        audio_config m_config;
        window_framework m_window_framework = window_framework::none;
        float m_master_volume = 1.0f;
    };

    // ========== SDL2 混音器实现 ==========

    /**
     * @brief SDL2 混音器实现
     */
    class sdl2_audio_mixer : public audio_mixer {
    public:
        sdl2_audio_mixer() = default;

        ~sdl2_audio_mixer() override {
            stop_all();
        }

        // ===== 轨道管理 =====

        int create_track() override {
            std::lock_guard<std::mutex> lock(m_mutex);
            int track_id = m_next_track_id++;
            m_tracks[track_id] = track_info{};
            return track_id;
        }

        void remove_track(int track_id) override {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_tracks.find(track_id);
            if (it != m_tracks.end()) {
                // 停止该轨道的播放
                if (it->second.clip) {
                    it->second.clip->stop();
                }
                m_tracks.erase(it);
            }
        }

        int get_track_count() const override {
            std::lock_guard<std::mutex> lock(m_mutex);
            return static_cast<int>(m_tracks.size());
        }

        // ===== 轨道控制 =====

        bool play_on_track(int track_id, audio_clip* clip) override {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_tracks.find(track_id);
            if (it == m_tracks.end()) {
                return false;
            }

            // 停止当前播放
            if (it->second.clip) {
                it->second.clip->stop();
            }

            it->second.clip = clip;
            it->second.playing = true;

            if (clip) {
                clip->set_volume(it->second.volume * m_global_volume);
                clip->play();
            }

            return true;
        }

        void pause_track(int track_id) override {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_tracks.find(track_id);
            if (it != m_tracks.end() && it->second.clip) {
                it->second.clip->pause();
                it->second.playing = false;
            }
        }

        void resume_track(int track_id) override {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_tracks.find(track_id);
            if (it != m_tracks.end() && it->second.clip) {
                it->second.clip->play();
                it->second.playing = true;
            }
        }

        void stop_track(int track_id) override {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_tracks.find(track_id);
            if (it != m_tracks.end() && it->second.clip) {
                it->second.clip->stop();
                it->second.playing = false;
            }
        }

        void set_track_volume(int track_id, float volume) override {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_tracks.find(track_id);
            if (it != m_tracks.end()) {
                it->second.volume = std::clamp(volume, 0.0f, 1.0f);
                if (it->second.clip) {
                    it->second.clip->set_volume(it->second.volume * m_global_volume);
                }
            }
        }

        float get_track_volume(int track_id) const override {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_tracks.find(track_id);
            if (it != m_tracks.end()) {
                return it->second.volume;
            }
            return 0.0f;
        }

        bool is_track_playing(int track_id) const override {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_tracks.find(track_id);
            if (it != m_tracks.end() && it->second.clip) {
                return it->second.clip->is_playing();
            }
            return false;
        }

        // ===== 全局控制 =====

        void set_global_volume(float volume) override {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_global_volume = std::clamp(volume, 0.0f, 1.0f);

            // 更新所有轨道音量
            for (auto& [id, track] : m_tracks) {
                if (track.clip) {
                    track.clip->set_volume(track.volume * m_global_volume);
                }
            }
        }

        float get_global_volume() const override {
            return m_global_volume;
        }

        void pause_all() override {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (auto& [id, track] : m_tracks) {
                if (track.clip) {
                    track.clip->pause();
                    track.playing = false;
                }
            }
        }

        void resume_all() override {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (auto& [id, track] : m_tracks) {
                if (track.clip && track.playing) {
                    track.clip->play();
                }
            }
        }

        void stop_all() override {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (auto& [id, track] : m_tracks) {
                if (track.clip) {
                    track.clip->stop();
                    track.playing = false;
                }
            }
        }

    private:
        // 轨道信息
        struct track_info {
            audio_clip* clip = nullptr;  // 当前播放的音频片段
            float volume = 1.0f;         // 轨道音量
            bool playing = false;        // 是否正在播放
        };

        mutable std::mutex m_mutex;
        std::unordered_map<int, track_info> m_tracks;
        int m_next_track_id = 0;
        float m_global_volume = 1.0f;
    };

    // ========== SDL2 音频系统实现 ==========

    /**
     * @brief SDL2 音频系统实现
     *
     * 整合设备、混音器，提供顶层音频管理。
     */
    class sdl2_audio_system : public audio_system {
    public:
        sdl2_audio_system() {
            m_device = std::make_unique<sdl2_audio_device>();
            m_mixer = std::make_unique<sdl2_audio_mixer>();
        }

        ~sdl2_audio_system() override {
            shutdown();
        }

        // ===== 初始化 =====

        bool initialize(const audio_config& config) override {
            if (m_initialized) {
                return true;
            }

            if (!m_device->initialize(config)) {
                return false;
            }

            m_config = config;
            m_initialized = true;
            print(MES::_inf, "<SDL2_Audio_System> 初始化成功");
            return true;
        }

        void shutdown() override {
            if (!m_initialized) return;

            // 停止所有音频
            stop_all_sounds();

            // 关闭设备
            m_device->shutdown();

            m_initialized = false;
            print(MES::_inf, "<SDL2_Audio_System> 已关闭");
        }

        bool is_initialized() const override {
            return m_initialized;
        }

        // ===== 设备访问 =====

        audio_device* get_device() override {
            return m_device.get();
        }

        // ===== 混音器访问 =====

        audio_mixer* get_mixer() override {
            return m_mixer.get();
        }

        // ===== 便捷方法 =====

        int play_sound(const std::string& file_path, float volume, bool loop) override {
            if (!m_initialized) return -1;

            auto clip = m_device->create_clip_from_file(file_path);
            if (!clip) return -1;

            int clip_id = clip->get_id();
            clip->set_volume(volume);
            clip->set_loop(loop);
            clip->play();

            // 存储音频片段
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_active_clips[clip_id] = std::move(clip);
            }

            return clip_id;
        }

        void stop_sound(int clip_id) override {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_active_clips.find(clip_id);
            if (it != m_active_clips.end()) {
                it->second->stop();
                m_active_clips.erase(it);
            }
        }

        void set_master_volume(float volume) override {
            if (m_device) {
                m_device->set_master_volume(volume);
            }
        }

        float get_master_volume() const override {
            if (m_device) {
                return m_device->get_master_volume();
            }
            return 0.0f;
        }

        // ===== 后端信息 =====

        audio_backend_type get_backend_type() const override {
            return audio_backend_type::sdl2;
        }

        window_framework get_window_framework() const override {
            return m_config.framework;
        }

    private:
        /**
         * @brief 停止所有活动音频
         */
        void stop_all_sounds() {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (auto& [id, clip] : m_active_clips) {
                clip->stop();
            }
            m_active_clips.clear();
        }

        bool m_initialized = false;
        audio_config m_config;
        std::unique_ptr<sdl2_audio_device> m_device;
        std::unique_ptr<sdl2_audio_mixer> m_mixer;

        mutable std::mutex m_mutex;
        std::unordered_map<int, std::unique_ptr<audio_clip>> m_active_clips;
    };

    // ========== SDL2 音频后端自动注册 ==========

    /**
     * @brief SDL2 音频后端自动注册
     *
     * 在程序启动时自动将 SDL2 后端注册到工厂。
     */
    namespace {
        static audio_backend_auto_register s_sdl2_audio_reg(
            audio_backend_type::sdl2,
            []() -> std::unique_ptr<audio_system> {
                return std::make_unique<sdl2_audio_system>();
            }
        );
    }

} // namespace audio
