/**
 * @file test_terminal_mouse.cpp
 * @brief 终端 VT 鼠标跟踪与鼠标报文解码测试（debug::test 框架）
 *
 * 覆盖：
 *   1. 鼠标语义码页（kMouseKeyBase 0x0300-0x03FF）与 Ctrl 键码页 0x0200-0x021F、
 *      特殊键页 0x0100-0x0108、kPasteKey(0x0216) 全部不重叠，非文本键判定覆盖两页
 *   2. 鼠标折键 mouse_key：滚轮折成上滚 / 下滚键码，点击与移动不折键
 *   3. VT 鼠标跟踪模式开关：开启 / 恢复序列、幂等、状态可读
 *   4. SGR 1006 扩展报文解码：按下 / 释放 / 移动 / 拖动 / 滚轮 / 按钮映射 / 坐标 1 基转 0 基
 *   5. 基础 1000/1002 报文解码：码值 + 32 编码、不完整前缀与非法前缀
 *   6. 按键序列组装（VT 输入已启用的宿主按按键送达报文）
 *   7. 文本输入控件不把鼠标折键当字符插入（Ctrl 键码页排除口径不被破坏）
 * 非交互式测试：只喂字节与键码，不读真实输入、不动真实终端模式。
 */

#include <debug/test.hpp>
#include "../../include/UI/Terminal/terminal_ui.h"
#include "../../include/UI/Terminal/control/text_input.h"
#include "../../include/UI/Terminal/control/widgets.h"

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace ui::terminal;

namespace {

// SGR 报文拼装（坐标 1 基）
std::string sgr(int button, int x, int y, char terminator = 'M') {
    return "\x1b[<" + std::to_string(button) + ";" + std::to_string(x) + ";" +
           std::to_string(y) + terminator;
}

// 基础报文拼装（各字节为码值 + 32）
std::string basic(int button, int x, int y) {
    std::string bytes;
    bytes += '\x1b';
    bytes += '[';
    bytes += 'M';
    bytes += static_cast<char>(32 + button);
    bytes += static_cast<char>(32 + x);
    bytes += static_cast<char>(32 + y);
    return bytes;
}

// 解码一条完整报文，返回消费字节数（事件经 out 返回）
int decode(const std::string& bytes, input_event& out) {
    return terminal_ui_manager::decode_vt_event(bytes, out);
}

}  // namespace

// ============================================================
// 1. 鼠标语义码页选址与非文本键判定
// ============================================================
DEBUG_TEST(terminal_mouse, mouse_key_page_disjoint) {
    DEBUG_EXPECT_EQ(0x0300, terminal_ui_manager::kMouseKeyBase);
    // 与 Ctrl 键码页（0x0200-0x021F）整页错开
    DEBUG_EXPECT_TRUE(terminal_ui_manager::kMouseKeyBase >=
                      terminal_ui_manager::kCtrlKeyBase + 0x20);
    DEBUG_EXPECT_TRUE(terminal_ui_manager::is_ctrl_key(terminal_ui_manager::kPasteKey));
    DEBUG_EXPECT_FALSE(terminal_ui_manager::is_mouse_key(terminal_ui_manager::kPasteKey));
    // 折键码落在鼠标页内
    DEBUG_EXPECT_TRUE(terminal_ui_manager::is_mouse_key(
        terminal_ui_manager::kMouseWheelUpKey));
    DEBUG_EXPECT_TRUE(terminal_ui_manager::is_mouse_key(
        terminal_ui_manager::kMouseWheelDownKey));
    DEBUG_EXPECT_TRUE(terminal_ui_manager::kMouseWheelUpKey !=
                      terminal_ui_manager::kMouseWheelDownKey);
    // 特殊键页与可打印字符不在鼠标页
    DEBUG_EXPECT_FALSE(terminal_ui_manager::is_mouse_key(0x0100));
    DEBUG_EXPECT_FALSE(terminal_ui_manager::is_mouse_key(static_cast<int>('A')));
    // 非文本键判定覆盖两页，普通字符与特殊键不受影响
    DEBUG_EXPECT_TRUE(terminal_ui_manager::is_non_text_key(
        terminal_ui_manager::kCtrlKeyBase | 0x01));
    DEBUG_EXPECT_TRUE(
        terminal_ui_manager::is_non_text_key(terminal_ui_manager::kMouseWheelUpKey));
    DEBUG_EXPECT_TRUE(terminal_ui_manager::is_non_text_key(0x03FF));
    DEBUG_EXPECT_FALSE(terminal_ui_manager::is_non_text_key(static_cast<int>('a')));
    DEBUG_EXPECT_FALSE(terminal_ui_manager::is_non_text_key(0x0100));
    DEBUG_EXPECT_FALSE(terminal_ui_manager::is_non_text_key(3));
}

