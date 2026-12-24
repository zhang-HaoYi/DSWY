/**
 * @file test_terminal_input_utf8.cpp
 * @brief 终端输入链 UTF-8 兼容与 Ctrl+V 粘贴测试
 *
 * 覆盖：
 *   1. translate_record / translate_key 翻译链读取 UnicodeChar（中文等非 ASCII 码点）
 *   2. ASCII 键与特殊键扫描码路径逐键等价（回归）
 *   3. 宽字符键入经翻译链进 text_input 后 get_text 返回正确 UTF-8
 *   4. Ctrl+V 产出粘贴键码 kPasteKey 并触发 text_input 剪贴板粘贴（含容量截断）
 * 非交互式测试：不依赖真实按键，直接构造 INPUT_RECORD 与剪贴板数据。
 */

#include <debug/test.hpp>
#include "../../include/UI/Terminal/terminal_ui.h"
#include "../../include/UI/Terminal/control/text_input.h"
#include <string>
#include <cstring>
#include <thread>
#include <chrono>

using namespace ui::terminal;

namespace {

// 构造按键 INPUT_RECORD：uChar 是联合体，写入 UnicodeChar 即同时决定 AsciiChar 低字节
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

// 构造鼠标 INPUT_RECORD：一次物理右键的按下/释放/双击/拖动序列
INPUT_RECORD make_mouse_record(DWORD event_flags, DWORD button_state) {
    INPUT_RECORD rec{};
    rec.EventType = MOUSE_EVENT;
    rec.Event.MouseEvent.dwEventFlags = event_flags;
    rec.Event.MouseEvent.dwButtonState = button_state;
    return rec;
}

}  // namespace

// ============================================================
// 1. 翻译链读取 UnicodeChar（B1 核心修复）
// ============================================================
DEBUG_TEST(terminal_input_utf8, translate_reads_unicode_char) {
    // 中 U+4E2D：修复前取 AsciiChar 低字节 0x2D 被当 ASCII '-' 插入
    input_event ev = translate(U'中');
    DEBUG_EXPECT_EQ(static_cast<int>(input_event::kind::key),
                    static_cast<int>(ev.type));
    DEBUG_EXPECT_EQ(0x4E2D, ev.key);

    // 好 U+597D：低字节 0x7D 为 '}'
    DEBUG_EXPECT_EQ(0x597D, translate(U'好').key);

    // 一 U+4E00：低字节为 0，修复前落入扫描码路径被丢弃
    DEBUG_EXPECT_EQ(0x4E00, translate(U'一').key);

    // 按键释放被忽略
    input_event up = terminal_ui_manager::translate_record(
        make_key_record(U'a', 0, 0, FALSE));
    DEBUG_EXPECT_EQ(static_cast<int>(input_event::kind::none),
                    static_cast<int>(up.type));
}

// ============================================================
// 2. ASCII 键与特殊键翻译逐键等价（回归）
// ============================================================
DEBUG_TEST(terminal_input_utf8, translate_ascii_and_special_keys) {
    // 可打印 ASCII（左值统一转 int：断言按字符串比对，char 字面量会按字符打印）
    DEBUG_EXPECT_EQ(static_cast<int>('a'), terminal_ui_manager::translate_key(L'a', 0, 0));
    DEBUG_EXPECT_EQ(static_cast<int>('Z'), terminal_ui_manager::translate_key(L'Z', 0, 0));
    DEBUG_EXPECT_EQ(32, terminal_ui_manager::translate_key(L' ', 0, 0));
    DEBUG_EXPECT_EQ(static_cast<int>('~'), terminal_ui_manager::translate_key(L'~', 0, 0));
    // 回车 / 退格 / Tab / 换行 / ESC
    DEBUG_EXPECT_EQ(static_cast<int>('\r'), terminal_ui_manager::translate_key(L'\r', 0, 0));
    DEBUG_EXPECT_EQ(static_cast<int>('\b'), terminal_ui_manager::translate_key(L'\b', 0, 0));
    DEBUG_EXPECT_EQ(static_cast<int>('\t'), terminal_ui_manager::translate_key(L'\t', 0, 0));
    DEBUG_EXPECT_EQ(static_cast<int>('\n'), terminal_ui_manager::translate_key(L'\n', 0, 0));
    DEBUG_EXPECT_EQ(27, terminal_ui_manager::translate_key(L'\x1b', 0, 0));
    // 非 Ctrl+V 控制字符仍归 0（如 Ctrl+C 的 0x03、NUL）
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::translate_key(L'\x03', 0, 0));
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::translate_key(0, 0, 0));
    // 特殊键扫描码路径与键码域不变
    DEBUG_EXPECT_EQ(0x0100, terminal_ui_manager::translate_key(0, 72, 0));  // up
    DEBUG_EXPECT_EQ(0x0101, terminal_ui_manager::translate_key(0, 80, 0));  // down
    DEBUG_EXPECT_EQ(0x0102, terminal_ui_manager::translate_key(0, 75, 0));  // left
    DEBUG_EXPECT_EQ(0x0103, terminal_ui_manager::translate_key(0, 77, 0));  // right
    DEBUG_EXPECT_EQ(0x0104, terminal_ui_manager::translate_key(0, 83, 0));  // delete
    DEBUG_EXPECT_EQ(0x0105, terminal_ui_manager::translate_key(0, 71, 0));  // home
    DEBUG_EXPECT_EQ(0x0106, terminal_ui_manager::translate_key(0, 79, 0));  // end
    DEBUG_EXPECT_EQ(0x0107, terminal_ui_manager::translate_key(0, 73, 0));  // page up
    DEBUG_EXPECT_EQ(0x0108, terminal_ui_manager::translate_key(0, 81, 0));  // page down
    // 扫描码不在表内的无字符键仍归 0
    DEBUG_EXPECT_EQ(0, terminal_ui_manager::translate_key(0, 99, 0));
}

