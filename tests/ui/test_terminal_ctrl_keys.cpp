/**
 * @file test_terminal_ctrl_keys.cpp
 * @brief 终端 Ctrl 组合键码翻译测试
 *
 * 覆盖：
 *   1. Windows 路径：Ctrl 状态位 + 控制字节或字母翻译为 kCtrlKeyBase | 控制字节
 *   2. 键码不冲突：与 0x0100-0x0108 特殊键、ASCII 键码、KEY_NONE、0 均不重叠
 *   3. 无 Ctrl 状态时既有键码语义回归（ASCII、回车/退格/Tab、9 个扫描码）
 *   4. POSIX 路径：translate_posix_byte 对 0x01-0x1A 控制字节的翻译与平台差异
 *   5. 翻译链 translate_record 端到端产出 Ctrl 键码
 *   6. 文本输入控件不把 Ctrl 键码当字符插入（未知键返回 false）
 * 非交互式测试：直接构造参数与输入记录，不依赖真实按键。
 */

#include <debug/test.hpp>
#include "../../include/UI/Terminal/terminal_ui.h"
#include "../../include/UI/Terminal/control/text_input.h"
#include "../../include/UI/Terminal/control/widgets.h"

using namespace ui::terminal;

namespace {

// 既有 9 个特殊键扫描码及其键码（回归基线）
const WORD k_scan_codes[9] = {72, 80, 75, 77, 83, 71, 79, 73, 81};
const int k_scan_keys[9] = {0x0100, 0x0101, 0x0102, 0x0103, 0x0104,
                            0x0105, 0x0106, 0x0107, 0x0108};

// 构造按键 INPUT_RECORD（uChar 为联合体，写入 UnicodeChar 即同时决定 AsciiChar 低字节）
INPUT_RECORD make_key_record(char32_t unicode_char, WORD scan_code,
                             DWORD control_state, BOOL key_down = TRUE) {
    INPUT_RECORD rec{};
    rec.EventType = KEY_EVENT;
    KEY_EVENT_RECORD& ke = rec.Event.KeyEvent;
    ke.bKeyDown = key_down;
    ke.wRepeatCount = 1;
    ke.wVirtualScanCode = scan_code;
    ke.uChar.UnicodeChar = static_cast<WCHAR>(unicode_char);
    ke.dwControlKeyState = control_state;
    return rec;
}

// 经完整翻译链把一条按键记录翻译为输入事件
input_event translate(char32_t unicode_char, WORD scan_code = 0,
                      DWORD control_state = 0) {
    return terminal_ui_manager::translate_record(
        make_key_record(unicode_char, scan_code, control_state));
}

// 字母序号 1..26 对应的控制字节（A=1 ... Z=26）
int letter_byte(int index) { return index; }

}  // namespace

// ============================================================
// 1. Windows 路径：Ctrl 状态位 + 控制字节 / 字母
// ============================================================
DEBUG_TEST(terminal_ctrl_keys, windows_ctrl_letters) {
    for (int i = 1; i <= 26; ++i) {
        const char lower = static_cast<char>('a' + i - 1);
        const char upper = static_cast<char>('A' + i - 1);
        const int expected = terminal_ui_manager::kCtrlKeyBase | letter_byte(i);
        // 控制字节形式（Windows 控制台常规形态）
        DEBUG_EXPECT_EQ(expected,
                        terminal_ui_manager::translate_key(
                            static_cast<WCHAR>(letter_byte(i)), 0,
                            LEFT_CTRL_PRESSED));
        // 字母形式（Ctrl+Shift 或部分终端形态），左右 Ctrl 均识别
        DEBUG_EXPECT_EQ(expected,
                        terminal_ui_manager::translate_key(
                            static_cast<WCHAR>(lower), 0, RIGHT_CTRL_PRESSED));
        DEBUG_EXPECT_EQ(expected,
                        terminal_ui_manager::translate_key(
                            static_cast<WCHAR>(upper), 0, LEFT_CTRL_PRESSED));
        // ctrl_key 辅助函数与翻译层同口径
        DEBUG_EXPECT_EQ(expected, terminal_ui_manager::ctrl_key(lower));
        DEBUG_EXPECT_EQ(expected, terminal_ui_manager::ctrl_key(upper));
    }
    // Ctrl+V 即粘贴键码，编码口径统一
    DEBUG_EXPECT_EQ(terminal_ui_manager::kPasteKey,
                    terminal_ui_manager::ctrl_key('v'));
    DEBUG_EXPECT_EQ(terminal_ui_manager::kPasteKey,
                    terminal_ui_manager::kCtrlKeyBase | 0x16);
    // 非字母不产出 Ctrl 键码
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::ctrl_key('1'));
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::ctrl_key(' '));
}

