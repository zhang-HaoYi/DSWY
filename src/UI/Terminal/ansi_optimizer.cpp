/**
 * @file ansi_optimizer.cpp
 * @brief ANSI escape sequence optimizer implementation
 *
 * State-caching optimizer that skips redundant ANSI escape sequences
 * to reduce terminal parsing overhead.
 */

#include "UI/Terminal/ansi_optimizer.h"

#include <cstdio>   // snprintf
#include <cstring>  // memcpy
#include <utility>  // std::move

namespace ui {
namespace terminal {

// ============================================================================
// Constants
// ============================================================================

static constexpr std::size_t kDefaultBufferCapacity = 16 * 1024;  // 16 KB

// Style flag bits
static constexpr uint8_t kStyleBold      = 1;
static constexpr uint8_t kStyleDim       = 2;
static constexpr uint8_t kStyleItalic    = 4;
static constexpr uint8_t kStyleUnderline = 8;

// ============================================================================
// Construction / Destruction
// ============================================================================

ansi_optimizer::ansi_optimizer() {
    buffer_.reserve(kDefaultBufferCapacity);
}

ansi_optimizer::ansi_optimizer(std::size_t capacity) {
    buffer_.reserve(capacity);
}

// ============================================================================
// Move operations
// ============================================================================

ansi_optimizer::ansi_optimizer(ansi_optimizer&& other) noexcept
    : buffer_(std::move(other.buffer_))
    , last_row_(other.last_row_)
    , last_col_(other.last_col_)
    , last_fg_r_(other.last_fg_r_)
    , last_fg_g_(other.last_fg_g_)
    , last_fg_b_(other.last_fg_b_)
    , last_bg_r_(other.last_bg_r_)
    , last_bg_g_(other.last_bg_g_)
    , last_bg_b_(other.last_bg_b_)
    , last_style_(other.last_style_)
    , cache_valid_(other.cache_valid_)
{
    other.last_row_ = -1;
    other.last_col_ = -1;
    other.last_fg_r_ = -1;
    other.last_fg_g_ = -1;
    other.last_fg_b_ = -1;
    other.last_bg_r_ = -1;
    other.last_bg_g_ = -1;
    other.last_bg_b_ = -1;
    other.last_style_ = -1;
    other.cache_valid_ = false;
}

ansi_optimizer& ansi_optimizer::operator=(ansi_optimizer&& other) noexcept {
    if (this != &other) {
        buffer_        = std::move(other.buffer_);
        last_row_      = other.last_row_;
        last_col_      = other.last_col_;
        last_fg_r_     = other.last_fg_r_;
        last_fg_g_     = other.last_fg_g_;
        last_fg_b_     = other.last_fg_b_;
        last_bg_r_     = other.last_bg_r_;
        last_bg_g_     = other.last_bg_g_;
        last_bg_b_     = other.last_bg_b_;
        last_style_    = other.last_style_;
        cache_valid_   = other.cache_valid_;

        other.last_row_    = -1;
        other.last_col_    = -1;
        other.last_fg_r_   = -1;
        other.last_fg_g_   = -1;
        other.last_fg_b_   = -1;
        other.last_bg_r_   = -1;
        other.last_bg_g_   = -1;
        other.last_bg_b_   = -1;
        other.last_style_  = -1;
        other.cache_valid_ = false;
    }
    return *this;
}

// ============================================================================
// begin_frame
// ============================================================================

void ansi_optimizer::begin_frame() {
    buffer_.clear();

    // Reset all cached state to "unknown" so the first append_* always emits.
    last_row_    = -1;
    last_col_    = -1;
    last_fg_r_   = -1;
    last_fg_g_   = -1;
    last_fg_b_   = -1;
    last_bg_r_   = -1;
    last_bg_g_   = -1;
    last_bg_b_   = -1;
    last_style_  = -1;
    cache_valid_ = false;
}

// ============================================================================
// append_cursor_move
// ============================================================================

void ansi_optimizer::append_cursor_move(int row, int col) {
    if (!cache_valid_ || row != last_row_ || col != last_col_) {
        buffer_.append(make_cursor_move(row, col));
        last_row_ = row;
        last_col_ = col;
        cache_valid_ = true;
    }
}

// ============================================================================
// append_fg_color
// ============================================================================

void ansi_optimizer::append_fg_color(uint8_t r, uint8_t g, uint8_t b) {
    if (!cache_valid_ ||
        r != static_cast<uint8_t>(last_fg_r_) ||
        g != static_cast<uint8_t>(last_fg_g_) ||
        b != static_cast<uint8_t>(last_fg_b_))
    {
        buffer_.append(make_fg_color(r, g, b));
        last_fg_r_ = r;
        last_fg_g_ = g;
        last_fg_b_ = b;
        cache_valid_ = true;
    }
}

// ============================================================================
// append_bg_color
// ============================================================================

void ansi_optimizer::append_bg_color(uint8_t r, uint8_t g, uint8_t b) {
    if (!cache_valid_ ||
        r != static_cast<uint8_t>(last_bg_r_) ||
        g != static_cast<uint8_t>(last_bg_g_) ||
        b != static_cast<uint8_t>(last_bg_b_))
    {
        buffer_.append(make_bg_color(r, g, b));
        last_bg_r_ = r;
        last_bg_g_ = g;
        last_bg_b_ = b;
        cache_valid_ = true;
    }
}

// ============================================================================
// append_style
// ============================================================================

void ansi_optimizer::append_style(uint8_t flags) {
    if (!cache_valid_ || static_cast<int>(flags) != last_style_) {
        buffer_.append(make_style(flags));
        last_style_ = static_cast<int>(flags);
        cache_valid_ = true;
        // make_style 总是以 SGR Reset(\033[0m) 开头，会复位前景/背景到终端默认：
        // 必须同时使 fg/bg 缓存失效，否则后续 append_fg_color/append_bg_color 被去重
        // 跳过，导致带样式格子（如菜单选中高亮的 bold+橙底）颜色丢失而显示透明
        last_fg_r_ = last_fg_g_ = last_fg_b_ = -1;
        last_bg_r_ = last_bg_g_ = last_bg_b_ = -1;
    }
}

// ============================================================================
// append_raw
// ============================================================================

void ansi_optimizer::append_raw(const std::string& ansi_seq) {
    buffer_.append(ansi_seq);
    // Raw sequences may change arbitrary terminal state; invalidate cache.
    last_row_    = -1;
    last_col_    = -1;
    last_fg_r_   = -1;
    last_fg_g_   = -1;
    last_fg_b_   = -1;
    last_bg_r_   = -1;
    last_bg_g_   = -1;
    last_bg_b_   = -1;
    last_style_  = -1;
    cache_valid_ = false;
}

void ansi_optimizer::append_raw(const char* ansi_seq) {
    if (ansi_seq) {
        buffer_.append(ansi_seq);
        // Invalidate cache (see above).
        last_row_    = -1;
        last_col_    = -1;
        last_fg_r_   = -1;
        last_fg_g_   = -1;
        last_fg_b_   = -1;
        last_bg_r_   = -1;
        last_bg_g_   = -1;
        last_bg_b_   = -1;
        last_style_  = -1;
        cache_valid_ = false;
    }
}

// ============================================================================
// append_text
// ============================================================================

void ansi_optimizer::append_text(const char* text, std::size_t len) {
    if (text && len > 0) {
        buffer_.append(text, len);
        // Plain text does not change terminal state; cache remains valid.
    }
}

// ============================================================================
// finish
// ============================================================================

const std::string& ansi_optimizer::finish() {
    return buffer_;
}

// ============================================================================
// buffer / size / empty
// ============================================================================

const std::string& ansi_optimizer::buffer() const noexcept {
    return buffer_;
}

std::size_t ansi_optimizer::size() const noexcept {
    return buffer_.size();
}

bool ansi_optimizer::empty() const noexcept {
    return buffer_.empty();
}

// ============================================================================
// ANSI sequence generation helpers
// ============================================================================

std::string ansi_optimizer::make_cursor_move(int row, int col) {
    // ESC[row;colH  — rows and columns are 1-based in ANSI
    char buf[32];
    int n = std::snprintf(buf, sizeof(buf), "\033[%d;%dH", row, col);
    return std::string(buf, static_cast<std::size_t>(n));
}

std::string ansi_optimizer::make_fg_color(uint8_t r, uint8_t g, uint8_t b) {
    // ESC[38;2;r;g;bm  — 24-bit foreground color
    char buf[32];
    int n = std::snprintf(buf, sizeof(buf), "\033[38;2;%u;%u;%um",
                          static_cast<unsigned>(r),
                          static_cast<unsigned>(g),
                          static_cast<unsigned>(b));
    return std::string(buf, static_cast<std::size_t>(n));
}

std::string ansi_optimizer::make_bg_color(uint8_t r, uint8_t g, uint8_t b) {
    // ESC[48;2;r;g;bm  — 24-bit background color
    char buf[32];
    int n = std::snprintf(buf, sizeof(buf), "\033[48;2;%u;%u;%um",
                          static_cast<unsigned>(r),
                          static_cast<unsigned>(g),
                          static_cast<unsigned>(b));
    return std::string(buf, static_cast<std::size_t>(n));
}

std::string ansi_optimizer::make_style(uint8_t flags) {
    // ESC[0;...m  — always reset first, then apply active flags
    // SGR codes: bold=1, dim=2, italic=3, underline=4
    char buf[64];
    int pos = 0;
    buf[pos++] = '\033';
    buf[pos++] = '[';
    buf[pos++] = '0';  // SGR reset

    if (flags & kStyleBold) {
        pos += std::snprintf(buf + pos, sizeof(buf) - pos, ";1");
    }
    if (flags & kStyleDim) {
        pos += std::snprintf(buf + pos, sizeof(buf) - pos, ";2");
    }
    if (flags & kStyleItalic) {
        pos += std::snprintf(buf + pos, sizeof(buf) - pos, ";3");
    }
    if (flags & kStyleUnderline) {
        pos += std::snprintf(buf + pos, sizeof(buf) - pos, ";4");
    }

    buf[pos++] = 'm';
    return std::string(buf, static_cast<std::size_t>(pos));
}

} // namespace terminal
} // namespace ui
