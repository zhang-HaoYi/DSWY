/**
 * @file test_ansi_optimizer.cpp
 * @brief Tests for ANSI escape sequence optimizer
 *
 * Covers: begin_frame clearing, cursor/color/style dedup, raw reset,
 * text appending, and helper correctness.
 */

#include <debug/test.hpp>
#include "UI/Terminal/ansi_optimizer.h"

#include <string>

using namespace ui::terminal;

// ============================================================
// 1. begin_frame clears buffer
// ============================================================
DEBUG_TEST(ansi_optimizer, begin_frame_clears_buffer) {
    ansi_optimizer opt;
    opt.append_text("Hello", 5);
    DEBUG_EXPECT_FALSE(opt.buffer().empty());

    opt.begin_frame();
    DEBUG_EXPECT_TRUE(opt.buffer().empty());
}

// ============================================================
// 2. First cursor_move always emits
// ============================================================
DEBUG_TEST(ansi_optimizer, first_cursor_move_emits) {
    ansi_optimizer opt;
    opt.begin_frame();
    opt.append_cursor_move(1, 1);
    DEBUG_EXPECT_FALSE(opt.buffer().empty());
    DEBUG_EXPECT_EQ(opt.buffer(), std::string("\033[1;1H"));
}

// ============================================================
// 3. Skip duplicate cursor position
// ============================================================
DEBUG_TEST(ansi_optimizer, skip_duplicate_cursor) {
    ansi_optimizer opt;
    opt.begin_frame();

    opt.append_cursor_move(5, 10);
    std::size_t len_after_first = opt.size();

    // Same position — should be skipped
    opt.append_cursor_move(5, 10);
    DEBUG_EXPECT_EQ(opt.size(), len_after_first);
}

// ============================================================
// 4. Emit different cursor position
// ============================================================
DEBUG_TEST(ansi_optimizer, emit_different_cursor) {
    ansi_optimizer opt;
    opt.begin_frame();

    opt.append_cursor_move(5, 10);
    std::size_t len_after_first = opt.size();

    // Different position — should emit
    opt.append_cursor_move(5, 11);
    DEBUG_EXPECT_GT(opt.size(), len_after_first);
}

// ============================================================
// 5. Skip duplicate fg color
// ============================================================
DEBUG_TEST(ansi_optimizer, skip_duplicate_fg_color) {
    ansi_optimizer opt;
    opt.begin_frame();

    opt.append_fg_color(255, 100, 50);
    std::size_t len_after_first = opt.size();

    // Same color — should be skipped
    opt.append_fg_color(255, 100, 50);
    DEBUG_EXPECT_EQ(opt.size(), len_after_first);
}

// ============================================================
// 6. Emit different fg color
// ============================================================
DEBUG_TEST(ansi_optimizer, emit_different_fg_color) {
    ansi_optimizer opt;
    opt.begin_frame();

    opt.append_fg_color(255, 100, 50);
    std::size_t len_after_first = opt.size();

    // Different color — should emit
    opt.append_fg_color(0, 200, 100);
    DEBUG_EXPECT_GT(opt.size(), len_after_first);
}

// ============================================================
// 7. Skip duplicate bg color
// ============================================================
DEBUG_TEST(ansi_optimizer, skip_duplicate_bg_color) {
    ansi_optimizer opt;
    opt.begin_frame();

    opt.append_bg_color(10, 20, 30);
    std::size_t len_after_first = opt.size();

    // Same color — should be skipped
    opt.append_bg_color(10, 20, 30);
    DEBUG_EXPECT_EQ(opt.size(), len_after_first);
}

// ============================================================
// 8. Emit different bg color
// ============================================================
DEBUG_TEST(ansi_optimizer, emit_different_bg_color) {
    ansi_optimizer opt;
    opt.begin_frame();

    opt.append_bg_color(10, 20, 30);
    std::size_t len_after_first = opt.size();

    // Different color — should emit
    opt.append_bg_color(10, 20, 31);
    DEBUG_EXPECT_GT(opt.size(), len_after_first);
}