// ============================================================
// 2. 键码不冲突：特殊键页、ASCII 键码、KEY_NONE、0
// ============================================================
DEBUG_TEST(terminal_ctrl_keys, codes_do_not_collide) {
    int ctrl_codes[26];
    for (int i = 1; i <= 26; ++i)
        ctrl_codes[i - 1] = terminal_ui_manager::kCtrlKeyBase | letter_byte(i);

    for (int i = 0; i < 26; ++i) {
        const int code = ctrl_codes[i];
        DEBUG_EXPECT_NE(terminal_ui_manager::KEY_NONE, code);
        DEBUG_EXPECT_NE(0, code);
        // ASCII 键码域（回车 13、退格 8、Tab 9、换行 10、ESC 27、可打印 32-126）
        DEBUG_EXPECT_TRUE(code < 8 || code > 13);
        DEBUG_EXPECT_TRUE(code != 27);
        DEBUG_EXPECT_TRUE(code < 32 || code > 126);
        // 特殊键页 0x0100-0x0108
        for (int s = 0; s < 9; ++s) DEBUG_EXPECT_NE(k_scan_keys[s], code);
        // 两两不重复
        for (int j = i + 1; j < 26; ++j) DEBUG_EXPECT_NE(code, ctrl_codes[j]);
    }
    // 键码页起点高于既有特殊键页，不与 0x0100-0x0108 交叠
    DEBUG_EXPECT_TRUE(terminal_ui_manager::kCtrlKeyBase > 0x0108);
}

// ============================================================
// 3. 既有键码语义回归（无 Ctrl 状态 + 扫描码 + ASCII）
// ============================================================
DEBUG_TEST(terminal_ctrl_keys, legacy_keycodes_regression) {
    // 无 Ctrl 状态时控制字符仍归 0（不误判为 Ctrl 组合键）
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::translate_key(L'\x01', 0, 0));
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::translate_key(L'\x03', 0, 0));
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::translate_key(L'\x16', 0, 0));
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::translate_key(0, 0, 0));
    // 回车 / 退格 / Tab / 换行 / ESC 语义不变
    DEBUG_EXPECT_EQ(13, terminal_ui_manager::translate_key(L'\r', 0, 0));
    DEBUG_EXPECT_EQ(8, terminal_ui_manager::translate_key(L'\b', 0, 0));
    DEBUG_EXPECT_EQ(9, terminal_ui_manager::translate_key(L'\t', 0, 0));
    DEBUG_EXPECT_EQ(10, terminal_ui_manager::translate_key(L'\n', 0, 0));
    DEBUG_EXPECT_EQ(27, terminal_ui_manager::translate_key(L'\x1b', 0, 0));
    // 可打印 ASCII 不变
    DEBUG_EXPECT_EQ(static_cast<int>('a'),
                    terminal_ui_manager::translate_key(L'a', 0, 0));
    DEBUG_EXPECT_EQ(static_cast<int>('Z'),
                    terminal_ui_manager::translate_key(L'Z', 0, 0));
    DEBUG_EXPECT_EQ(32, terminal_ui_manager::translate_key(L' ', 0, 0));
    // 9 个扫描码键码域不变，表外扫描码仍归 0
    for (int s = 0; s < 9; ++s)
        DEBUG_EXPECT_EQ(k_scan_keys[s],
                        terminal_ui_manager::translate_key(0, k_scan_codes[s], 0));
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::translate_key(0, 99, 0));
}

// ============================================================
// 4. POSIX 路径：控制字节翻译
// ============================================================
DEBUG_TEST(terminal_ctrl_keys, posix_ctrl_bytes) {
    for (int b = 1; b <= 26; ++b) {
        const int got = terminal_ui_manager::translate_posix_byte(b);
        if (b == 8 || b == 9 || b == 10 || b == 13) {
            // 已占用字节保留既有语义（POSIX 单字节无法与 Ctrl+H/I/J/M 区分）
            DEBUG_EXPECT_EQ(b, got);
        } else {
            DEBUG_EXPECT_EQ(terminal_ui_manager::kCtrlKeyBase | b, got);
        }
    }
    // Ctrl+V 走统一编码，即粘贴键码
    DEBUG_EXPECT_EQ(terminal_ui_manager::kPasteKey,
                    terminal_ui_manager::translate_posix_byte(22));
    // EOF / 无输入返回 KEY_NONE，NUL 与未定义控制字符返回 0
    DEBUG_EXPECT_EQ(terminal_ui_manager::KEY_NONE,
                    terminal_ui_manager::translate_posix_byte(-1));
    DEBUG_EXPECT_EQ(terminal_ui_manager::KEY_NONE,
                    terminal_ui_manager::translate_posix_byte(-5));
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::translate_posix_byte(0));
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::translate_posix_byte(28));
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::translate_posix_byte(31));
    // ESC、可打印字符、DEL 原样放行
    DEBUG_EXPECT_EQ(27, terminal_ui_manager::translate_posix_byte(27));
    DEBUG_EXPECT_EQ(32, terminal_ui_manager::translate_posix_byte(32));
    DEBUG_EXPECT_EQ(static_cast<int>('A'),
                    terminal_ui_manager::translate_posix_byte(65));
    DEBUG_EXPECT_EQ(127, terminal_ui_manager::translate_posix_byte(127));
    // UTF-8 原始字节（0x80-0xBF 连续字节）原样放行，不被误判为 Ctrl 键码
    for (int b = 128; b <= 191; ++b)
        DEBUG_EXPECT_EQ(b, terminal_ui_manager::translate_posix_byte(b));
}

