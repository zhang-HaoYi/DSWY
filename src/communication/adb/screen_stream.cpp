/**
 * @file screen_stream.cpp
 * @brief adb 屏幕流公共接口实现（PIMPL 转发到 detail::stream_engine）
 */

#include "communication/adb/screen_stream.hpp"

#include "communication/adb/adb_config.hpp"
#include "communication/adb/detail/screenrecord_backend.hpp"

#include <utility>

namespace comm::adb {

struct screen_stream::Impl {
    adb_config adb;               ///< 绑定的 adb 路径与设备序列号
    detail::stream_engine engine; ///< 流引擎（泵线程/编码/分发）
};

screen_stream::screen_stream() : impl_(std::make_unique<Impl>()) {}

screen_stream::screen_stream(adb_config config) : impl_(std::make_unique<Impl>()) {
    impl_->adb = std::move(config);
}

screen_stream::~screen_stream() {
    if (impl_) {
        impl_->engine.stop();
    }
}

screen_stream::screen_stream(screen_stream&&) noexcept = default;

screen_stream& screen_stream::operator=(screen_stream&&) noexcept = default;

adb_result<void> screen_stream::start(const stream_config& config) {
    if (!impl_) {
        return adb_result<void>::failure(adb_error::internal_error, "屏幕流未初始化");
    }
    // adb 路径绑定：显式 > MYLIB_ADB_PATH > PATH（与 T1 传输层同口径）
    auto resolved = resolve_adb_path(impl_->adb.adb_path);
    if (!resolved.ok()) {
        return adb_result<void>::failure(resolved.error(), resolved.message());
    }
    if (!impl_->adb.serial.empty()) {
        auto checked = validate_serial(impl_->adb.serial);
        if (!checked.ok()) {
            return checked;
        }
    }

    detail::stream_engine::options options;
    options.adb = impl_->adb;
    options.adb.adb_path = resolved.value();
    options.stream = config;
    options.clock = detail::stream_clock::steady();
    options.factory = detail::make_real_process_factory();
    options.probe = &detail::probe_capability; // 默认探测（含三态缓存补齐）
    return impl_->engine.start(std::move(options));
}

void screen_stream::stop() {
    if (impl_) {
        impl_->engine.stop();
    }
}

stream_state screen_stream::state() const {
    return impl_ ? impl_->engine.state() : stream_state::idle;
}

stream_capability screen_stream::capability() const {
    return impl_ ? impl_->engine.capability() : stream_capability{};
}

stream_stats screen_stream::stats() const {
    return impl_ ? impl_->engine.stats() : stream_stats{};
}

void screen_stream::set_frame_sink(frame_sink sink) {
    if (impl_) {
        impl_->engine.set_frame_sink(std::move(sink));
    }
}

adb_result<frame_data> screen_stream::next_frame(int timeout_ms) {
    if (!impl_) {
        return adb_result<frame_data>::failure(adb_error::internal_error, "屏幕流未初始化");
    }
    return impl_->engine.next_frame(timeout_ms);
}

void clear_capability_cache(const std::string& serial) {
    detail::clear_capability_cache_for_serial(serial);
}

} // namespace comm::adb
