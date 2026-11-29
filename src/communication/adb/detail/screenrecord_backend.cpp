/**
 * @file screenrecord_backend.cpp
 * @brief 屏幕流后端实现：命令构造、能力探测、可注入进程/时钟、泵与编码管线
 */

#include "communication/adb/detail/screenrecord_backend.hpp"
#include "communication/adb/detail/stream_state.hpp"

#include "communication/process_pipe.hpp"
#include "message/print.hpp"
#include "runtime/memory/buffer_pool.hpp"
#include "runtime/memory/memory_token.hpp"
#include "runtime/thread_pool.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>

namespace comm::adb::detail {
namespace {

/// 同类日志限流（C13：热路径/重启循环不得逐次刷屏）
bool should_log(const char* key, int window_ms) {
    static std::mutex mutex;
    static std::map<std::string, std::chrono::steady_clock::time_point> last_logged;
    std::lock_guard<std::mutex> lock(mutex);
    const auto now = std::chrono::steady_clock::now();
    const auto window = std::chrono::milliseconds(window_ms > 0 ? window_ms : 1000);
    auto it = last_logged.find(key);
    if (it != last_logged.end() && now - it->second < window) {
        return false;
    }
    last_logged[key] = now;
    return true;
}

/// 折叠任意空白为单个空格并去首尾空白（保留大小写）
std::string collapse_whitespace(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool pending_space = false;
    for (const char raw : text) {
        const auto ch = static_cast<unsigned char>(raw);
        if (std::isspace(ch) != 0) {
            pending_space = !out.empty();
            continue;
        }
        if (pending_space) {
            out.push_back(' ');
            pending_space = false;
        }
        out.push_back(raw);
    }
    return out;
}

/// 归一化 help 文本：折叠空白后转小写（help 判定大小写不敏感）
std::string normalize_text(std::string_view text) {
    std::string flat = collapse_whitespace(text);
    for (char& ch : flat) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return flat;
}

/// 截断为单行摘要（错误信息用，禁止把整段 stderr 塞进日志；保留原始大小写，
/// 控制字符替换为 '.' 以免二进制 stdout 污染日志/断言）
std::string summarize(std::string_view text, std::size_t limit = 200) {
    std::string flat = collapse_whitespace(text);
    for (char& ch : flat) {
        if (static_cast<unsigned char>(ch) < 0x20) {
            ch = '.';
        }
    }
    if (flat.size() <= limit) {
        return flat;
    }
    flat.resize(limit);
    flat += "...";
    return flat;
}

/// 能力缓存：按 serial + adb 路径（进程内静态，单测可清空）
struct capability_cache {
    std::mutex mutex;
    std::map<std::string, stream_capability> entries;
};

capability_cache& capability_cache_instance() {
    static capability_cache instance;
    return instance;
}

void append_probe_note(std::string& target, const std::string& note) {
    if (!target.empty()) {
        target += "; ";
    }
    target += note;
}

/// 小端读 u32（从 envelope 线格式尾部取 CRC32C）
std::uint32_t read_u32_le(const char* p) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(p);
    return static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8) |
           (static_cast<std::uint32_t>(bytes[2]) << 16) |
           (static_cast<std::uint32_t>(bytes[3]) << 24);
}

/// 由编码器线格式字节 + 原始 payload 组装公共帧视图（payload 视图由调用方重建）
frame_envelope make_envelope(codec c, bool restart, bool keyframe, std::uint32_t seq,
                             std::uint64_t timestamp_us, const std::string& payload,
                             const std::string& wire) {
    frame_envelope envelope;
    envelope.version = envelope_version_current;
    envelope.flags = make_frame_flags(c, restart, keyframe);
    envelope.seq = seq;
    envelope.timestamp_us = timestamp_us;
    envelope.payload_size = static_cast<std::uint32_t>(payload.size());
    envelope.checksum =
        wire.size() >= envelope_checksum_size
            ? read_u32_le(wire.data() + (wire.size() - envelope_checksum_size))
            : 0;
    envelope.checksum_ok = true;
    envelope.payload = {};
    return envelope;
}

/// 采集一段进程输出（帮助文本/探测头），带截止时间与输出上限
struct capture_result {
    std::string out;
    std::string err;
    bool timed_out = false;
};

capture_result capture_output(const stream_process_handle& process, const stream_clock& clock,
                              std::uint64_t deadline_us, std::size_t max_out = 64 * 1024) {
    capture_result result;
    while (clock.now_us() < deadline_us) {
        std::string chunk = process.read(k_stream_read_timeout_ms);
        if (!chunk.empty()) {
            result.out += chunk;
            if (result.out.size() >= max_out) {
                break;
            }
        } else {
            clock.sleep_ms(1);
        }
        // 设备侧 help 文本常走 stderr：循环内持续收集，进程结束后仍有少量滞留
        std::string err_chunk = process.read_err(0);
        if (!err_chunk.empty()) {
            result.err += err_chunk;
        }
        if (!process.running()) {
            break;
        }
    }
    // 退出与 stderr 落缓冲存在竞态：再阻塞等一小段
    result.err += process.read_err(50);
    result.timed_out = process.running();
    return result;
}

/**
 * @brief 有界字节环形缓冲（固定块来自 runtime BufferPool）
 * @details 只被泵线程使用；append 在容量不足时不写入并返回 false（调用方按溢出处理）。
 *          设计约束：池块数按容量预分配，因此正常路径不会中途取不到块；极端情况
 *          （池耗尽）会清空缓冲并返回 false，同样按溢出处理。
 */
class byte_ring {
public:
    byte_ring() = default;
    ~byte_ring() { release_all(); }

    byte_ring(const byte_ring&) = delete;
    byte_ring& operator=(const byte_ring&) = delete;

    void configure(std::size_t capacity, runtime::memory::BufferPool* pool,
                   std::size_t block_size) {
        release_all();
        capacity_ = capacity;
        pool_ = pool;
        block_size_ = block_size > 0 ? block_size : 1;
        head_ = 0;
        size_ = 0;
    }

    std::size_t bytes() const noexcept { return size_; }
    std::size_t capacity() const noexcept { return capacity_; }

    /// 追加字节；容量不足返回 false（不写入任何字节）
    bool append(std::string_view data) {
        if (data.size() > capacity_ - size_) {
            return false;
        }
        std::size_t offset = 0;
        while (offset < data.size()) {
            if (blocks_.empty() || blocks_.back().used == block_size_) {
                void* block = pool_ != nullptr ? pool_->get_buffer() : nullptr;
                if (block == nullptr) {
                    release_all();
                    return false;
                }
                blocks_.push_back(block_ref{block, 0});
            }
            block_ref& tail = blocks_.back();
            const std::size_t room = block_size_ - tail.used;
            const std::size_t count = std::min(room, data.size() - offset);
            std::memcpy(static_cast<char*>(tail.data) + tail.used, data.data() + offset, count);
            tail.used += count;
            offset += count;
        }
        size_ += data.size();
        return true;
    }

