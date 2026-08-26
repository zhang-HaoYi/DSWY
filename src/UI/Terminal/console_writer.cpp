/**
 * @file console_writer.cpp
 * @brief Cross-platform console writer implementation
 */

#include "UI/Terminal/console_writer.h"

#include <cstring>

namespace ui {
namespace terminal {

// ============================================================================
// Constructor / Destructor
// ============================================================================

console_writer::console_writer() {
#ifdef _WIN32
    // Acquire the stdout console handle
    handle_ = ::GetStdHandle(STD_OUTPUT_HANDLE);
    if (handle_ == INVALID_HANDLE_VALUE || handle_ == nullptr) {
        handle_ = INVALID_HANDLE_VALUE;
        return;
    }

    // Enable ANSI escape sequence processing (virtual terminal processing).
    // This is needed for modern Windows terminals (10+) to interpret escape
    // sequences like colors, cursor movement, etc.
    DWORD mode = 0;
    if (::GetConsoleMode(handle_, &mode)) {
        mode |= ENABLE_VIRTUAL_TERMINAL_PROCESSING;
        if (!::SetConsoleMode(handle_, mode)) {
            // Some older terminals may not support this; proceed anyway.
            // The writer is still usable for plain text output.
        }
    }
#else
    // POSIX: stdout file descriptor
    fd_ = STDOUT_FILENO;
#endif
}

console_writer::~console_writer() {
#ifdef _WIN32
    // We do NOT close the stdout handle; it is owned by the CRT/OS.
    handle_ = INVALID_HANDLE_VALUE;
#else
    // We do NOT close stdout; it is owned by the OS.
    fd_ = -1;
#endif
}

// ============================================================================
// Move operations
// ============================================================================

console_writer::console_writer(console_writer&& other) noexcept
#ifdef _WIN32
    : handle_(other.handle_), owns_handle_(other.owns_handle_)
{
    other.handle_ = INVALID_HANDLE_VALUE;
    other.owns_handle_ = false;
#else
    : fd_(other.fd_)
{
    other.fd_ = -1;
#endif
}

console_writer& console_writer::operator=(console_writer&& other) noexcept {
    if (this != &other) {
#ifdef _WIN32
        handle_ = other.handle_;
        owns_handle_ = other.owns_handle_;
        other.handle_ = INVALID_HANDLE_VALUE;
        other.owns_handle_ = false;
#else
        fd_ = other.fd_;
        other.fd_ = -1;
#endif
    }
    return *this;
}

// ============================================================================
// write_frame
// ============================================================================

std::ptrdiff_t console_writer::write_frame(const char* data, std::size_t len) {
    if (!data || len == 0) {
        return -1;
    }

#ifdef _WIN32
    if (!is_valid()) {
        return -1;
    }

    // WriteFile for atomic write to console.
    // We write the entire frame in a single call to minimize tearing.
    DWORD written = 0;
    BOOL result = ::WriteFile(
        handle_,
        data,
        static_cast<DWORD>(len),
        &written,
        nullptr
    );

    if (!result) {
        return -1;
    }
    return static_cast<std::ptrdiff_t>(written);
#else
    if (!is_valid()) {
        return -1;
    }

    // POSIX write() syscall — atomic for ≤ PIPE_BUF (4096) bytes,
    // which is sufficient for most frame writes.
    // For larger frames, a single write() still minimizes tearing.
    ssize_t written = ::write(fd_, data, len);
    if (written < 0) {
        return -1;
    }
    return static_cast<std::ptrdiff_t>(written);
#endif
}

std::ptrdiff_t console_writer::write_frame(const std::string& frame) {
    if (frame.empty()) {
        return -1;
    }
    return write_frame(frame.data(), frame.size());
}

// ============================================================================
// is_valid
// ============================================================================

bool console_writer::is_valid() const noexcept {
#ifdef _WIN32
    return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr;
#else
    return fd_ >= 0;
#endif
}

} // namespace terminal
} // namespace ui
