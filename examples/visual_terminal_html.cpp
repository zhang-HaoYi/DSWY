/**
 * @file visual_terminal_html.cpp
 * @brief 终端 UI HTML 控件文本解析 —— 可视化验证程序（非交互）
 *
 * 将"编写为 window 的布局"解析为终端 UI，渲染到画布后：
 *   1. 以 ANSI 真彩渲染到终端（直观查看实际颜色效果）；
 *   2. 打印文本快照（便于复制 / 比对 / 核对布局）。
 *
 * 用法：
 *   visual_terminal_html              # 默认 opencode 主题
 *   visual_terminal_html --theme ocean   # 切换主题 (opencode/ocean/monokai/...)
 */

#include <UI/Terminal/terminal_ui.h>
#include <UI/Terminal/html/terminal_html.h>
#include <UI/Terminal/text_utils.h>
#include <UI/Widget/widget_tree.h>
#include <UI/Widget/widget_factory.h>

#include <iostream>
#include <string>
#include <string_view>

using namespace ui::terminal;
using namespace ui::terminal::html;
using namespace ui::widget;

// =============================================================================
// 画布 -> 文本快照
// =============================================================================

static std::string snapshot(const canvas& cvs) {
    std::string out;
    for (int y = 0; y < cvs.height(); ++y) {
        for (int x = 0; x < cvs.width(); ++x) {
            char32_t ch = cvs.get_cell(x, y).character;
            if (ch == U'\0') continue;   // 跳过宽字符第二格的占位，保持文本连续
            out += text_utils::encode_utf8(ch);
        }
        out += "\n";
    }
    return out;
}

// =============================================================================
// 演示布局（编写为 window -> 显式解析为终端 UI）
// =============================================================================

static const char* kLayout = R"(
<window width="80" height="24" theme="opencode">
    <panel id="main" title="窗口布局-终端解析-可视化验证">
        <label id="hint" text="Tab 切换焦点 | 上下/左右调节 | Enter 确认 | q 退出" x="2" y="2" width="70" height="1"/>
        <text-input id="cmd" placeholder="输入命令..." x="2" y="4" width="60" height="1"/>
        <button id="run" text="运行" x="2" y="6" width="12" height="3"/>
        <button id="cancel" text="取消" x="16" y="6" width="12" height="3"/>
        <checkbox id="auto" text="自动执行" x="2" y="10" width="20" height="1" checked="true"/>
        <slider id="level" min="0" max="100" value="60" step="5" x="2" y="12" width="30" height="2"/>
        <progress-bar id="prog" value="45" x="2" y="15" width="60" height="1"/>
        <dropdown id="mode" items="开发环境,生产环境,测试环境" selected="0" x="2" y="17" width="24" height="1"/>
        <status-bar id="sb" text="就绪 | 终端可视化验证" x="0" y="22" width="80" height="1"/>
    </panel>
</window>
)";

int main(int argc, char** argv) {
    // 解析命令行 --theme
    std::string theme = "opencode";
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--theme" && i + 1 < argc) {
            theme = argv[++i];
        } else if (arg.rfind("--theme=", 0) == 0) {
            theme = arg.substr(8);
        }
    }

    auto& ui = terminal_ui_manager::instance();
    ui.initialize({});

    // 应用主题（命令行优先：替换根节点的 theme 属性）
    std::string layout = kLayout;
    constexpr std::string_view kDefaultTheme = "theme=\"opencode\"";
    auto pos = layout.find(kDefaultTheme);
    if (pos != std::string::npos) {
        layout.replace(pos, kDefaultTheme.size(), "theme=\"" + theme + "\"");
    }

    auto result = load_terminal(layout, ui_target::terminal);
    if (!result.ok()) {
        std::cout << "解析失败: " << result.message() << std::endl;
        ui.shutdown();
        return 1;
    }
    terminal_document doc = std::move(result.value());

    // 挂接回调：点击"运行"更新状态栏
    if (auto* run = doc.find_as<terminal_button>("run")) {
        run->set_on_click([&doc]() {
            if (auto* sb = doc.find_as<terminal_status_bar>("sb"))
                sb->set_text("运行中... (演示点击)");
        });
    }

    // 渲染多帧动画，使进度条/滑块等平滑过渡到目标值，展示完整状态
    for (int f = 0; f < 40; ++f) {
        doc.update(16);
    }

    // 1) ANSI 真彩渲染到终端
    std::cout << ansi::clear_screen << ansi::cursor_home << std::flush;
    canvas cvs(doc.width, doc.height, terminal_theme_manager::instance().palette().bg);
    cvs.clear();
    doc.render(cvs);
    cvs.render_at(0, 0);
    std::cout << "\n\n主题: " << theme
              << " | 根控件: " << doc.root->get_name()
              << " | 控件数: " << doc.root->children().size() << std::flush;

    // 2) 打印文本快照
    std::cout << "\n\n===== 文本快照 (window 布局 -> 终端 UI) =====\n";
    std::cout << snapshot(cvs);
    std::cout << "=============================================\n" << std::flush;

    ui.shutdown();
    return 0;
}
