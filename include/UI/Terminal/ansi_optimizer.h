#pragma once

/**
 * @file ansi_optimizer.h
 * @brief ANSI escape sequence optimizer with state caching
 *
 * Reduces terminal parsing overhead by skipping redundant ANSI escape
 * sequences. Tracks cursor position, foreground/background colors, and
 * style flags, emitting only when state actually changes.
 *
 * Typical usage:
 * @code
 *   ansi_optimizer opt;
 *   opt.begin_frame();
 *   opt.append_fg_color(255, 100, 50);   // emits \033[38;2;255;100;50m
 *   opt.append_fg_color(255, 100, 50);   // skipped (same color)
 *   opt.append_cursor_move(5, 10);       // emits \033[5;10H
 *   opt.append_cursor_move(5, 10);       // skipped (same position)
 *   opt.append_text("Hello", 5);         // appends plain text
 *   const std::string& frame = opt.finish();
 *   // Write frame via console_writer
 * @endcode
 */

#include <cstddef>
#include <cstdint>
#include <string>

namespace ui {
namespace terminal {

/**
 * @brief ANSI escape sequence optimizer.
 *
 * Maintains state for the last emitted cursor position, foreground color,
 * background color, and style flags. Each append_* method compares the new
 * state against the cached state and only emits the ANSI sequence if the
 * value has changed.
 *
 * After begin_frame(), all cached state is reset to "unknown" so the first
 * call of each append_* always emits.
 */
class ansi_optimizer {
public:
    ansi_optimizer();

    /**
     * @brief Pre-allocate internal buffer.
     * @param capacity  Initial buffer capacity in bytes (default 16KB).
     */
    explicit ansi_optimizer(std::size_t capacity);

    // Non-copyable
    ansi_optimizer(const ansi_optimizer&) = delete;
    ansi_optimizer& operator=(const ansi_optimizer&) = delete;

    // Movable
    ansi_optimizer(ansi_optimizer&& other) noexcept;
    ansi_optimizer& operator=(ansi_optimizer&& other) noexcept;

    /**
     * @brief Begin a new frame.
     *
     * Clears the output buffer and resets all cached state so that
     * the first call to each append_* always emits its sequence.
     */
    void begin_frame();

    /**
     * @brief Append a cursor-move sequence (if position changed).
     *
     * Emits `\033[row;colH` when the position differs from the last
     * recorded position. Rows and columns are 1-based (matching ANSI).
     *
     * @param row  Target row (1-based).
     * @param col  Target column (1-based).
     */
    void append_cursor_move(int row, int col);

    /**
     * @brief Append a foreground color sequence (if color changed).
     *
     * Emits `\033[38;2;r;g;bm` when the color differs from the cached value.
     *
     * @param r  Red component (0-255).
     * @param g  Green component (0-255).
     * @param b  Blue component (0-255).
     */
    void append_fg_color(uint8_t r, uint8_t g, uint8_t b);

    /**
     * @brief Append a background color sequence (if color changed).
     *
     * Emits `\033[48;2;r;g;bm` when the color differs from the cached value.
     *
     * @param r  Red component (0-255).
     * @param g  Green component (0-255).
     * @param b  Blue component (0-255).
     */
    void append_bg_color(uint8_t r, uint8_t g, uint8_t b);

    /**
     * @brief Append a style sequence (if flags changed).
     *
     * Emits `\033[0;1;2;3;4m` (reset + apply active flags) when the flags
     * differ from the cached value.
     *
     * @param flags  Bitmask of style flags (bold=1, dim=2, italic=4, underline=8).
     */
    void append_style(uint8_t flags);

    /**
     * @brief Append a raw ANSI escape sequence.
     *
     * Raw sequences are always appended unconditionally and they reset
     * the internal cache because the terminal state after an arbitrary
     * sequence is unknown.
     *
     * @param ansi_seq  The raw ANSI escape sequence string.
     */
    void append_raw(const std::string& ansi_seq);

    /**
     * @brief Append a raw ANSI escape sequence (C string).
     * @param ansi_seq  Null-terminated ANSI escape sequence.
     */
    void append_raw(const char* ansi_seq);

    /**
     * @brief Append plain text (no escape sequences).
     *
     * Does not affect any cached state.
     *
     * @param text  Pointer to text data.
     * @param len   Number of bytes.
     */
    void append_text(const char* text, std::size_t len);

    /**
     * @brief Finish the current frame and return the optimized output.
     *
     * @return Const reference to the internal buffer containing all
     *         emitted sequences and text.
     */
    const std::string& finish();

    /**
     * @brief Get a const reference to the current buffer.
     *
     * Useful for inspecting partial output without calling finish().
     *
     * @return Const reference to the internal buffer.
     */
    const std::string& buffer() const noexcept;

    /**
     * @brief Get the number of bytes written to the buffer so far.
     * @return Buffer size in bytes.
     */
    std::size_t size() const noexcept;

    /**
     * @brief Check if the buffer is empty.
     * @return true if no output has been generated.
     */
    bool empty() const noexcept;

    // ========================================================================
    // ANSI sequence generation helpers (public for testing)
    // ========================================================================

    /**
     * @brief Generate a cursor-move ANSI sequence.
     * @return `\033[row;colH`
     */
    static std::string make_cursor_move(int row, int col);

    /**
     * @brief Generate a foreground true-color ANSI sequence.
     * @return `\033[38;2;r;g;bm`
     */
    static std::string make_fg_color(uint8_t r, uint8_t g, uint8_t b);

    /**
     * @brief Generate a background true-color ANSI sequence.
     * @return `\033[48;2;r;g;bm`
     */
    static std::string make_bg_color(uint8_t r, uint8_t g, uint8_t b);

    /**
     * @brief Generate a style ANSI sequence (reset + apply flags).
     *
     * The sequence always starts with `\033[0` (SGR reset) followed by
     * the codes for each active flag.
     *
     * @param flags  Bitmask: bold=1, dim=2, italic=4, underline=8.
     * @return The complete style escape sequence.
     */
    static std::string make_style(uint8_t flags);

private:
    // Output buffer
    std::string buffer_;

    // Cached cursor position (-1 = unknown / not yet set)
    int last_row_ = -1;
    int last_col_ = -1;

    // Cached colors (-1 = unknown)
    int last_fg_r_ = -1;
    int last_fg_g_ = -1;
    int last_fg_b_ = -1;

    int last_bg_r_ = -1;
    int last_bg_g_ = -1;
    int last_bg_b_ = -1;

    // Cached style flags (-1 = unknown)
    int last_style_ = -1;

    // Whether cache has been initialized (after begin_frame, before any append,
    // everything is "unknown" so first append always emits)
    bool cache_valid_ = false;
};

} // namespace terminal
} // namespace ui