// ============================================================
// 2. 鼠标折键 mouse_key
// ============================================================
DEBUG_TEST(terminal_mouse, mouse_key_folding) {
    terminal_mouse_event mouse;
    mouse.type = terminal_mouse_event::kind::wheel;
    mouse.wheel_delta = 120;
    DEBUG_EXPECT_EQ(terminal_ui_manager::kMouseWheelUpKey,
                    terminal_ui_manager::mouse_key(mouse));
    mouse.wheel_delta = -120;
    DEBUG_EXPECT_EQ(terminal_ui_manager::kMouseWheelDownKey,
                    terminal_ui_manager::mouse_key(mouse));
    mouse.wheel_delta = 0;  // 零值按上滚处理
    DEBUG_EXPECT_EQ(terminal_ui_manager::kMouseWheelUpKey,
                    terminal_ui_manager::mouse_key(mouse));
    mouse.type = terminal_mouse_event::kind::press;
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::mouse_key(mouse));
    mouse.type = terminal_mouse_event::kind::move;
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::mouse_key(mouse));
    mouse.type = terminal_mouse_event::kind::double_click;
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::mouse_key(mouse));
}

// ============================================================
// 3. VT 鼠标跟踪模式开关与恢复
// ============================================================
DEBUG_TEST(terminal_mouse, vt_tracking_mode_toggle) {
    terminal_ui_manager& ui = terminal_ui_manager::instance();
    std::string captured;

    // 初始关闭时关闭不输出
    {
        std::stringstream stream;
        std::streambuf* old = std::cout.rdbuf(stream.rdbuf());
        ui.disable_mouse_tracking();
        std::cout.rdbuf(old);
        captured = stream.str();
    }
    DEBUG_EXPECT_FALSE(ui.is_mouse_tracking_enabled());
    DEBUG_EXPECT_TRUE(captured.empty());

    // 开启：写 1000 + 1002 + 1006 组合，状态置位
    {
        std::stringstream stream;
        std::streambuf* old = std::cout.rdbuf(stream.rdbuf());
        const bool opened = ui.enable_mouse_tracking();
        std::cout.rdbuf(old);
        captured = stream.str();
        DEBUG_EXPECT_TRUE(opened);
    }
    DEBUG_EXPECT_TRUE(ui.is_mouse_tracking_enabled());
    DEBUG_EXPECT_EQ(std::string(terminal_ui_manager::kVtMouseEnableSeq), captured);
    DEBUG_EXPECT_TRUE(captured.find("?1000h") != std::string::npos);
    DEBUG_EXPECT_TRUE(captured.find("?1002h") != std::string::npos);
    DEBUG_EXPECT_TRUE(captured.find("?1006h") != std::string::npos);

    // 幂等：重复开启不再输出
    {
        std::stringstream stream;
        std::streambuf* old = std::cout.rdbuf(stream.rdbuf());
        const bool opened = ui.enable_mouse_tracking();
        std::cout.rdbuf(old);
        captured = stream.str();
        DEBUG_EXPECT_FALSE(opened);
    }
    DEBUG_EXPECT_TRUE(captured.empty());

    // 关闭：按逆序恢复 1006 -> 1002 -> 1000，状态复位
    {
        std::stringstream stream;
        std::streambuf* old = std::cout.rdbuf(stream.rdbuf());
        const bool closed = ui.disable_mouse_tracking();
        std::cout.rdbuf(old);
        captured = stream.str();
        DEBUG_EXPECT_TRUE(closed);
    }
    DEBUG_EXPECT_FALSE(ui.is_mouse_tracking_enabled());
    DEBUG_EXPECT_EQ(std::string(terminal_ui_manager::kVtMouseDisableSeq), captured);
    DEBUG_EXPECT_TRUE(captured.find("?1006l") != std::string::npos);
    DEBUG_EXPECT_TRUE(captured.find("?1002l") != std::string::npos);
    DEBUG_EXPECT_TRUE(captured.find("?1000l") != std::string::npos);
    DEBUG_EXPECT_TRUE(captured.find("?1000h") == std::string::npos);

    // 再次关闭不输出
    {
        std::stringstream stream;
        std::streambuf* old = std::cout.rdbuf(stream.rdbuf());
        const bool closed = ui.disable_mouse_tracking();
        std::cout.rdbuf(old);
        captured = stream.str();
        DEBUG_EXPECT_FALSE(closed);
    }
    DEBUG_EXPECT_TRUE(captured.empty());
}

