#pragma once

/**
 * @file console_writer.h
 * @brief Cross-platform console writer abstraction
 *
 * Provides atomic frame-write capability that bypasses iostream overhead.
 * - Win32: uses WriteFile() with ENABLE_VIRTUAL_TERMINAL_PROCESSING
 * - POSIX: uses direct write() syscall
 */

#include <cstddef>
#include <cstdint>
#include <string>

#ifdef _WIN32
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <Windows.h>
#else
#   include <unistd.h>
#endif

namespace ui {
namespace terminal {

/**
 * @brief Cross-platform console writer for atomic frame output.
 *
 * Wraps Win32 WriteFile / POSIX write() to write complete frames
 * in a single system call, eliminating iostream overhead and ensuring
 * atomic display updates.
 *
 * @code
 *   console_writer writer;
 *   if (writer.is_valid()) {
 *       writer.write_frame(rendered_frame);
 *   }
 * @endcode
 */
class console_writer {
public:
    /**
     * @brief Construct and initialize the console writer.
     *
     * On Win32, acquires the stdout handle and enables
     * ENABLE_VIRTUAL_TERMINAL_PROCESSING for ANSI escape support.
     * On POSIX, stores STDOUT_FILENO.
     */
    console_writer();

    /**
     * @brief Non-copyable.
     */
    console_writer(const console_writer&) = delete;
    console_writer& operator=(const console_writer&) = delete;

    /**
     * @brief Movable.
     */
    console_writer(console_writer&& other) noexcept;
    console_writer& operator=(console_writer&& other) noexcept;

    /**
     * @brief Destroy the writer (closes Win32 handle if owned).
     */
    ~console_writer();

    /**
     * @brief Write a raw buffer as a single atomic frame.
     *
     * @param data  Pointer to the UTF-8 frame data.
     * @param len   Number of bytes to write.
     * @return Number of bytes written, or -1 on error.
     */
    std::ptrdiff_t write_frame(const char* data, std::size_t len);

    /**
     * @brief Write a string as a single atomic frame.
     *
     * @param frame  The frame content (UTF-8).
     * @return Number of bytes written, or -1 on error.
     */
    std::ptrdiff_t write_frame(const std::string& frame);

    /**
     * @brief Check if the writer is initialized and ready.
     * @return true if the console handle is valid.
     */
    bool is_valid() const noexcept;

private:
#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    bool   owns_handle_ = false;
#else
    int fd_ = -1;
#endif
};

} // namespace terminal
} // namespace ui