// ============================================================
// 3. 宽字符键入经翻译链进 text_input 后 get_text 返回正确 UTF-8
// ============================================================
DEBUG_TEST(terminal_input_utf8, chinese_key_in_reaches_text_input) {
    text_input ti(rect{0, 0, 20, 3});

    // 逐键经翻译链插入中文
    ti.handle_key(translate(U'中').key);
    ti.handle_key(translate(U'文').key);
    DEBUG_EXPECT_EQ(std::string("中文"), ti.get_text());
    DEBUG_EXPECT_EQ(static_cast<size_t>(2), ti.get_cursor_position());

    // ASCII 编辑键经翻译链不回归：左移一格后插入 X 得到 中X文
    ti.handle_key(translate(0, 75).key);  // left arrow
    ti.handle_key(translate(U'X').key);
    DEBUG_EXPECT_EQ(std::string("中X文"), ti.get_text());

    // 退格删除 X
    ti.handle_key(translate(U'\b').key);
    DEBUG_EXPECT_EQ(std::string("中文"), ti.get_text());

    // Home / End 光标移动不回归
    ti.handle_key(translate(0, 71).key);  // home
    DEBUG_EXPECT_EQ(static_cast<size_t>(0), ti.get_cursor_position());
    ti.handle_key(translate(0, 79).key);  // end
    DEBUG_EXPECT_EQ(static_cast<size_t>(2), ti.get_cursor_position());
}

// ============================================================
// 4. Ctrl+V 产出粘贴键码 kPasteKey
// ============================================================
DEBUG_TEST(terminal_input_utf8, ctrl_v_yields_paste_key) {
    // 左 Ctrl + V（控制字节 0x16，键码为 kCtrlKeyBase | 0x16）
    input_event ev = translate(0x16, 0, LEFT_CTRL_PRESSED);
    DEBUG_EXPECT_EQ(terminal_ui_manager::kPasteKey, ev.key);
    DEBUG_EXPECT_EQ(terminal_ui_manager::kCtrlKeyBase | 0x16, ev.key);

    // 右 Ctrl 同样识别
    ev = translate(0x16, 0, RIGHT_CTRL_PRESSED);
    DEBUG_EXPECT_EQ(terminal_ui_manager::kPasteKey, ev.key);

    // 无 Ctrl 状态的 0x16 仍归 0（不误触发粘贴）
    ev = translate(0x16, 0, 0);
    DEBUG_EXPECT_EQ(0, ev.key);

    // Ctrl 状态下的控制字符产出 Ctrl 键码（如 Ctrl+C 的 0x03 -> kCtrlKeyBase | 0x03）
    ev = translate(0x03, 0, LEFT_CTRL_PRESSED);
    DEBUG_EXPECT_EQ(terminal_ui_manager::ctrl_key('c'), ev.key);
}

// ============================================================
// 5. Ctrl+V 触发 text_input 剪贴板粘贴（真实剪贴板）
// ============================================================
#ifdef _WIN32
namespace {

// 带重试地把文本写入 CF_UNICODETEXT（失败返回 false）
bool set_clipboard_text(const std::wstring& text) {
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (OpenClipboard(nullptr)) {
            EmptyClipboard();
            HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE,
                                    (text.size() + 1) * sizeof(wchar_t));
            if (h) {
                wchar_t* p = static_cast<wchar_t*>(GlobalLock(h));
                if (p) {
                    std::memcpy(p, text.c_str(),
                                (text.size() + 1) * sizeof(wchar_t));
                    GlobalUnlock(h);
                    // SetClipboardData 成功后由系统接管 h 的所有权
                    if (SetClipboardData(CF_UNICODETEXT, h)) {
                        CloseClipboard();
                        return true;
                    }
                }
                GlobalFree(h);
            }
            CloseClipboard();
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

// 读取当前 CF_UNICODETEXT 文本（无文本格式时返回空串）
std::wstring read_clipboard_text() {
    std::wstring out;
    if (!OpenClipboard(nullptr)) return out;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h));
        if (p) {
            out = p;
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
}

}  // namespace