    /// 头部连续可读区间（单个缓冲块内）
    std::string_view contiguous() const {
        if (blocks_.empty()) {
            return {};
        }
        const block_ref& head = blocks_.front();
        return std::string_view(static_cast<const char*>(head.data) + head_, head.used - head_);
    }

    /// 消费头部字节
    void consume(std::size_t count) {
        while (count > 0 && !blocks_.empty()) {
            const std::size_t available = blocks_.front().used - head_;
            if (count >= available) {
                count -= available;
                size_ -= available;
                release_front();
                head_ = 0;
            } else {
                head_ += count;
                size_ -= count;
                count = 0;
            }
        }
    }

    /// 取出全部字节（拷贝后清空；PNG 单帧路径用）
    std::string take_all() {
        std::string out;
        out.reserve(size_);
        while (!blocks_.empty()) {
            const block_ref& head = blocks_.front();
            out.append(static_cast<const char*>(head.data) + head_, head.used - head_);
            release_front();
            head_ = 0;
        }
        size_ = 0;
        return out;
    }

    /// 清空（归还所有块）
    void clear() { release_all(); }

private:
    struct block_ref {
        void* data = nullptr;
        std::size_t used = 0;
    };

    void release_front() {
        if (pool_ != nullptr) {
            pool_->release_buffer(blocks_.front().data);
        }
        blocks_.pop_front();
    }

    void release_all() {
        while (!blocks_.empty()) {
            release_front();
        }
        head_ = 0;
        size_ = 0;
    }

    std::size_t capacity_ = 0;
    runtime::memory::BufferPool* pool_ = nullptr;
    std::size_t block_size_ = k_stream_block_size;
    std::deque<block_ref> blocks_;
    std::size_t head_ = 0;
    std::size_t size_ = 0;
};

/// 从偏好顺序中选首个「已确认支持」的编码（未探测 ≠ 不支持，未探测的编码不会被选中）
bool pick_codec(const stream_capability& capability,
                const std::vector<codec>& preference, codec& out) {
    for (const codec candidate : preference) {
        if (capability.supported(candidate)) {
            out = candidate;
            return true;
        }
    }
    return false;
}

/// 校验流配置（返回第一条非法项）
adb_result<void> validate_stream_config(const stream_config& config) {
    if (config.codec_preference.empty()) {
        return adb_result<void>::failure(adb_error::invalid_argument, "codec_preference 为空");
    }
    for (const codec c : config.codec_preference) {
        if (c != codec::h264 && c != codec::h265 && c != codec::png) {
            return adb_result<void>::failure(adb_error::invalid_argument, "codec_preference 含非法编码");
        }
    }
    if (config.width <= 0 || config.width > 8192 || config.height <= 0 || config.height > 8192) {
        return adb_result<void>::failure(adb_error::invalid_argument,
                                         "采集尺寸越界（1..8192）: " + config.size_arg());
    }
    if (config.bit_rate <= 0) {
        return adb_result<void>::failure(adb_error::invalid_argument, "bit_rate 必须为正数");
    }
    if (config.time_limit_sec < 0) {
        return adb_result<void>::failure(adb_error::invalid_argument, "time_limit_sec 不能为负");
    }
    if (config.restart_margin_sec < 0) {
        return adb_result<void>::failure(adb_error::invalid_argument, "restart_margin_sec 不能为负");
    }
    if (config.watchdog_timeout_ms <= 0) {
        return adb_result<void>::failure(adb_error::invalid_argument, "watchdog_timeout_ms 必须为正数");
    }
    if (config.png_interval_ms < 0) {
        return adb_result<void>::failure(adb_error::invalid_argument, "png_interval_ms 不能为负");
    }
    if (config.max_queue_bytes < 1024) {
        return adb_result<void>::failure(adb_error::invalid_argument, "max_queue_bytes 过小（< 1024）");
    }
    if (config.max_restarts < 0) {
        return adb_result<void>::failure(adb_error::invalid_argument, "max_restarts 不能为负");
    }
    return adb_result<void>::success();
}

/// 单次编码试跑（启动 → 读首字节校验 → 关闭进程）
bool probe_codec_trial(const adb_config& adb, const stream_config& config, codec c,
                       const stream_clock& clock, const stream_process_factory& factory,
                       std::string& reason) {
    const std::vector<std::string> argv = build_screenrecord_argv(adb, config, c, 1);
    auto launched = factory(adb.adb_path, argv, k_stream_read_timeout_ms);
    if (!launched.ok()) {
        reason = "启动失败: " + launched.error_string();
        return false;
    }
    stream_process_handle process = launched.value();
    std::string head;
    std::string err;
    bool exited = false;
    const std::uint64_t deadline = clock.now_us() + 3'000'000ull;
    while (head.size() < 4096 && clock.now_us() < deadline) {
        std::string chunk = process.read(k_stream_read_timeout_ms);
        if (!chunk.empty()) {
            head += chunk;
        } else {
            clock.sleep_ms(1);
        }
        std::string err_chunk = process.read_err(0);
        if (!err_chunk.empty()) {
            err += err_chunk;
        }
        if (!process.running()) {
            exited = true;
            break;
        }
    }
    err += process.read_err(50);
    process.close();
    if (looks_like_annex_b(head, c)) {
        return true;
    }
    // 失败原因同时摘要 stdout 与 stderr：部分机型把 "Unknown format 'h265'" 打到 stdout，
    // 只摘 stderr 会得到「无 stderr」这种不可诊断的信息。
    reason = "首字节不是合法 " + std::string(codec_name(c)) + " Annex-B";
    if (!head.empty()) {
        reason += "（stdout: " + summarize(head, 120) + "）";
    }
    if (!err.empty()) {
        reason += "（stderr: " + summarize(err, 120) + "）";
    }
    if (head.empty() && err.empty()) {
        reason += exited ? "（进程已退出且无输出）" : "（超时未收到数据）";
    }
    return false;
}

/// PNG 兜底试跑
bool probe_png_trial(const adb_config& adb, const stream_clock& clock,
                     const stream_process_factory& factory, std::string& reason) {
    const std::vector<std::string> argv = build_screencap_argv(adb);
    auto launched = factory(adb.adb_path, argv, k_stream_read_timeout_ms);
    if (!launched.ok()) {
        reason = "screencap 启动失败: " + launched.error_string();
        return false;
    }
    stream_process_handle process = launched.value();
    std::string head;
    std::string err;
    const std::uint64_t deadline = clock.now_us() + 3'000'000ull;
    while (head.size() < 4096 && clock.now_us() < deadline) {
        std::string chunk = process.read(k_stream_read_timeout_ms);
        if (!chunk.empty()) {
            head += chunk;
        } else {
            clock.sleep_ms(1);
        }
        std::string err_chunk = process.read_err(0);
        if (!err_chunk.empty()) {
            err += err_chunk;
        }
        if (!process.running()) {
            break;
        }
    }
    err += process.read_err(50);
    process.close();
    if (looks_like_png(head)) {
        return true;
    }
    reason = "screencap -p 输出不是 PNG";
    if (!head.empty()) {
        reason += "（stdout: " + summarize(head, 120) + "）";
    }
    if (!err.empty()) {
        reason += "（stderr: " + summarize(err, 120) + "）";
    }
    return false;
}

} // namespace