// ============================================================
// 4. SGR 1006 扩展报文解码
// ============================================================
DEBUG_TEST(terminal_mouse, decode_vt_sgr_reports) {
    input_event out;

    // 左键按下，坐标 1 基转 0 基
    const std::string press = sgr(0, 10, 5);
    DEBUG_EXPECT_EQ(static_cast<int>(press.size()),
                    decode(press, out));
    DEBUG_EXPECT_EQ(static_cast<int>(input_event::kind::mouse),
                    static_cast<int>(out.type));
    DEBUG_EXPECT_EQ(static_cast<int>(terminal_mouse_event::kind::press),
                    static_cast<int>(out.mouse.type));
    DEBUG_EXPECT_EQ(1, static_cast<int>(out.mouse.button));
    DEBUG_EXPECT_EQ(9, out.mouse.x);
    DEBUG_EXPECT_EQ(4, out.mouse.y);

    // 第一格坐标
    const std::string origin = sgr(0, 1, 1);
    DEBUG_EXPECT_EQ(static_cast<int>(origin.size()), decode(origin, out));
    DEBUG_EXPECT_EQ(0, out.mouse.x);
    DEBUG_EXPECT_EQ(0, out.mouse.y);

    // 释放（小写 m）：消费字节但事件对 UI 无意义
    const std::string release = sgr(0, 3, 3, 'm');
    DEBUG_EXPECT_EQ(static_cast<int>(release.size()), decode(release, out));
    DEBUG_EXPECT_EQ(static_cast<int>(input_event::kind::none),
                    static_cast<int>(out.type));

    // 右键与中键按钮映射
    DEBUG_EXPECT_EQ(static_cast<int>(release.size()), decode(sgr(2, 3, 3), out));
    DEBUG_EXPECT_EQ(static_cast<int>(input_event::kind::mouse),
                    static_cast<int>(out.type));
    DEBUG_EXPECT_EQ(2, static_cast<int>(out.mouse.button));
    DEBUG_EXPECT_EQ(static_cast<int>(release.size()), decode(sgr(1, 3, 3), out));
    DEBUG_EXPECT_EQ(4, static_cast<int>(out.mouse.button));

    // 移动（位 32）：1002 只在按住按钮时上报，按钮码 0 解释为左键拖动
    const std::string motion = sgr(32, 4, 4);
    DEBUG_EXPECT_EQ(static_cast<int>(motion.size()), decode(motion, out));
    DEBUG_EXPECT_EQ(static_cast<int>(terminal_mouse_event::kind::move),
                    static_cast<int>(out.mouse.type));
    DEBUG_EXPECT_EQ(1, static_cast<int>(out.mouse.button));
    DEBUG_EXPECT_EQ(3, out.mouse.x);
    DEBUG_EXPECT_EQ(3, out.mouse.y);

    // 报文不完整：缺终止符
    const std::string partial = sgr(0, 10, 5);
    DEBUG_EXPECT_EQ(0, decode(partial.substr(0, partial.size() - 1), out));
    // 只有 ESC [ 前缀：无法判定，等更多字节
    DEBUG_EXPECT_EQ(0, decode(std::string("\x1b["), out));
}