// ============================================================
// 9. Skip duplicate style
// ============================================================
DEBUG_TEST(ansi_optimizer, skip_duplicate_style) {
    ansi_optimizer opt;
    opt.begin_frame();

    opt.append_style(0x01);  // bold
    std::size_t len_after_first = opt.size();

    // Same style — should be skipped
    opt.append_style(0x01);
    DEBUG_EXPECT_EQ(opt.size(), len_after_first);
}

// ============================================================
// 10. Emit different style
// ============================================================
DEBUG_TEST(ansi_optimizer, emit_different_style) {
    ansi_optimizer opt;
    opt.begin_frame();

    opt.append_style(0x01);  // bold
    std::size_t len_after_first = opt.size();

    // Different style — should emit
    opt.append_style(0x04);  // italic
    DEBUG_EXPECT_GT(opt.size(), len_after_first);
}

// ============================================================
// 11. Raw sequence resets cache (cursor emitted again after raw)
// ============================================================
DEBUG_TEST(ansi_optimizer, raw_resets_cache) {
    ansi_optimizer opt;
    opt.begin_frame();

    // Set and skip cursor
    opt.append_cursor_move(5, 5);
    std::size_t len_after_cursor = opt.size();

    opt.append_cursor_move(5, 5);
    DEBUG_EXPECT_EQ(opt.size(), len_after_cursor);  // skipped

    // Append raw sequence — invalidates cache
    opt.append_raw("\033[2J");

    // Same cursor position should emit again after raw
    opt.append_cursor_move(5, 5);
    DEBUG_EXPECT_GT(opt.size(), len_after_cursor);
}

// ============================================================
// 12. Raw sequence (C string) also resets cache
// ============================================================
DEBUG_TEST(ansi_optimizer, raw_cstring_resets_cache) {
    ansi_optimizer opt;
    opt.begin_frame();

    opt.append_fg_color(100, 100, 100);
    std::size_t len_after_fg = opt.size();

    // Same color skipped
    opt.append_fg_color(100, 100, 100);
    DEBUG_EXPECT_EQ(opt.size(), len_after_fg);

    // Raw C string resets
    opt.append_raw("\033[0m");

    // Same color should emit again
    opt.append_fg_color(100, 100, 100);
    DEBUG_EXPECT_GT(opt.size(), len_after_fg);
}

// ============================================================
// 13. Raw nullptr does not crash
// ============================================================
DEBUG_TEST(ansi_optimizer, raw_nullptr_no_crash) {
    ansi_optimizer opt;
    opt.begin_frame();
    opt.append_text("abc", 3);
    std::size_t len = opt.size();

    // Should be no-op
    opt.append_raw(static_cast<const char*>(nullptr));
    DEBUG_EXPECT_EQ(opt.size(), len);
}

// ============================================================
// 14. append_text does not affect cache
// ============================================================
DEBUG_TEST(ansi_optimizer, text_does_not_affect_cache) {
    ansi_optimizer opt;
    opt.begin_frame();

    opt.append_cursor_move(1, 1);
    std::size_t len_after_cursor = opt.size();

    // Plain text — cache should remain valid
    opt.append_text("some text", 9);

    // Cursor at same position — should still be skipped
    opt.append_cursor_move(1, 1);
    DEBUG_EXPECT_EQ(opt.size(), len_after_cursor + 9);  // only text added
}

// ============================================================
// 15. Finish returns buffer
// ============================================================
DEBUG_TEST(ansi_optimizer, finish_returns_buffer) {
    ansi_optimizer opt;
    opt.begin_frame();
    opt.append_text("Hello", 5);

    const std::string& result = opt.finish();
    DEBUG_EXPECT_EQ(result, std::string("Hello"));
}