// ============================================================================
// stream_clock / 进程工厂
// ============================================================================

stream_clock stream_clock::steady() {
    stream_clock clock;
    clock.now_us = []() -> std::uint64_t {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
    };
    clock.sleep_ms = [](int ms) {
        if (ms > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        }
    };
    return clock;
}

stream_process_factory make_real_process_factory() {
    return [](const std::string& executable, const std::vector<std::string>& argv,
              int /*read_timeout_hint_ms*/) -> adb_result<stream_process_handle> {
        if (executable.empty()) {
            return adb_result<stream_process_handle>::failure(adb_error::invalid_argument,
                                                              "可执行文件为空");
        }
        // 用 shared_ptr 持有管道：句柄可能被拷贝（工厂返回值），生命周期跟到最后一个引用
        auto pipe = std::make_shared<comm::ProcessPipe>(executable, argv);
        // 单次读取缓冲上界压到 4 MiB：泵线程每 50ms drain 一次，远低于 ProcessPipe 内部
        // 10 MiB 静默清空阈值（C4 风险规避，不改 communication core）。
        pipe->set_max_buffer_size(4u * 1024u * 1024u);
        auto started = pipe->start();
        if (!started.ok()) {
            return adb_result<stream_process_handle>::failure(adb_error::process_start_failed,
                                                              started.error_string());
        }
        stream_process_handle handle;
        handle.read_output = [pipe](int timeout_ms) { return pipe->read_output(timeout_ms); };
        handle.read_error = [pipe](int timeout_ms) { return pipe->read_error(timeout_ms); };
        handle.is_running = [pipe]() { return pipe->is_running(); };
        handle.stop = [pipe]() { pipe->stop(); };
        handle.exit_code = [pipe]() { return pipe->get_exit_code(); };
        return adb_result<stream_process_handle>::success(std::move(handle));
    };
}

// ============================================================================
// 命令构造 / help 解析 / 首字节判定 / 时限策略
// ============================================================================

std::vector<std::string> adb_global_args(const adb_config& adb) {
    std::vector<std::string> argv;
    if (!adb.serial.empty()) {
        argv.emplace_back("-s");
        argv.emplace_back(adb.serial);
    }
    return argv;
}

std::vector<std::string> build_screenrecord_argv(const adb_config& adb,
                                                 const stream_config& config, codec c,
                                                 int time_limit_sec) {
    std::vector<std::string> argv = adb_global_args(adb);
    argv.emplace_back("exec-out");
    argv.emplace_back("screenrecord");
    // --output-format 用 '=' 形式（127.0.0.1:16480 实测可用；help 未列该选项）
    argv.emplace_back("--output-format=" + std::string(codec_name(c)));
    argv.emplace_back("--size");
    argv.emplace_back(config.size_arg());
    argv.emplace_back("--bit-rate");
    argv.emplace_back(std::to_string(config.bit_rate));
    argv.emplace_back("--time-limit");
    argv.emplace_back(std::to_string(time_limit_sec > 0 ? time_limit_sec : 0));
    argv.emplace_back("-");
    return argv;
}

std::vector<std::string> build_screencap_argv(const adb_config& adb) {
    std::vector<std::string> argv = adb_global_args(adb);
    argv.emplace_back("exec-out");
    argv.emplace_back("screencap");
    argv.emplace_back("-p");
    return argv;
}

void parse_screenrecord_help(const std::string& help_text, stream_capability& capability) {
    const std::string flat = normalize_text(help_text);
    if (flat.empty()) {
        return;
    }
    const std::string marker = "screenrecord v";
    const std::size_t version_pos = flat.find(marker);
    if (version_pos != std::string::npos) {
        std::size_t cursor = version_pos + marker.size();
        std::string version;
        while (cursor < flat.size() &&
               (std::isdigit(static_cast<unsigned char>(flat[cursor])) != 0 || flat[cursor] == '.')) {
            version.push_back(flat[cursor]);
            ++cursor;
        }
        if (!version.empty()) {
            while (!version.empty() && version.back() == '.') {
                version.pop_back();
            }
        }
        if (!version.empty()) {
            capability.screenrecord_version = version;
        }
    }
    // help 把该句折行成 "set to 0" + "to remove the time limit."，normalize 后可直接匹配
    capability.supports_time_limit_zero =
        flat.find("set to 0 to remove the time limit") != std::string::npos;
    capability.size_supported = flat.find("--size") != std::string::npos;
}

bool looks_like_annex_b(std::string_view head, codec c) {
    const std::size_t limit = std::min<std::size_t>(head.size(), 128);
    for (std::size_t index = 0; index + 3 < limit; ++index) {
        const auto* bytes = reinterpret_cast<const unsigned char*>(head.data());
        if (bytes[index] != 0x00 || bytes[index + 1] != 0x00 || bytes[index + 2] != 0x01) {
            continue;
        }
        const std::uint8_t first = bytes[index + 3];
        if (c == codec::h264) {
            const std::uint8_t type = static_cast<std::uint8_t>(first & 0x1F);
            // SPS/PPS/IDR/SEI/AUD/非 IDR 片：真实流开头必然命中其中之一
            return type == 1 || type == 5 || type == 6 || type == 7 || type == 8 || type == 9;
        }
        if (c == codec::h265) {
            const std::uint8_t type = static_cast<std::uint8_t>((first >> 1) & 0x3F);
            return type == 0 || type == 1 || type == 19 || type == 20 || type == 21 ||
                   type == 32 || type == 33 || type == 34 || type == 39 || type == 40;
        }
        return false;
    }
    return false;
}

