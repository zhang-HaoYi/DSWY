/**
 * @file demo_terminal_html.cpp
 * @brief 终端 UI HTML 控件文本解析演示
 *
 * 演示"统一控件树 -> 终端 UI"能力：
 *   - 一份编写为 <window> 的布局（窗口写法），通过 ui::terminal::html::load_terminal
 *     显式解析为终端 UI；
 *   - 解析后渲染到终端画布，支持 Tab 切换焦点、方向键/空格/回车交互、q 退出。
 *
 * 运行：直接执行（终端原始模式读取按键），按 q 或 Esc 退出。
 */

#include <UI/Terminal/terminal_ui.h>
#include <UI/Terminal/html/terminal_html.h>
#include <UI/Widget/widget_tree.h>
#include <UI/Widget/widget_factory.h>

#include <iostream>
#include <chrono>
#include <thread>

using namespace ui::terminal;
using namespace ui::terminal::html;
using namespace ui::widget;

int main() {
    auto& ui = terminal_ui_manager::instance();
    ui.initialize({});

    // ============================================================
    // 一份"编写为 window"的布局 —— 显式解析为终端 UI
    // ============================================================
    const char* layout = R"(
<window width="80" height="24" theme="ocean">
    <panel id="main" title="窗口布局 -> 终端解析">
        <label id="hint" text="Tab 切换焦点 | q/Esc 退出" x="2" y="2" width="60" height="1"/>
        <text-input id="cmd" placeholder="输入命令..." x="2" y="4" width="60" height="1"/>
        <button id="run" text="运行" x="2" y="6" width="12" height="3"/>
        <button id="cancel" text="取消" x="16" y="6" width="12" height="3"/>
        <checkbox id="auto" text="自动执行" x="2" y="10" width="20" height="1" checked="true"/>
        <slider id="level" text="音量" min="0" max="100" value="60" step="5" x="2" y="12" width="30" height="2"/>
        <progress-bar id="prog" value="45" x="2" y="15" width="60" height="1"/>
        <dropdown id="mode" items="开发环境,生产环境,测试环境" selected="0" x="2" y="17" width="24" height="1"/>
        <status-bar id="sb" text="就绪 | ocean 主题" x="0" y="22" width="80" height="1"/>
    </panel>
</window>
)";

    auto doc_result = load_terminal(layout, ui_target::terminal);
    if (!doc_result.ok()) {
        std::cout << "解析失败: " << doc_result.message() << std::endl;
        ui.shutdown();
        return 1;
    }
    terminal_document doc = std::move(doc_result.value());

    // 挂接按钮回调
    if (auto* run = doc.find_as<terminal_button>("run")) {
        run->set_on_click([&doc]() {
            if (auto* sb = doc.find_as<terminal_status_bar>("sb"))
                sb->set_text("运行中... (演示点击)");
        });
    }

    // 进入交互循环
    if (!ui.enable_raw_mode()) {
        std::cout << "无法进入原始模式，仅渲染一帧。" << std::endl;
        canvas cvs(doc.width, doc.height, terminal_theme_manager::instance().palette().bg);
        cvs.clear();
        doc.render(cvs);
        cvs.render_at(0, 0);
        std::this_thread::sleep_for(std::chrono::seconds(3));
        ui.shutdown();
        return 0;
    }

    int elapsed = 0;
    while (true) {
        // 推进动画 + 渲染
        doc.update(16);
        canvas cvs(doc.width, doc.height, terminal_theme_manager::instance().palette().bg);
        cvs.clear();
        doc.render(cvs);
        cvs.render_at(0, 0);
        std::cout.flush();

        if (!ui.kbhit()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            elapsed += 16;
            if (elapsed > 200) { elapsed = 0; }
            continue;
        }

        int key = ui.read_key();
        if (key == 'q' || key == 'Q' || key == key::esc)
            break;
        doc.handle_key(key);
    }

    ui.disable_raw_mode();
    std::cout << ansi::clear_screen << ansi::cursor_home << ansi::reset << std::flush;
    ui.shutdown();
    return 0;
}