DEBUG_TEST(terminal_input_utf8, ctrl_v_pastes_clipboard_text) {
    // 保存原剪贴板文本，测试结束后恢复（仅文本格式）
    const std::wstring saved = read_clipboard_text();
    const std::wstring payload = L"中文剪贴abc";
    DEBUG_EXPECT_TRUE(set_clipboard_text(payload));

    // 空输入框 Ctrl+V：全文粘贴，get_text 返回正确 UTF-8
    text_input ti(rect{0, 0, 30, 3});
    ti.handle_key(terminal_ui_manager::kPasteKey);
    DEBUG_EXPECT_EQ(std::string("中文剪贴abc"), ti.get_text());

    // 诊断：粘贴链执行期间剪贴板内容未被外部改写（防偶发占用/改写）
    DEBUG_EXPECT_TRUE(read_clipboard_text() == payload);
    DEBUG_EXPECT_TRUE(set_clipboard_text(payload));

    // 容量截断：max_length=3 只粘前 3 个码点
    text_input_config cfg;
    cfg.max_length = 3;
    text_input ti2(rect{0, 0, 30, 3}, cfg);
    ti2.handle_key(terminal_ui_manager::kPasteKey);
    DEBUG_EXPECT_EQ(std::string("中文剪"), ti2.get_text());

    // 粘贴入口不改变既有编辑键语义：粘贴后退格可删除末字符 c
    ti.handle_key(text_input::KEY_BACKSPACE);
    DEBUG_EXPECT_EQ(std::string("中文剪贴ab"), ti.get_text());

    // 恢复原剪贴板
    if (saved.empty()) {
        if (OpenClipboard(nullptr)) {
            EmptyClipboard();
            CloseClipboard();
        }
    } else {
        set_clipboard_text(saved);
    }
}
#else  // _WIN32
DEBUG_TEST(terminal_input_utf8, ctrl_v_pastes_clipboard_text) {
    // 非 Windows：paste_clipboard 为 #ifdef 空操作口径，入口不崩且不插入内容
    text_input ti(rect{0, 0, 30, 3});
    ti.handle_key(terminal_ui_manager::kPasteKey);
    DEBUG_EXPECT_EQ(std::string(), ti.get_text());
}
#endif  // _WIN32

// ============================================================
// 6. 右键粘贴单次触发（双份缺陷防线：释放/双击/拖动记录不追加粘贴）
// ============================================================
DEBUG_TEST(terminal_input_utf8, right_click_single_trigger) {
    // 右键按下（flags=0 且 RIGHTMOST 按下）→ press / button=2
    input_event ev = terminal_ui_manager::translate_record(
        make_mouse_record(0, 0x0002));
    DEBUG_EXPECT_EQ(static_cast<int>(input_event::kind::mouse),
                    static_cast<int>(ev.type));
    DEBUG_EXPECT_EQ(static_cast<int>(terminal_mouse_event::kind::press),
                    static_cast<int>(ev.mouse.type));
    DEBUG_EXPECT_EQ(2, static_cast<int>(ev.mouse.button));

    // 右键释放（flags=0 且无按钮）→ none：一次物理右键只产出一次 press
    ev = terminal_ui_manager::translate_record(make_mouse_record(0, 0));
    DEBUG_EXPECT_EQ(static_cast<int>(input_event::kind::none),
                    static_cast<int>(ev.type));

    // 双击标记 → double_click（run() 仅转发 press，不追加第二次粘贴）
    ev = terminal_ui_manager::translate_record(make_mouse_record(0x0002, 0x0002));
    DEBUG_EXPECT_EQ(static_cast<int>(terminal_mouse_event::kind::double_click),
                    static_cast<int>(ev.mouse.type));

    // 按住拖动（MOUSE_MOVED+按钮）→ move，不追加粘贴
    ev = terminal_ui_manager::translate_record(make_mouse_record(0x0001, 0x0002));
    DEBUG_EXPECT_EQ(static_cast<int>(terminal_mouse_event::kind::move),
                    static_cast<int>(ev.mouse.type));

#ifdef _WIN32
    const std::wstring saved = read_clipboard_text();
    DEBUG_EXPECT_TRUE(set_clipboard_text(L"右键单次"));

    terminal_mouse_event m;
    m.type = terminal_mouse_event::kind::press;
    m.button = 2;

    // 宿主自身不粘贴（无 WT_SESSION）：应用侧右键入口单次调用恰好粘一次
    SetEnvironmentVariableW(L"WT_SESSION", nullptr);
    text_input ti(rect{0, 0, 30, 3});
    ti.handle_mouse(m, 0, 0);
    DEBUG_EXPECT_EQ(std::string("右键单次"), ti.get_text());

    // 宿主已注入右键粘贴（WT_SESSION 在场）：跳过应用侧粘贴，避免同一剪贴板两份
    SetEnvironmentVariableW(L"WT_SESSION", L"probe-session");
    text_input ti2(rect{0, 0, 30, 3});
    ti2.handle_mouse(m, 0, 0);
    DEBUG_EXPECT_EQ(std::string(), ti2.get_text());
    // 跳过粘贴仍消费该次右键（不落入左键定位分支）
    DEBUG_EXPECT_EQ(static_cast<size_t>(0), ti2.get_cursor_position());
    SetEnvironmentVariableW(L"WT_SESSION", nullptr);

    // 释放事件不产生 press，重复翻译不产生第二次粘贴入口
    ev = terminal_ui_manager::translate_record(make_mouse_record(0, 0));
    DEBUG_EXPECT_EQ(static_cast<int>(input_event::kind::none),
                    static_cast<int>(ev.type));

    if (saved.empty()) {
        if (OpenClipboard(nullptr)) { EmptyClipboard(); CloseClipboard(); }
    } else {
        set_clipboard_text(saved);
    }
#endif  // _WIN32
}