// ============================================================
// 16. make_cursor_move helper
// ============================================================
DEBUG_TEST(ansi_optimizer, make_cursor_move_helper) {
    std::string seq = ansi_optimizer::make_cursor_move(12, 34);
    DEBUG_EXPECT_EQ(seq, std::string("\033[12;34H"));
}

// ============================================================
// 17. make_fg_color helper
// ============================================================
DEBUG_TEST(ansi_optimizer, make_fg_color_helper) {
    std::string seq = ansi_optimizer::make_fg_color(255, 128, 0);
    DEBUG_EXPECT_EQ(seq, std::string("\033[38;2;255;128;0m"));
}

// ============================================================
// 18. make_bg_color helper
// ============================================================
DEBUG_TEST(ansi_optimizer, make_bg_color_helper) {
    std::string seq = ansi_optimizer::make_bg_color(10, 20, 30);
    DEBUG_EXPECT_EQ(seq, std::string("\033[48;2;10;20;30m"));
}

// ============================================================
// 19. make_style helper — bold only
// ============================================================
DEBUG_TEST(ansi_optimizer, make_style_bold) {
    std::string seq = ansi_optimizer::make_style(0x01);
    DEBUG_EXPECT_EQ(seq, std::string("\033[0;1m"));
}

// ============================================================
// 20. make_style helper — multiple flags
// ============================================================
DEBUG_TEST(ansi_optimizer, make_style_multi_flags) {
    // bold (1) + italic (4) = 0x05
    std::string seq = ansi_optimizer::make_style(0x05);
    DEBUG_EXPECT_EQ(seq, std::string("\033[0;1;3m"));
}

// ============================================================
// 21. make_style helper — no flags (reset only)
// ============================================================
DEBUG_TEST(ansi_optimizer, make_style_no_flags) {
    std::string seq = ansi_optimizer::make_style(0x00);
    DEBUG_EXPECT_EQ(seq, std::string("\033[0m"));
}

// ============================================================
// 22. begin_frame resets cache (emits again after reset)
// ============================================================
DEBUG_TEST(ansi_optimizer, begin_frame_resets_cache) {
    ansi_optimizer opt;
    opt.begin_frame();

    opt.append_fg_color(255, 0, 0);
    std::size_t len_after_first = opt.size();

    // Same color skipped
    opt.append_fg_color(255, 0, 0);
    DEBUG_EXPECT_EQ(opt.size(), len_after_first);

    // begin_frame resets everything
    opt.begin_frame();
    DEBUG_EXPECT_TRUE(opt.buffer().empty());

    // Same color should emit again
    opt.append_fg_color(255, 0, 0);
    DEBUG_EXPECT_GT(opt.size(), 0u);
}

// ============================================================
// 23. Move construction
// ============================================================
DEBUG_TEST(ansi_optimizer, move_construct) {
    ansi_optimizer opt;
    opt.begin_frame();
    opt.append_text("test", 4);
    std::size_t orig_size = opt.size();

    ansi_optimizer moved(std::move(opt));
    DEBUG_EXPECT_EQ(moved.size(), orig_size);
}

// ============================================================
// 24. Complex frame — multiple state changes
// ============================================================
DEBUG_TEST(ansi_optimizer, complex_frame) {
    ansi_optimizer opt;
    opt.begin_frame();

    opt.append_cursor_move(1, 1);
    opt.append_fg_color(255, 255, 255);
    opt.append_bg_color(0, 0, 0);
    opt.append_style(0x01);  // bold
    opt.append_text("Hello", 5);
    opt.append_cursor_move(1, 6);
    opt.append_fg_color(100, 200, 50);
    opt.append_text("World", 5);

    std::string result = opt.finish();
    DEBUG_EXPECT_FALSE(result.empty());
    DEBUG_EXPECT_TRUE(result.find("Hello") != std::string::npos);
    DEBUG_EXPECT_TRUE(result.find("World") != std::string::npos);
}

// ============================================================
// main
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