bool looks_like_png(std::string_view head) {
    static constexpr unsigned char k_signature[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (head.size() < sizeof(k_signature)) {
        return false;
    }
    return std::memcmp(head.data(), k_signature, sizeof(k_signature)) == 0;
}

time_limit_policy resolve_time_limit(const stream_config& config,
                                     const stream_capability& capability) {
    time_limit_policy policy;
    const int margin = std::max(0, config.restart_margin_sec);
    if (config.time_limit_sec > 0) {
        policy.command_time_limit_sec = config.time_limit_sec;
        policy.proactive_restart_sec = std::max(1, config.time_limit_sec - margin);
    } else if (capability.supports_time_limit_zero) {
        // help 明示 --time-limit 0 可去限时：交给看门狗/EOF 兜底
        policy.command_time_limit_sec = 0;
        policy.proactive_restart_sec = 0;
    } else {
        // 设备仍强制 180s 上限：提前 restart_margin_sec 主动重启（默认 170s）
        policy.command_time_limit_sec = std::max(1, 180 - margin);
        policy.proactive_restart_sec = policy.command_time_limit_sec;
    }
    return policy;
}

std::string capability_cache_key(const adb_config& adb, const stream_config& config) {
    if (adb.serial.empty() && adb.adb_path.empty()) {
        return {};
    }
    return adb.serial + "|" + adb.adb_path + "|" + config.size_arg();
}

void cache_capability(const std::string& key, const stream_capability& capability) {
    if (key.empty()) {
        return;
    }
    capability_cache& cache = capability_cache_instance();
    std::lock_guard<std::mutex> lock(cache.mutex);
    cache.entries[key] = capability;
}

bool cached_capability(const std::string& key, stream_capability& out) {
    if (key.empty()) {
        return false;
    }
    capability_cache& cache = capability_cache_instance();
    std::lock_guard<std::mutex> lock(cache.mutex);
    const auto it = cache.entries.find(key);
    if (it == cache.entries.end()) {
        return false;
    }
    out = it->second;
    return true;
}

void clear_capability_cache() {
    capability_cache& cache = capability_cache_instance();
    std::lock_guard<std::mutex> lock(cache.mutex);
    cache.entries.clear();
}

void clear_capability_cache_for_serial(const std::string& serial) {
    capability_cache& cache = capability_cache_instance();
    std::lock_guard<std::mutex> lock(cache.mutex);
    if (serial.empty()) {
        cache.entries.clear();
        return;
    }
    const std::string prefix = serial + "|";
    for (auto it = cache.entries.begin(); it != cache.entries.end();) {
        if (it->first.compare(0, prefix.size(), prefix) == 0) {
            it = cache.entries.erase(it);
        } else {
            ++it;
        }
    }
}

// ============================================================================
// 能力探测
// ============================================================================

stream_capability probe_capability(const adb_config& adb, const stream_config& config,
                                   const stream_capability& known, const stream_clock& clock,
                                   const stream_process_factory& factory) {
    // 继承已探测的三态结论：未探测（probed_* = false）绝不能当「不支持」
    stream_capability capability = known;
    const stream_process_factory spawn = factory ? factory : make_real_process_factory();
    const stream_clock clk = clock.now_us ? clock : stream_clock::steady();

    // 1) screenrecord --help：版本 / --size / --time-limit 0（已成功解析过则跳过）
    if (!capability.help_parsed) {
        std::vector<std::string> argv = adb_global_args(adb);
        argv.emplace_back("shell");
        argv.emplace_back("screenrecord");
        argv.emplace_back("--help");
        auto launched = spawn(adb.adb_path, argv, k_stream_read_timeout_ms);
        if (!launched.ok()) {
            append_probe_note(capability.probe_error,
                              "screenrecord --help 启动失败: " + launched.error_string());
        } else {
            stream_process_handle process = launched.value();
            const capture_result captured =
                capture_output(process, clk, clk.now_us() + 5'000'000ull);
            process.close();
            // 真机/模拟器实测：screenrecord --help 输出走 stderr，必须合并两路解析
            const bool has_help_output = !captured.out.empty() || !captured.err.empty();
            parse_screenrecord_help(captured.out + "\n" + captured.err, capability);
            // 只有解析到版本或确实有输出才认为 help 已探测；全空输出时保持未解析，
            // 下次 start 会重试 help（避免一次空输出把可用设备永久判成未知）。
            if (!capability.screenrecord_version.empty() || has_help_output) {
                capability.help_parsed = true;
            }
            if (capability.screenrecord_version.empty()) {
                append_probe_note(
                    capability.probe_error,
                    has_help_output
                        ? ("screenrecord --help 未输出可识别内容（stdout=" +
                           std::to_string(captured.out.size()) + "B, stderr=" +
                           std::to_string(captured.err.size()) + "B）")
                        : "screenrecord --help 无任何输出（stdout=0B, stderr=0B，下次 start 重试）");
            }
        }
    }

    // 2) 只为「未探测」的编码补试跑：已确认支持 → 短路；已确认不支持 → 跳过不重试
    for (const codec candidate : config.codec_preference) {
        if (capability.probed(candidate)) {
            if (capability.supported(candidate)) {
                break;
            }
            continue;
        }
        bool ok = false;
        std::string reason;
        if (candidate == codec::png) {
            ok = probe_png_trial(adb, clk, spawn, reason);
        } else if (candidate == codec::h265 || candidate == codec::h264) {
            ok = probe_codec_trial(adb, config, candidate, clk, spawn, reason);
        } else {
            continue;
        }
        capability.set_probe_result(candidate, ok);
        if (ok) {
            break;
        }
        append_probe_note(capability.probe_error,
                          std::string(codec_name(candidate)) + ": " + reason);
    }
    return capability;
}

// ============================================================================
// stream_engine::Impl
// ============================================================================

struct stream_engine::Impl : std::enable_shared_from_this<stream_engine::Impl> {
    options opt;
    stream_clock clock;
    stream_process_factory factory;
    capability_probe_fn probe;

    mutable std::mutex mutex;
    std::condition_variable frame_cv;
    std::condition_variable dispatch_cv;
    std::condition_variable dispatch_done_cv;

    state_machine sm;
    stream_capability capability_snapshot;
    stream_stats stats_data;
    codec active_codec = codec::h264;
    bool png_mode = false;

    std::atomic<bool> stop_requested{false};
    std::atomic<bool> running_flag{false};
    std::thread pump_thread;
    std::thread dispatch_thread;

    enum class dispatch_mode { none, pool, thread };
    dispatch_mode mode = dispatch_mode::none;
    bool dispatch_busy = false;
    /// 当前 busy 标志所属的代际：旧代际 drain 只允许复位「自己那一次」的 busy，
    /// 避免迟到任务误清新会话的 busy（也避免 stop 白等 2s 兜底）。
    std::uint64_t dispatch_busy_generation = 0;
    /// 分发代际：stop()/prepare_restart() 递增；线程池里排队/迟到的 drain 任务持旧代际
    /// 直接自弃（不回调），杜绝 stop 后仍回调或跨会话串帧。
    std::uint64_t dispatch_generation = 0;
    bool sink_set = false;
    frame_sink sink;

    std::deque<frame_data> frames;
    std::size_t queued_bytes = 0;

    // 内存：令牌 → 块池 → 环形缓冲（声明顺序保证销毁顺序：环 → 池 → 令牌）
    std::unique_ptr<runtime::memory::MemoryToken> token;
    std::unique_ptr<runtime::memory::BufferPool> pool;
    byte_ring ring;

    // 以下仅泵线程访问
    stream_process_handle process;
    bool has_process = false;
    std::unique_ptr<frame_encoder> encoder;
    std::unique_ptr<annex_b_parser> parser;
    time_limit_policy policy;
    std::uint64_t deadline_us = 0;
    std::uint64_t last_data_us = 0;
    std::uint64_t last_timestamp_us = 0;
    bool restart_pending = true;
    std::size_t parser_dropped_seen = 0;

    // ------------------------------------------------------------------
    // 状态/统计
    // ------------------------------------------------------------------

    bool set_state(stream_state to, const std::string& reason) {
        bool changed = false;
        stream_state previous = stream_state::idle;
        {
            std::lock_guard<std::mutex> lock(mutex);
            previous = sm.state();
            if (previous == to) {
                return true;
            }
            const auto moved = sm.transition(to);
            stats_data.state = sm.state();
            if (moved.ok()) {
                changed = true;
            } else if (should_log("stream_state_illegal", 2000)) {
                print(MES::_war, "<adb> 屏幕流非法状态转移被忽略: " +
                                     std::string(stream_state_name(previous)) + " -> " +
                                     std::string(stream_state_name(to)));
            }
        }
        if (changed && should_log("stream_state", 0)) {
            print(MES::_log, "<adb> 屏幕流状态: " + std::string(stream_state_name(previous)) +
                                 " -> " + std::string(stream_state_name(to)) +
                                 (reason.empty() ? "" : ("（" + reason + "）")));
        }
        return changed;
    }

    /// 记录最近一次错误（不刷屏：只写 last_error，由状态变化/失败路径统一打点）
    void note_error(const std::string& reason) {
        std::lock_guard<std::mutex> lock(mutex);
        stats_data.last_error = reason;
    }

    std::string last_error() {
        std::lock_guard<std::mutex> lock(mutex);
        return stats_data.last_error;
    }

    void fail(const std::string& reason) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stats_data.last_error = reason;
        }
        set_state(stream_state::failed, reason);
        if (should_log("stream_failed", std::max(1000, opt.adb.log_throttle_ms))) {
            print(MES::_err, "<adb> 屏幕流失败: " + reason);
        }
    }

    // ------------------------------------------------------------------
    // 进程
    // ------------------------------------------------------------------

    void close_process() {
        if (has_process) {
            process.close();
            process = stream_process_handle{};
            has_process = false;
        }
    }

    /// 用已解析的 argv 启动采集进程（h26x: screenrecord 常驻；PNG: screencap 单帧）
    bool spawn_process() {
        close_process();
        std::vector<std::string> argv =
            png_mode ? build_screencap_argv(opt.adb)
                     : build_screenrecord_argv(opt.adb, opt.stream, active_codec,
                                               policy.command_time_limit_sec);
        auto launched = factory(opt.adb.adb_path, argv, k_stream_read_timeout_ms);
        if (!launched.ok()) {
            note_error("启动采集进程失败: " + launched.error_string());
            return false;
        }
        process = launched.value();
        if (!process.valid()) {
            note_error("采集进程句柄无效");
            process = stream_process_handle{};
            return false;
        }
        has_process = true;
        return true;
    }

    std::uint64_t compute_deadline() const {
        if (png_mode || policy.proactive_restart_sec <= 0) {
            return 0;
        }
        return clock.now_us() +
               static_cast<std::uint64_t>(policy.proactive_restart_sec) * 1'000'000ull;
    }

    std::uint64_t watchdog_us() const {
        return static_cast<std::uint64_t>(std::max(1, opt.stream.watchdog_timeout_ms)) * 1000ull;
    }

    std::uint64_t next_timestamp() {
        std::uint64_t ts = clock.now_us();
        if (ts <= last_timestamp_us) {
            ts = last_timestamp_us + 1;
        }
        last_timestamp_us = ts;
        return ts;
    }

    // ------------------------------------------------------------------
    // 帧交付 / 分发
    // ------------------------------------------------------------------

    void deliver(frame_data&& data) {
        bool schedule = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            ++stats_data.frames;
            stats_data.bytes += data.payload.size();
            stats_data.seq_last = data.envelope.seq;
            queued_bytes += data.payload.size();
            frames.push_back(std::move(data));
            // 有界帧队列：溢出丢最旧帧并逐帧计入 drops（显式策略，不静默续流）
            while (queued_bytes > opt.stream.max_queue_bytes && frames.size() > 1) {
                queued_bytes -= frames.front().payload.size();
                frames.pop_front();
                ++stats_data.drops;
            }
            if (sink_set && !dispatch_busy) {
                dispatch_busy = true;
                dispatch_busy_generation = dispatch_generation;
                schedule = true;
            }
        }
        frame_cv.notify_all();
        if (schedule) {
            schedule_dispatch();
        }
    }

    void schedule_dispatch() {
        bool use_thread = false;
        std::uint64_t generation = 0;
        {
            std::lock_guard<std::mutex> lock(mutex);
            use_thread = mode != dispatch_mode::pool;
            generation = dispatch_generation;
        }
        if (use_thread) {
            // mode 为 none（未就绪）时也走这里：ensure_dispatcher 之后才会出现帧，
            // 若仍为 none 说明 sink 刚被关闭，由 drain 清理 busy 标志。
            dispatch_cv.notify_all();
            return;
        }
        // 用 shared_ptr 延长 Impl 生命周期：线程池里的任务可能晚于 stop()/析构执行，
        // 捕获裸 this 会悬垂；shared_ptr + 代际守卫让迟到任务安全自弃。
        auto self = shared_from_this();
        try {
            runtime::thread_pool::get_instance().submit_lightweight(
                [self, generation]() { self->drain_frames(generation); });
        } catch (...) {
            // 线程池在关闭窗口/未初始化：退回专用分发线程
            std::lock_guard<std::mutex> lock(mutex);
            mode = dispatch_mode::thread;
            if (!dispatch_thread.joinable()) {
                dispatch_thread = std::thread([self]() { self->dispatch_loop(); });
            }
            dispatch_cv.notify_all();
        }
    }

    void dispatch_loop() {
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(mutex);
                dispatch_cv.wait(lock, [this]() { return stop_requested.load() || dispatch_busy; });
                const bool busy = dispatch_busy;
                if (!busy) {
                    return;
                }
            }
            std::uint64_t generation = 0;
            {
                std::lock_guard<std::mutex> lock(mutex);
                generation = dispatch_generation;
            }
            drain_frames(generation);
        }
    }

    /// 把帧队列抽干并回调（回调在锁外；一次只有一个 drain 在跑以保证帧序）
    /// @param generation 任务提交时的分发代际；与当前不一致说明 stop/重建已发生，直接自弃
    void drain_frames(std::uint64_t generation) {
        for (;;) {
            frame_data frame;
            frame_sink callback;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (generation != dispatch_generation) {
                    // 旧代际任务：不回调；但必须复位「自己那一次」的 busy 并叫醒 stop，
                    // 否则 stop 要白等 2s 兜底（新一代 busy 不归本任务管）。
                    if (dispatch_busy && dispatch_busy_generation == generation) {
                        dispatch_busy = false;
                        dispatch_busy_generation = 0;
                        dispatch_done_cv.notify_all();
                    }
                    return;
                }
                if (frames.empty() || !sink_set) {
                    dispatch_busy = false;
                    dispatch_busy_generation = 0;
                    dispatch_done_cv.notify_all();
                    return;
                }
                frame = std::move(frames.front());
                frames.pop_front();
                queued_bytes -= frame.payload.size();
                callback = sink;
            }
            if (!callback) {
                continue;
            }
            try {
                const frame_envelope view = frame.view();
                callback(view);
            } catch (...) {
                std::lock_guard<std::mutex> lock(mutex);
                ++stats_data.drops;
                stats_data.last_error = "帧回调抛出异常（已忽略）";
            }
        }
    }

    void ensure_dispatcher() {
        std::unique_lock<std::mutex> lock(mutex);
        if (!sink_set || mode != dispatch_mode::none) {
            return;
        }
        if (runtime::thread_pool::get_instance().is_initialized()) {
            mode = dispatch_mode::pool;
            return;
        }
        mode = dispatch_mode::thread;
        if (!dispatch_thread.joinable()) {
            dispatch_thread = std::thread([this]() { dispatch_loop(); });
        }
    }

    // ------------------------------------------------------------------
    // 编码 / 出帧
    // ------------------------------------------------------------------

    /// 单帧载荷超限的统一失败处理：明确报错并进入 failed（不无限丢帧续流）
    void fail_payload_too_large(std::size_t size, const char* kind) {
        const std::string reason =
            std::string(kind) + " 单帧 " + std::to_string(size) + "B 超过 envelope payload 上限 " +
            std::to_string(encoder ? encoder->max_payload() : 0) +
            "B（4K PNG 常见 8–12MiB）：请调大 stream_config::max_payload_bytes 或改用 h264/h265";
        fail(reason);
    }

    /// 输出一组 NAL；返回 false 表示已进入 failed（载荷超限），泵循环应退出
    bool emit_units(const std::vector<nalu_unit>& units) {
        for (const nalu_unit& unit : units) {
            if (unit.data.empty()) {
                continue;
            }
            if (unit.data.size() > encoder->max_payload()) {
                fail_payload_too_large(unit.data.size(), "NAL");
                return false;
            }
            const bool restart = restart_pending;
            const std::uint32_t seq = encoder->next_seq();
            const std::uint64_t ts = next_timestamp();
            auto wire = encoder->encode(active_codec, restart, unit.keyframe, unit.data, ts);
            if (!wire.ok()) {
                fail("envelope 编码失败: " + wire.error_string());
                return false;
            }
            frame_data data;
            data.payload = unit.data;
            data.envelope = make_envelope(active_codec, restart, unit.keyframe, seq, ts,
                                          data.payload, wire.value());
            restart_pending = false;
            deliver(std::move(data));
        }
        return true;
    }

    /// 输出一张 PNG；返回 false 表示已进入 failed（载荷超限/编码失败）
    bool emit_png_frame(std::string bytes) {
        if (bytes.size() > encoder->max_payload()) {
            fail_payload_too_large(bytes.size(), "PNG");
            return false;
        }
        const bool restart = restart_pending;
        const std::uint32_t seq = encoder->next_seq();
        const std::uint64_t ts = next_timestamp();
        auto wire = encoder->encode(codec::png, restart, true, bytes, ts);
        if (!wire.ok()) {
            fail("PNG envelope 编码失败: " + wire.error_string());
            return false;
        }
        frame_data data;
        data.payload = std::move(bytes);
        data.envelope = make_envelope(codec::png, restart, true, seq, ts, data.payload, wire.value());
        restart_pending = false;
        deliver(std::move(data));
        return true;
    }

    /// 解析环形缓冲的结果
    enum class parse_outcome {
        ok,       ///< 正常
        overflow, ///< 解析器滞留超过队列上界（需重启）
        fatal     ///< 已进入 failed（载荷超限等），泵循环退出
    };

    /// 解析环形缓冲中的全部字节
    parse_outcome parse_ring() {
        while (ring.bytes() > 0) {
            const std::string_view chunk = ring.contiguous();
            if (chunk.empty()) {
                break;
            }
            const std::vector<nalu_unit> units = parser->feed(chunk);
            ring.consume(chunk.size());
            if (!emit_units(units)) {
                return parse_outcome::fatal;
            }
        }
        if (parser->dropped_bytes() > parser_dropped_seen) {
            parser_dropped_seen = parser->dropped_bytes();
            std::lock_guard<std::mutex> lock(mutex);
            ++stats_data.resyncs;
        }
        return parser->pending_bytes() <= opt.stream.max_queue_bytes ? parse_outcome::ok
                                                                     : parse_outcome::overflow;
    }

    // ------------------------------------------------------------------
    // 重启
    // ------------------------------------------------------------------

    /**
     * @brief 显式重启：先停旧进程 → 再起新进程（串行重启，argv 在 spawn 时构建）
     * @details 实测设备端双录制虽可并存，但串行更稳（避免编码器/分辨率抖动）；
     *          设备冒烟实测重启断流约 1.4–4.2s（随设备编码器回收波动）。
     * @param reason 重启原因（写入 last_error 与日志）
     * @param count_drop 是否按一次丢弃事件计数（缓冲溢出路径）
     * @return false 表示停止中或已进入 failed（重启次数超限/新进程启动失败），泵循环应退出
     */
    bool restart_stream(const char* reason, bool count_drop = false) {
        // 正常停止路径：不再重启、不递增重启计数、不触发 stopping->restarting 非法转移
        if (stop_requested.load()) {
            return false;
        }
        close_process();
        if (parser) {
            parser->reset();
        }
        ring.clear();
        // 预算判定只读、不计数：restarts 语义 = 真正进入重启并启动新进程的次数
        // （因达上限被拒的那次不计入），且计数发生在所有 stop 检查之后。
        std::uint64_t planned_restart = 0;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (stop_requested.load()) {
                return false;
            }
            planned_restart = stats_data.restarts + 1;
        }
        if (planned_restart > static_cast<std::uint64_t>(std::max(0, opt.stream.max_restarts))) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                stats_data.last_error =
                    std::string("自动重启次数超限: ") + reason + "（已尝试 " +
                    std::to_string(stats_data.restarts) + " 次）";
            }
            fail(std::string("自动重启次数超限（已尝试 ") +
                 std::to_string(planned_restart - 1) + " 次）: " + reason);
            return false;
        }
        if (stop_requested.load()) {
            return false; // stop 已开始：直接收尾，避免 stopping->restarting 非法转移
        }
        set_state(stream_state::restarting, reason);
        if (stop_requested.load()) {
            return false;
        }
        // stop 检查全部通过后，才把这次重启计入「重启尝试数」
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (stop_requested.load()) {
                return false;
            }
            ++stats_data.restarts;
            if (count_drop) {
                ++stats_data.drops;
            }
            stats_data.last_error = std::string("屏幕流重启: ") + reason;
        }
        if (!spawn_process()) {
            for (int attempt = 0; attempt < 3 && !stop_requested.load(); ++attempt) {
                clock.sleep_ms(100);
                if (spawn_process()) {
                    break;
                }
            }
        }
        if (!has_process) {
            if (stop_requested.load()) {
                return false;
            }
            fail(std::string("屏幕流重启失败: ") + last_error());
            return false;
        }
        if (stop_requested.load()) {
            close_process();
            return false;
        }
        restart_pending = true;
        last_data_us = clock.now_us();
        deadline_us = compute_deadline();
        set_state(png_mode ? stream_state::degraded : stream_state::streaming, reason);
        if (should_log("stream_restart", std::max(1000, opt.adb.log_throttle_ms))) {
            print(MES::_log, "<adb> 屏幕流重启完成: " + std::string(reason));
        }
        return true;
    }

    // ------------------------------------------------------------------
    // 泵线程
    // ------------------------------------------------------------------

    void interruptible_sleep(int ms) {
        int remaining = std::max(0, ms);
        while (remaining > 0 && !stop_requested.load()) {
            const int step = std::min(remaining, 20);
            clock.sleep_ms(step);
            remaining -= step;
        }
    }

    void pump_h26x() {
        while (!stop_requested.load()) {
            std::string chunk;
            if (has_process) {
                chunk = process.read(k_stream_read_timeout_ms);
            }
            const std::uint64_t now = clock.now_us();
            if (!chunk.empty()) {
                last_data_us = now;
                if (!ring.append(chunk)) {
                    if (!restart_stream("字节缓冲溢出", true)) {
                        return;
                    }
                    continue;
                }
                const parse_outcome outcome = parse_ring();
                if (outcome == parse_outcome::fatal) {
                    return; // 已进入 failed（如单帧载荷超限）
                }
                if (outcome == parse_outcome::overflow) {
                    if (!restart_stream("解析缓冲溢出", true)) {
                        return;
                    }
                    continue;
                }
            } else if (!has_process || !process.running()) {
                if (!restart_stream("进程结束(EOF)")) {
                    return;
                }
                continue;
            }
            if (stop_requested.load()) {
                break;
            }
            // 时限/看门狗每轮都检查：数据连续到达时也不能跳过（180s 上限处理）
            const std::uint64_t after = clock.now_us();
            if (after > last_data_us && (after - last_data_us) > watchdog_us()) {
                if (!restart_stream("看门狗超时")) {
                    return;
                }
                continue;
            }
            if (deadline_us != 0 && after >= deadline_us) {
                if (!restart_stream("时限到点")) {
                    return;
                }
                continue;
            }
            if (chunk.empty()) {
                clock.sleep_ms(1); // 假进程下避免空转；真实读已有 50ms 阻塞
            }
        }
    }

    void pump_png() {
        while (!stop_requested.load()) {
            if (!has_process) {
                if (!spawn_process()) {
                    if (!restart_stream("PNG 进程启动失败")) {
                        return;
                    }
                    continue;
                }
                last_data_us = clock.now_us();
            }
            bool aborted = false;
            while (!stop_requested.load()) {
                const std::string chunk = process.read(k_stream_read_timeout_ms);
                const std::uint64_t now = clock.now_us();
                if (!chunk.empty()) {
                    last_data_us = now;
                    if (!ring.append(chunk)) {
                        aborted = true;
                        break;
                    }
                } else {
                    clock.sleep_ms(1);
                }
                if (!process.running()) {
                    break;
                }
                if (now > last_data_us && (now - last_data_us) > watchdog_us()) {
                    aborted = true;
                    break;
                }
            }
            std::string bytes = ring.take_all();
            close_process();
            if (stop_requested.load()) {
                break;
            }
            if (aborted) {
                if (!restart_stream("PNG 采集异常", true)) {
                    return;
                }
                continue;
            }
            if (bytes.empty() || !looks_like_png(bytes)) {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    ++stats_data.drops;
                }
                if (!restart_stream("PNG 输出非法")) {
                    return;
                }
                continue;
            }
            if (!emit_png_frame(std::move(bytes))) {
                return; // PNG 超大/编码失败：已置 failed 并给出 last_error
            }
            interruptible_sleep(opt.stream.png_interval_ms);
            if (stop_requested.load()) {
                break;
            }
            if (!spawn_process()) {
                if (!restart_stream("PNG 进程启动失败")) {
                    return;
                }
                continue;
            }
            last_data_us = clock.now_us();
        }
    }

    void pump_main() {
        if (png_mode) {
            pump_png();
        } else {
            pump_h26x();
        }        close_process();
        ring.clear();
        parser.reset();
        encoder.reset();
        running_flag = false;
    }

    // ------------------------------------------------------------------
    // 生命周期
    // ------------------------------------------------------------------

    /**
     * @brief 重建前的收尾：上一次运行可能因 failed/EOF 自然结束但线程未 join
     * @details 对 joinable 的 std::thread 赋值会直接 terminate，因此重新 start 前必须
     *          先 join 残留的泵线程/分发线程，并释放上一轮的内存池（顺序：环→池→令牌）。
     */
    void prepare_restart() {
        if (pump_thread.joinable()) {
            pump_thread.join();
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            stop_requested = true;
            ++dispatch_generation; // 旧代际的池任务自弃
        }
        dispatch_cv.notify_all();
        if (dispatch_thread.joinable()) {
            dispatch_thread.join();
        }
        close_process();
        ring.clear();
        pool.reset();
        token.reset();
        parser.reset();
        encoder.reset();
        {
            std::lock_guard<std::mutex> lock(mutex);
            stop_requested = false;
            dispatch_busy = false;
            dispatch_busy_generation = 0;
            mode = dispatch_mode::none;
            frames.clear();
            queued_bytes = 0;
            sink_set = static_cast<bool>(sink);
        }
    }

    adb_result<void> start(options incoming) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (running_flag.load()) {
                return adb_result<void>::failure(adb_error::invalid_state, "屏幕流已在运行");
            }
            const stream_state current = sm.state();
            if (current == stream_state::starting || current == stream_state::streaming ||
                current == stream_state::restarting || current == stream_state::degraded ||
                current == stream_state::stopping) {
                return adb_result<void>::failure(
                    adb_error::invalid_state,
                    std::string("当前状态不允许 start: ") + stream_state_name(current));
            }
        }
        auto validated = validate_stream_config(incoming.stream);
        if (!validated.ok()) {
            return validated;
        }
        // 上一次运行可能自然结束（failed/EOF）而线程仍可 join：重建前必须收尾
        prepare_restart();

        opt = std::move(incoming);
        clock = opt.clock.now_us ? opt.clock : stream_clock::steady();
        opt.clock = clock;
        factory = opt.factory ? opt.factory : make_real_process_factory();
        probe = opt.probe ? opt.probe : capability_probe_fn(&probe_capability);
        stop_requested = false;
        running_flag = false;
        mode = dispatch_mode::none;
        dispatch_busy = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            frames.clear();
            queued_bytes = 0;
            stats_data = stream_stats{};
            stats_data.state = sm.state();
        }

        set_state(stream_state::starting, "start");

        // 能力探测（同步完成：start 返回时能力已确定并已尝试启动首进程）
        // 缓存是三态（未探测/确认支持/确认不支持）：只从缓存继承已探测结论，
        // 未探测的编码仍按当前 codec_preference 补探测，绝不把「未探测」当不支持。
        stream_capability capability;
        const std::string cache_key = capability_cache_key(opt.adb, opt.stream);
        const bool cache_enabled = opt.stream.use_capability_cache && !cache_key.empty();
        if (cache_enabled) {
            (void)cached_capability(cache_key, capability);
        }
        capability = probe(opt.adb, opt.stream, capability, clock, factory);
        if (cache_enabled) {
            cache_capability(cache_key, capability);
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            capability_snapshot = capability;
        }

        codec chosen = codec::h264;
        if (!pick_codec(capability, opt.stream.codec_preference, chosen)) {
            const std::string reason =
                capability.probe_error.empty()
                    ? "设备无可用屏幕采集能力（H.265/H.264/PNG 均不可用）"
                    : ("设备无可用屏幕采集能力: " + capability.probe_error);
            fail(reason);
            return adb_result<void>::failure(adb_error::capability_unsupported, reason);
        }
        png_mode = chosen == codec::png;
        {
            std::lock_guard<std::mutex> lock(mutex);
            active_codec = chosen;
            stats_data.current_codec = chosen;
            stats_data.state = sm.state();
        }

        // 内存令牌 + 固定块池 + 有界环形缓冲
        // 注意销毁顺序：环持有池块 → 先清环，再销毁池，最后销毁令牌（池的析构会归还到令牌）
        ring.clear();
        pool.reset();
        token.reset();
        const std::size_t blocks =
            std::max<std::size_t>(2, opt.stream.max_queue_bytes / k_stream_block_size + 2);
        token = std::make_unique<runtime::memory::MemoryToken>(
            "adb.screen_stream", blocks * k_stream_block_size + 1024u * 1024u);
        pool = std::make_unique<runtime::memory::BufferPool>(*token, k_stream_block_size, blocks);
        if (pool->total_blocks() == 0) {
            fail("屏幕流内存令牌/块池初始化失败");
            return adb_result<void>::failure(adb_error::internal_error,
                                             "屏幕流内存令牌/块池初始化失败");
        }
        ring.configure(opt.stream.max_queue_bytes, pool.get(), k_stream_block_size);

        encoder = std::make_unique<frame_encoder>(opt.stream.max_payload_bytes);
        parser = png_mode ? nullptr : std::make_unique<annex_b_parser>(chosen);
        policy = resolve_time_limit(opt.stream, capability);
        restart_pending = true;
        parser_dropped_seen = 0;
        last_timestamp_us = 0;

        if (!spawn_process()) {
            const std::string reason = last_error();
            fail(reason.empty() ? "采集进程启动失败" : reason);
            return adb_result<void>::failure(adb_error::process_start_failed,
                                             reason.empty() ? "采集进程启动失败" : reason);
        }
        last_data_us = clock.now_us();
        deadline_us = compute_deadline();
        set_state(png_mode ? stream_state::degraded : stream_state::streaming, "首进程启动");

        ensure_dispatcher();
        running_flag = true;
        auto self = shared_from_this();
        pump_thread = std::thread([self]() { self->pump_main(); });
        if (should_log("stream_started", 0)) {
            print(MES::_log, "<adb> 屏幕流启动: codec=" + std::string(codec_name(chosen)) +
                                 " time_limit=" +
                                 std::to_string(policy.command_time_limit_sec) + "s" +
                                 " restart_after=" +
                                 std::to_string(policy.proactive_restart_sec) + "s");
        }
        return adb_result<void>::success();
    }

    void stop() {
        bool was_active = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            const stream_state current = sm.state();
            was_active = current != stream_state::idle && current != stream_state::stopped;
            if (current == stream_state::idle) {
                (void)sm.transition(stream_state::stopped);
            } else if (current != stream_state::stopped && current != stream_state::failed) {
                (void)sm.transition(stream_state::stopping);
            }
            stats_data.state = sm.state();
            stop_requested = true;
            sink_set = false;
            ++dispatch_generation; // stop 后迟到的池 drain 任务必须自弃，不再回调
        }
        frame_cv.notify_all();
        dispatch_cv.notify_all();
        if (pump_thread.joinable()) {
            pump_thread.join();
        }
        {
            std::unique_lock<std::mutex> lock(mutex);
            // 线程池在关闭窗口内可能丢弃分发任务：最多等 2s，超时强制复位避免卡死
            dispatch_done_cv.wait_for(lock, std::chrono::seconds(2),
                                      [this]() { return !dispatch_busy; });
            dispatch_busy = false;
            dispatch_busy_generation = 0;
            frames.clear();
            queued_bytes = 0;
            if (sm.state() == stream_state::stopping) {
                (void)sm.transition(stream_state::stopped);
            }
            stats_data.state = sm.state();
        }
        dispatch_cv.notify_all();
        if (dispatch_thread.joinable()) {
            dispatch_thread.join();
        }
        close_process();
        ring.clear();
        pool.reset();
        token.reset();
        parser.reset();
        encoder.reset();
        running_flag = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            mode = dispatch_mode::none;
        }
        if (was_active && should_log("stream_stopped", 0)) {
            print(MES::_log, "<adb> 屏幕流已停止");
        }
    }
};