// ============================================================
// 5. 两平台口径：可区分字母一致，H/I/J/M 为文档化的平台差异
// ============================================================
DEBUG_TEST(terminal_ctrl_keys, posix_windows_consistency) {
    const int merged[4] = {8, 9, 10, 13};  // Ctrl+H/I/J/M
    for (int b = 1; b <= 26; ++b) {
        const int windows_code = terminal_ui_manager::translate_key(
            static_cast<WCHAR>(b), 0, LEFT_CTRL_PRESSED);
        const int posix_code = terminal_ui_manager::translate_posix_byte(b);
        bool is_merged = false;
        for (int m = 0; m < 4; ++m) is_merged = is_merged || (b == merged[m]);
        if (is_merged) {
            // Windows 可区分，产出 Ctrl 键码；POSIX 单字节不可区分，保留既有键码
            DEBUG_EXPECT_EQ(terminal_ui_manager::kCtrlKeyBase | b, windows_code);
            DEBUG_EXPECT_EQ(b, posix_code);
        } else {
            DEBUG_EXPECT_EQ(windows_code, posix_code);
        }
    }
}

// ============================================================
// 6. 翻译链端到端：INPUT_RECORD -> input_event
// ============================================================
DEBUG_TEST(terminal_ctrl_keys, translate_record_ctrl_combo) {
    // 控制字节形态 Ctrl+C
    input_event ev = translate(0x03, 0, LEFT_CTRL_PRESSED);
    DEBUG_EXPECT_EQ(static_cast<int>(input_event::kind::key),
                    static_cast<int>(ev.type));
    DEBUG_EXPECT_EQ(terminal_ui_manager::ctrl_key('c'), ev.key);
    // 字母形态 Ctrl+A（右 Ctrl）
    ev = translate(L'A', 0, RIGHT_CTRL_PRESSED);
    DEBUG_EXPECT_EQ(terminal_ui_manager::ctrl_key('a'), ev.key);
    // Ctrl+V 即粘贴键码，文本输入框消费
    ev = translate(0x16, 0, LEFT_CTRL_PRESSED);
    DEBUG_EXPECT_EQ(terminal_ui_manager::kPasteKey, ev.key);
    // 无 Ctrl 状态的 0x16 仍归 0（不误触发粘贴）
    ev = translate(0x16, 0, 0);
    DEBUG_EXPECT_EQ(0, ev.key);
    // 按键释放被忽略
    input_event up = terminal_ui_manager::translate_record(
        make_key_record(0x03, 0, LEFT_CTRL_PRESSED, FALSE));
    DEBUG_EXPECT_EQ(static_cast<int>(input_event::kind::none),
                    static_cast<int>(up.type));
}

// ============================================================
// 7. 文本输入控件：Ctrl 键码不被当字符插入，未知键返回 false
// ============================================================
DEBUG_TEST(terminal_ctrl_keys, text_inputs_ignore_ctrl_combos) {
    // 单行输入框（control/text_input.h）
    text_input ti(rect{0, 0, 20, 3});
    DEBUG_EXPECT_FALSE(ti.handle_key(terminal_ui_manager::ctrl_key('a')));
    DEBUG_EXPECT_EQ(std::string(), ti.get_text());
    DEBUG_EXPECT_FALSE(ti.handle_key(terminal_ui_manager::ctrl_key('z')));
    DEBUG_EXPECT_EQ(std::string(), ti.get_text());
    // 普通字符插入不受影响
    DEBUG_EXPECT_FALSE(ti.handle_key(static_cast<int>('x')));
    DEBUG_EXPECT_EQ(std::string("x"), ti.get_text());

    // 文本框控件（control/widgets.h 的 terminal_text_input）
    terminal_text_input box(rect{0, 0, 20, 3});
    box.set_value("ab");
    DEBUG_EXPECT_FALSE(box.handle_key(terminal_ui_manager::ctrl_key('q')));
    DEBUG_EXPECT_EQ(std::string("ab"), box.value());
    DEBUG_EXPECT_TRUE(box.handle_key(static_cast<int>('c')));
    DEBUG_EXPECT_EQ(std::string("abc"), box.value());
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