// ============================================================
// 5. SGR 滚轮与基础 1000/1002 报文解码
// ============================================================
DEBUG_TEST(terminal_mouse, decode_vt_wheel_and_basic) {
    input_event out;

    // 滚轮：64 上滚、65 下滚，滚量与 Windows 通路同为正负 120
    const std::string wheel_up = sgr(64, 7, 2);
    DEBUG_EXPECT_EQ(static_cast<int>(wheel_up.size()), decode(wheel_up, out));
    DEBUG_EXPECT_EQ(static_cast<int>(terminal_mouse_event::kind::wheel),
                    static_cast<int>(out.mouse.type));
    DEBUG_EXPECT_TRUE(out.mouse.wheel_delta > 0);
    DEBUG_EXPECT_EQ(6, out.mouse.x);
    DEBUG_EXPECT_EQ(1, out.mouse.y);
    const std::string wheel_down = sgr(65, 7, 2);
    DEBUG_EXPECT_EQ(static_cast<int>(wheel_down.size()), decode(wheel_down, out));
    DEBUG_EXPECT_TRUE(out.mouse.wheel_delta < 0);

    // 基础报文：按钮 0（左）按下于 (1, 1)
    const std::string basic_press = basic(0, 1, 1);
    DEBUG_EXPECT_EQ(6, decode(basic_press, out));
    DEBUG_EXPECT_EQ(static_cast<int>(input_event::kind::mouse),
                    static_cast<int>(out.type));
    DEBUG_EXPECT_EQ(static_cast<int>(terminal_mouse_event::kind::press),
                    static_cast<int>(out.mouse.type));
    DEBUG_EXPECT_EQ(1, static_cast<int>(out.mouse.button));
    DEBUG_EXPECT_EQ(0, out.mouse.x);
    DEBUG_EXPECT_EQ(0, out.mouse.y);

    // 基础报文滚轮（按钮码 64）
    DEBUG_EXPECT_EQ(6, decode(basic(64, 3, 4), out));
    DEBUG_EXPECT_EQ(static_cast<int>(terminal_mouse_event::kind::wheel),
                    static_cast<int>(out.mouse.type));
    DEBUG_EXPECT_TRUE(out.mouse.wheel_delta > 0);

    // 基础报文释放（按钮码 3）：消费但事件无意义
    DEBUG_EXPECT_EQ(6, decode(basic(3, 3, 3), out));
    DEBUG_EXPECT_EQ(static_cast<int>(input_event::kind::none),
                    static_cast<int>(out.type));

    // 不完整基础报文（缺 1 字节）
    std::string incomplete = basic(0, 1, 1);
    incomplete.pop_back();
    DEBUG_EXPECT_EQ(0, decode(incomplete, out));

    // 非鼠标前缀：普通可打印字节、裸 ESC、方向键序列一律 -1
    DEBUG_EXPECT_EQ(-1, decode(std::string("abc"), out));
    DEBUG_EXPECT_EQ(-1, decode(std::string("\x1b"), out));
    DEBUG_EXPECT_EQ(-1, decode(std::string("\x1b[A"), out));
    DEBUG_EXPECT_EQ(-1, decode(std::string("\x1b[200~"), out));
}

// ============================================================
// 6. 按键序列组装（VT 输入通路）
// ============================================================
DEBUG_TEST(terminal_mouse, decode_vt_key_codes) {
    input_event out;
    // 完整 SGR 报文按按键送达：ESC [ < 0 ; 10 ; 5 M
    const std::vector<int> codes = {27, '[', '<', '0', ';', '1', '0', ';', '5', 'M'};
    DEBUG_EXPECT_EQ(static_cast<int>(codes.size()),
                    terminal_ui_manager::decode_vt_key_codes(codes, out));
    DEBUG_EXPECT_EQ(static_cast<int>(input_event::kind::mouse),
                    static_cast<int>(out.type));
    DEBUG_EXPECT_EQ(9, out.mouse.x);
    DEBUG_EXPECT_EQ(4, out.mouse.y);

    // 不完整：只有 ESC [ < 0
    const std::vector<int> partial = {27, '[', '<', '0'};
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::decode_vt_key_codes(partial, out));

    // 方向键序列不是鼠标报文
    const std::vector<int> arrow = {27, '[', 'A'};
    DEBUG_EXPECT_EQ(-1, terminal_ui_manager::decode_vt_key_codes(arrow, out));
    // 超出单字节的键码（方向键键码）直接判非鼠标
    const std::vector<int> wide = {27, 0x0100};
    DEBUG_EXPECT_EQ(-1, terminal_ui_manager::decode_vt_key_codes(wide, out));
}

// ============================================================
// 7. 文本输入控件不把鼠标折键当字符插入
// ============================================================
DEBUG_TEST(terminal_mouse, text_inputs_ignore_mouse_keys) {
    // 单行输入框（control/text_input.h）
    text_input ti(rect{0, 0, 20, 3});
    DEBUG_EXPECT_FALSE(
        ti.handle_key(terminal_ui_manager::kMouseWheelUpKey));
    DEBUG_EXPECT_EQ(std::string(), ti.get_text());
    DEBUG_EXPECT_FALSE(
        ti.handle_key(terminal_ui_manager::kMouseWheelDownKey));
    DEBUG_EXPECT_EQ(std::string(), ti.get_text());
    DEBUG_EXPECT_FALSE(ti.handle_key(terminal_ui_manager::kMouseKeyBase + 0x7F));
    DEBUG_EXPECT_EQ(std::string(), ti.get_text());
    // 普通字符插入不受影响
    DEBUG_EXPECT_FALSE(ti.handle_key(static_cast<int>('x')));
    DEBUG_EXPECT_EQ(std::string("x"), ti.get_text());

    // 文本框控件（control/widgets.h 的 terminal_text_input）
    terminal_text_input box(rect{0, 0, 20, 3});
    box.set_value("ab");
    DEBUG_EXPECT_FALSE(
        box.handle_key(terminal_ui_manager::kMouseWheelUpKey));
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