// ============================================================================
// stream_engine 公开转发
// ============================================================================

stream_engine::stream_engine() : impl_(std::make_shared<Impl>()) {}

stream_engine::~stream_engine() {
    if (impl_) {
        impl_->stop();
    }
}

stream_engine::stream_engine(stream_engine&&) noexcept = default;

stream_engine& stream_engine::operator=(stream_engine&&) noexcept = default;

adb_result<void> stream_engine::start(options opts) {
    if (!impl_) {
        return adb_result<void>::failure(adb_error::internal_error, "屏幕流引擎未初始化");
    }
    return impl_->start(std::move(opts));
}

void stream_engine::stop() {
    if (impl_) {
        impl_->stop();
    }
}

bool stream_engine::running() const {
    return impl_ && impl_->running_flag.load();
}

stream_state stream_engine::state() const {
    if (!impl_) {
        return stream_state::idle;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->sm.state();
}

stream_capability stream_engine::capability() const {
    if (!impl_) {
        return {};
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->capability_snapshot;
}

stream_stats stream_engine::stats() const {
    if (!impl_) {
        return {};
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    stream_stats snapshot = impl_->stats_data;
    snapshot.state = impl_->sm.state();
    return snapshot;
}

void stream_engine::set_frame_sink(frame_sink sink) {
    if (!impl_) {
        return;
    }
    bool start_dispatch = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->sink = std::move(sink);
        impl_->sink_set = static_cast<bool>(impl_->sink);
        start_dispatch = impl_->sink_set && impl_->mode == Impl::dispatch_mode::none;
        if (!impl_->sink_set) {
            impl_->frames.clear();
            impl_->queued_bytes = 0;
        }
    }
    if (start_dispatch) {
        impl_->ensure_dispatcher();
    }
}

adb_result<frame_data> stream_engine::next_frame(int timeout_ms) {
    if (!impl_) {
        return adb_result<frame_data>::failure(adb_error::internal_error, "屏幕流引擎未初始化");
    }
    std::unique_lock<std::mutex> lock(impl_->mutex);
    if (impl_->sink_set) {
        return adb_result<frame_data>::failure(adb_error::invalid_state,
                                               "已设置帧回调，next_frame 不可用");
    }
    if (impl_->frames.empty() && timeout_ms > 0) {
        impl_->frame_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this]() {
            return !impl_->frames.empty() || impl_->stop_requested.load();
        });
    }
    if (impl_->frames.empty()) {
        return adb_result<frame_data>::failure(adb_error::timeout, "等待屏幕帧超时");
    }
    frame_data frame = std::move(impl_->frames.front());
    impl_->frames.pop_front();
    impl_->queued_bytes -= frame.payload.size();
    return adb_result<frame_data>::success(std::move(frame));
}

} // namespace comm::adb::detail