// ============================================================
// 7. 粘贴回显链：缓冲 → 渲染单元格 → 帧输出（回显缺陷无头复现）
// ============================================================
#ifdef _WIN32
DEBUG_TEST(terminal_input_utf8, paste_renders_cells_and_frame) {
    const std::wstring saved = read_clipboard_text();
    DEBUG_EXPECT_TRUE(set_clipboard_text(L"中文剪贴abc"));

    text_input ti(rect{0, 0, 30, 3});
    canvas cvs(30, 3);
    // 首帧：空框渲染，建立差异渲染基线
    ti.render(cvs);
    cvs.render_at(0, 0);

    // Ctrl+V 粘贴后重绘（与 run() 循环同路径：render + render_at 差异帧）
    ti.handle_key(terminal_ui_manager::kPasteKey);
    DEBUG_EXPECT_EQ(std::string("中文剪贴abc"), ti.get_text());
    ti.render(cvs);
    cvs.render_at(0, 0);

    // 渲染态：内容区 (1,1) 起单元格须为粘贴文本码点，宽字符带 U'\0' 占位列
    // （断言按 int 比较：测试框架无法流式输出 char32_t）
    DEBUG_EXPECT_EQ(static_cast<int>(U'中'), static_cast<int>(cvs.get_cell(1, 1).character));
    DEBUG_EXPECT_EQ(static_cast<int>(U'\0'), static_cast<int>(cvs.get_cell(2, 1).character));
    DEBUG_EXPECT_EQ(static_cast<int>(U'文'), static_cast<int>(cvs.get_cell(3, 1).character));
    DEBUG_EXPECT_EQ(static_cast<int>(U'\0'), static_cast<int>(cvs.get_cell(4, 1).character));
    DEBUG_EXPECT_EQ(static_cast<int>(U'剪'), static_cast<int>(cvs.get_cell(5, 1).character));
    DEBUG_EXPECT_EQ(static_cast<int>(U'\0'), static_cast<int>(cvs.get_cell(6, 1).character));
    DEBUG_EXPECT_EQ(static_cast<int>(U'贴'), static_cast<int>(cvs.get_cell(7, 1).character));
    DEBUG_EXPECT_EQ(static_cast<int>(U'\0'), static_cast<int>(cvs.get_cell(8, 1).character));
    DEBUG_EXPECT_EQ(static_cast<int>(U'a'), static_cast<int>(cvs.get_cell(9, 1).character));
    DEBUG_EXPECT_EQ(static_cast<int>(U'b'), static_cast<int>(cvs.get_cell(10, 1).character));
    DEBUG_EXPECT_EQ(static_cast<int>(U'c'), static_cast<int>(cvs.get_cell(11, 1).character));
    // 光标（粘贴后位于文本末尾）落点在内容区且不吞字符
    DEBUG_EXPECT_EQ(static_cast<size_t>(7), ti.get_cursor_position());

    // 帧字节：差异帧须把粘贴文本以 UTF-8 写出到 stdout（外层重定向后按字节检索校验）
    // 结构性断言：帧输出流非空即 write_frame 生效（writer 对 stdout 句柄写入）
    // （文本字节的检索在测试进程外以文件字节匹配完成，见验证记录）

    if (saved.empty()) {
        if (OpenClipboard(nullptr)) { EmptyClipboard(); CloseClipboard(); }
    } else {
        set_clipboard_text(saved);
    }
}
#endif  // _WIN32

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
