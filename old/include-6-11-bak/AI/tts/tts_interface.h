#pragma once

#include <string>
#include <vector>
#include <functional>
#include <memory>

namespace ai {

// TTS音频格式
enum class audio_format {
    mp3,
    wav,
    ogg,
    pcm
};

// TTS配置
struct tts_config {
    std::string provider;       // 提供商：mimo, openai, azure等
    std::string voice_id;       // 语音ID
    std::string api_key;
    std::string base_url;
    audio_format format = audio_format::mp3;
    int sample_rate = 22050;
    float speed = 1.0f;         // 语速
    float pitch = 1.0f;         // 音调
    int timeout = 30;
};

// TTS结果
struct tts_result {
    bool success = false;
    std::string error;
    std::vector<uint8_t> audio_data;
    audio_format format = audio_format::mp3;
    int duration_ms = 0;        // 音频时长（毫秒）
};

// TTS回调
using tts_callback = std::function<void(const tts_result&)>;

// TTS接口基类
class tts_provider {
public:
    virtual ~tts_provider() = default;

    // 同步合成
    virtual tts_result synthesize(const std::string& text, const tts_config& config) = 0;

    // 异步合成
    virtual void synthesize_async(
        const std::string& text,
        const tts_config& config,
        tts_callback callback
    ) = 0;

    // 获取可用语音列表
    virtual std::vector<std::string> get_available_voices() const = 0;

    // 检查是否可用
    virtual bool is_available() const = 0;

    // 获取提供商名称
    virtual std::string get_provider_name() const = 0;
};

// TTS管理器
class tts_manager {
public:
    tts_manager() = default;
    ~tts_manager() = default;

    // 注册TTS提供商
    void register_provider(const std::string& name, std::unique_ptr<tts_provider> provider);

    // 获取提供商
    tts_provider* get_provider(const std::string& name);

    // 使用指定提供商合成语音
    tts_result synthesize(
        const std::string& text,
        const std::string& provider_name,
        const tts_config& config
    );

    // 使用默认提供商合成语音
    tts_result synthesize(const std::string& text, const tts_config& config);

    // 设置默认提供商
    void set_default_provider(const std::string& name);

    // 获取所有提供商名称
    std::vector<std::string> get_provider_names() const;

private:
    std::unordered_map<std::string, std::unique_ptr<tts_provider>> m_providers;
    std::string m_default_provider;
};

} // namespace ai
