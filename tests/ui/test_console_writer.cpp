/**
 * @file test_console_writer.cpp
 * @brief Tests for cross-platform console_writer
 *
 * Covers: initialization, write_frame (buffer + string), empty frame, nullptr.
 */

#include <debug/test.hpp>
#include "UI/Terminal/console_writer.h"

#include <string>

using namespace ui::terminal;

// ============================================================
// 1. Initialization test
// ============================================================
DEBUG_TEST(console_writer, initialization) {
    console_writer writer;
    // In a normal console environment, the writer should be valid
    DEBUG_EXPECT_TRUE(writer.is_valid());
}

// ============================================================
// 2. WriteFrame test (string version)
// ============================================================
DEBUG_TEST(console_writer, write_frame_string) {
    console_writer writer;
    if (!writer.is_valid()) {
        // Skip if no console (e.g. CI redirected output)
        return;
    }

    std::string frame = "Hello, console_writer!";
    std::ptrdiff_t written = writer.write_frame(frame);
    DEBUG_EXPECT_EQ(written, static_cast<std::ptrdiff_t>(frame.size()));
}

// ============================================================
// 3. WriteFrame test (buffer version)
// ============================================================
DEBUG_TEST(console_writer, write_frame_buffer) {
    console_writer writer;
    if (!writer.is_valid()) {
        return;
    }

    const char data[] = "Buffer write test\n";
    std::size_t len = sizeof(data) - 1;  // exclude null terminator
    std::ptrdiff_t written = writer.write_frame(data, len);
    DEBUG_EXPECT_EQ(written, static_cast<std::ptrdiff_t>(len));
}

// ============================================================
// 4. Empty frame test (string)
// ============================================================
DEBUG_TEST(console_writer, empty_frame_string) {
    console_writer writer;
    std::ptrdiff_t written = writer.write_frame(std::string{});
    DEBUG_EXPECT_EQ(written, static_cast<std::ptrdiff_t>(-1));
}

// ============================================================
// 5. Empty frame test (zero-length buffer)
// ============================================================
DEBUG_TEST(console_writer, empty_frame_buffer) {
    console_writer writer;
    const char data[] = "x";
    std::ptrdiff_t written = writer.write_frame(data, 0);
    DEBUG_EXPECT_EQ(written, static_cast<std::ptrdiff_t>(-1));
}

// ============================================================
// 6. Nullptr test
// ============================================================
DEBUG_TEST(console_writer, nullptr_data) {
    console_writer writer;
    std::ptrdiff_t written = writer.write_frame(nullptr, 10);
    DEBUG_EXPECT_EQ(written, static_cast<std::ptrdiff_t>(-1));
}

// ============================================================
// 7. Move construction test
// ============================================================
DEBUG_TEST(console_writer, move_construct) {
    console_writer writer;
    DEBUG_EXPECT_TRUE(writer.is_valid());

    console_writer moved(std::move(writer));
    DEBUG_EXPECT_TRUE(moved.is_valid());
    DEBUG_EXPECT_FALSE(writer.is_valid());
}

// ============================================================
// 8. Move assignment test
// ============================================================
DEBUG_TEST(console_writer, move_assign) {
    console_writer writer;
    DEBUG_EXPECT_TRUE(writer.is_valid());

    console_writer other;
    other = std::move(writer);
    DEBUG_EXPECT_TRUE(other.is_valid());
    DEBUG_EXPECT_FALSE(writer.is_valid());
}

// ============================================================
// 9. Large frame write test
// ============================================================
DEBUG_TEST(console_writer, large_frame) {
    console_writer writer;
    if (!writer.is_valid()) {
        return;
    }

    // Build a 4096-byte frame (typical terminal buffer size)
    std::string frame(4096, 'A');
    std::ptrdiff_t written = writer.write_frame(frame);
    DEBUG_EXPECT_EQ(written, static_cast<std::ptrdiff_t>(4096));
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
