/**
 * @file demo_terminal_ui.cpp
 * @brief 终端 UI 可视化展示
 *
 * 渲染所有 UI 元素到终端，展示 OpenCode 风格的视觉效果。
 * 运行方式：直接执行，Ctrl+C 退出。
 */

#include <UI/Terminal/terminal_ui.h>
#include <UI/Terminal/control/spinner.h>
#include <UI/Terminal/control/list_view.h>
#include <UI/Terminal/control/tree_view_terminal.h>
#include <iostream>
#include <thread>
#include <chrono>
#include <vector>
#include <string>
#include <cmath>

using namespace ui::terminal;

// ============================================================
// 工具：动画进度条
// ============================================================
static void animate_progress(canvas& cvs, const rect& bar_area,
                             const terminal_color& fill, const terminal_color& empty,
                             int steps, int delay_ms) {
    for (int i = 0; i <= steps; ++i) {
        float progress = static_cast<float>(i) / steps;
        primitives::draw_progress_bar(cvs, bar_area, progress,
                                      fill, empty, colors::opencode::fg, true);
        cvs.render();
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
    }
}

// ============================================================
// 工具：spinner 动画帧
// ============================================================
static std::string spinner_frame(int index) {
    static const char* frames[] = {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};
    return frames[index % 10];
}

// ============================================================
// 第一部分：配色展示 + 页面框架
// ============================================================
static void section_palette(canvas& cvs, int& y) {
    // --- OpenCode 配色色板 ---
    int x = 3;
    y = 2;

    cvs.draw_text(x, y, "OpenCode 配色", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    struct color_entry {
        std::string name;
        terminal_color color;
    };

    color_entry palette[] = {
        {"bg        ", colors::opencode::bg},
        {"fg        ", colors::opencode::fg},
        {"accent    ", colors::opencode::accent},
        {"success   ", colors::opencode::success},
        {"warning   ", colors::opencode::warning},
        {"error     ", colors::opencode::error},
        {"info      ", colors::opencode::info},
        {"dim       ", colors::opencode::dim},
        {"border    ", colors::opencode::border},
        {"title     ", colors::opencode::title},
    };

    for (size_t i = 0; i < 10; ++i) {
        int cx = x + static_cast<int>(i % 2) * 22;
        int cy = y + static_cast<int>(i / 2);

        // 色块 (6x1)
        for (int px = 0; px < 6; ++px)
            cvs.set_cell(cx + px, cy, cell{U' ', palette[i].color, palette[i].color});
        cvs.set_cell(cx, cy, cell{U'▌', palette[i].color, colors::opencode::bg});

        // 标签
        cvs.draw_text(cx + 7, cy, palette[i].name, colors::opencode::fg, colors::opencode::bg);
    }

    y += 7;
}

// ============================================================
// 第二部分：边框样式展示
// ============================================================
static void section_borders(canvas& cvs, int& y) {
    int x = 3;

    cvs.draw_text(x, y, "边框样式", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    struct border_entry {
        std::string name;
        border_style style;
    };

    border_entry styles[] = {
        {"Single", border_style::single},
        {"Double", border_style::double_line},
        {"Rounded", border_style::rounded},
        {"Thick", border_style::thick},
        {"ASCII", border_style::ascii},
    };

    for (size_t i = 0; i < 5; ++i) {
        int bx = x + static_cast<int>(i) * 16;
        cvs.draw_border(bx, y, 14, 5, styles[i].style,
                        colors::opencode::border, colors::opencode::bg);
        primitives::draw_aligned_text(cvs, rect{bx, y, 14, 5}, styles[i].name,
                                      horizontal_align::center, vertical_align::center,
                                      colors::opencode::dim, colors::opencode::bg);
    }

    y += 7;
}

// ============================================================
// 第三部分：文本样式展示
// ============================================================
static void section_text_styles(canvas& cvs, int& y) {
    int x = 3;

    cvs.draw_text(x, y, "文本样式", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    cvs.draw_text(x, y,     "普通文本      ", colors::opencode::fg, colors::opencode::bg);
    cvs.draw_text(x + 14, y, "加粗文本", colors::opencode::fg, colors::opencode::bg, cell_flags::bold);
    y += 1;
    cvs.draw_text(x, y,     "强调文本      ", colors::opencode::accent, colors::opencode::bg);
    cvs.draw_text(x + 14, y, "成功消息", colors::opencode::success, colors::opencode::bg);
    y += 1;
    cvs.draw_text(x, y,     "警告消息      ", colors::opencode::warning, colors::opencode::bg);
    cvs.draw_text(x + 14, y, "错误消息", colors::opencode::error, colors::opencode::bg);
    y += 1;
    cvs.draw_text(x, y,     "信息提示      ", colors::opencode::info, colors::opencode::bg);
    cvs.draw_text(x + 14, y, "禁用/次要", colors::opencode::dim, colors::opencode::bg);
    y += 2;
}

// ============================================================
// 第四部分：对齐展示
// ============================================================
static void section_alignment(canvas& cvs, int& y) {
    int x = 3;

    cvs.draw_text(x, y, "文本对齐", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    rect align_area{x, y, 20, 3};
    cvs.draw_rect(align_area, U' ', colors::opencode::border, colors::opencode::input_bg, fill_mode::filled);

    primitives::draw_aligned_text(cvs, align_area, "居左",
                                  horizontal_align::left, vertical_align::center,
                                  colors::opencode::accent, colors::opencode::input_bg);

    rect align_area2{x + 22, y, 20, 3};
    cvs.draw_rect(align_area2, U' ', colors::opencode::border, colors::opencode::input_bg, fill_mode::filled);
    primitives::draw_aligned_text(cvs, align_area2, "居中",
                                  horizontal_align::center, vertical_align::center,
                                  colors::opencode::accent, colors::opencode::input_bg);

    rect align_area3{x + 44, y, 20, 3};
    cvs.draw_rect(align_area3, U' ', colors::opencode::border, colors::opencode::input_bg, fill_mode::filled);
    primitives::draw_aligned_text(cvs, align_area3, "居右",
                                  horizontal_align::right, vertical_align::center,
                                  colors::opencode::accent, colors::opencode::input_bg);

    y += 5;
}

// ============================================================
// 第五部分：进度条动画
// ============================================================
static void section_progress(canvas& cvs, int& y) {
    int x = 3;

    cvs.draw_text(x, y, "进度条", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    // 静态进度条
    rect bar1{x, y, 64, 1};
    primitives::draw_progress_bar(cvs, bar1, 0.33f,
                                  colors::opencode::accent, colors::opencode::dim,
                                  colors::opencode::fg, true);
    cvs.draw_text(x + 66, y, "33%", colors::opencode::dim, colors::opencode::bg);
    y += 2;

    rect bar2{x, y, 64, 1};
    primitives::draw_progress_bar(cvs, bar2, 0.67f,
                                  colors::opencode::warning, colors::opencode::dim,
                                  colors::opencode::fg, true);
    cvs.draw_text(x + 66, y, "67%", colors::opencode::dim, colors::opencode::bg);
    y += 2;

    rect bar3{x, y, 64, 1};
    primitives::draw_progress_bar(cvs, bar3, 1.0f,
                                  colors::opencode::success, colors::opencode::dim,
                                  colors::opencode::fg, true);
    cvs.draw_text(x + 66, y, "100%", colors::opencode::dim, colors::opencode::bg);
    y += 3;
}

// ============================================================
// 第五部分B：进度条动画（实时）
// ============================================================
static void section_progress_animate(canvas& cvs, int& y) {
    int x = 3;

    cvs.draw_text(x, y, "进度条动画", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    cvs.draw_text(x, y, " 下载:", colors::opencode::fg, colors::opencode::bg);
    rect anim_bar{x + 8, y, 54, 1};
    animate_progress(cvs, anim_bar,
                     colors::opencode::accent, colors::opencode::dim,
                     20, 30);
    y += 2;

    cvs.draw_text(x, y, " 编译:", colors::opencode::fg, colors::opencode::bg);
    rect anim_bar2{x + 8, y, 54, 1};
    animate_progress(cvs, anim_bar2,
                     colors::opencode::warning, colors::opencode::dim,
                     30, 20);
    y += 3;

    // 多段进度
    cvs.draw_text(x, y, " 构建:", colors::opencode::fg, colors::opencode::bg);
    y += 1;
    const char* build_steps[] = {"配置", "编译", "链接", "完成"};
    const float step_progress[] = {0.0f, 0.3f, 0.7f, 1.0f};
    rect multi_bar{x + 4, y, 58, 1};

    for (int s = 0; s < 4; ++s) {
        // 显示步骤名
        cvs.draw_text(x + 64, y, build_steps[s], colors::opencode::dim, colors::opencode::bg);

        for (int p = 0; p <= 30; ++p) {
            float p_start = (s > 0) ? step_progress[s - 1] : 0.0f;
            float p_end = step_progress[s];
            float current = p_start + (p_end - p_start) * (p / 30.0f);

            primitives::draw_progress_bar(cvs, multi_bar, current,
                                          colors::opencode::accent, colors::opencode::dim,
                                          colors::opencode::fg, false);
            cvs.render();
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        ++y;
    }

    cvs.draw_text(x + 64, y - 4, "", colors::opencode::fg); // clear step label area
    y += 2;
}

// ============================================================
// 第六部分：复选框 + 单选框 + 按钮
// ============================================================
static void section_controls(canvas& cvs, int& y) {
    int x = 3;

    cvs.draw_text(x, y, "控件元素", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    // 复选框列表
    cvs.draw_text(x, y, "▶ 复选框:", colors::opencode::accent, colors::opencode::bg);
    y += 1;
    primitives::draw_checkbox(cvs, x + 2, y, true, true, colors::opencode::fg, colors::opencode::bg);
    cvs.draw_text(x + 4, y, "选中 (聚焦)", colors::opencode::fg, colors::opencode::bg);
    y += 1;
    primitives::draw_checkbox(cvs, x + 2, y, false, false, colors::opencode::fg, colors::opencode::bg);
    cvs.draw_text(x + 4, y, "未选中", colors::opencode::dim, colors::opencode::bg);
    y += 1;
    primitives::draw_checkbox(cvs, x + 2, y, true, false, colors::opencode::fg, colors::opencode::bg);
    cvs.draw_text(x + 4, y, "已选中", colors::opencode::fg, colors::opencode::bg);
    y += 2;

    // 单选框列表
    cvs.draw_text(x, y, "▶ 单选框:", colors::opencode::accent, colors::opencode::bg);
    y += 1;
    primitives::draw_radio(cvs, x + 2, y, true, false, colors::opencode::fg, colors::opencode::bg);
    cvs.draw_text(x + 4, y, "选项 A (已选)", colors::opencode::fg, colors::opencode::bg);
    y += 1;
    primitives::draw_radio(cvs, x + 2, y, false, false, colors::opencode::fg, colors::opencode::bg);
    cvs.draw_text(x + 4, y, "选项 B", colors::opencode::dim, colors::opencode::bg);
    y += 1;
    primitives::draw_radio(cvs, x + 2, y, false, true, colors::opencode::fg, colors::opencode::bg);
    cvs.draw_text(x + 4, y, "选项 C (聚焦)", colors::opencode::fg, colors::opencode::bg);
    y += 2;

    // 按钮
    cvs.draw_text(x, y, "▶ 按钮:", colors::opencode::accent, colors::opencode::bg);
    y += 1;
    primitives::draw_button(cvs, rect{x + 2, y, 10, 3}, "确定",
                           colors::opencode::fg, colors::opencode::accent, false);
    primitives::draw_button(cvs, rect{x + 14, y, 10, 3}, "取消",
                           colors::opencode::fg, colors::opencode::dim, false);
    primitives::draw_button(cvs, rect{x + 26, y, 10, 3}, "按下",
                           colors::opencode::fg, colors::opencode::accent, true);
    y += 5;
}

// ============================================================
// 第七部分：分隔线
// ============================================================
static void section_separators(canvas& cvs, int& y) {
    int x = 3;

    cvs.draw_text(x, y, "分隔线", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    primitives::draw_separator(cvs, x, y, 60, direction::horizontal,
                               U'─', colors::opencode::dim, colors::opencode::bg);
    y += 2;

    // 带标题的分隔线
    primitives::draw_titled_border(cvs, rect{x, y, 60, 5}, "带标题的面板",
                                   border_style::rounded,
                                   colors::opencode::border, colors::opencode::bg,
                                   colors::opencode::title, colors::opencode::bg);

    cvs.draw_text(x + 2, y + 2, "面板内容区域", colors::opencode::fg, colors::opencode::bg);
    y += 7;
}

// ============================================================
// 第八部分：阴影效果
// ============================================================
static void section_shadow(canvas& cvs, int& y) {
    int x = 3;

    cvs.draw_text(x, y, "阴影效果", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    // 画一个带阴影的框
    rect shadow_box{x + 2, y, 20, 6};
    primitives::draw_shadow(cvs, shadow_box, 2, colors::opencode::bg);

    // 在阴影基础上画边框（让阴影从视觉上在边框下方）
    // 实际上 shadow 会先于边框绘制，在边框之后阴影被覆盖
    // 重新绘制阴影在边框后面


    cvs.draw_border(shadow_box, border_style::rounded,
                    colors::opencode::accent, colors::opencode::input_bg);
    primitives::draw_aligned_text(cvs, shadow_box, "阴影面板",
                                  horizontal_align::center, vertical_align::center,
                                  colors::opencode::accent, colors::opencode::input_bg);

    // 第二个阴影（普通颜色 + 小偏移）
    rect shadow_box2{x + 26, y, 20, 6};
    primitives::draw_shadow(cvs, shadow_box2, 1, colors::opencode::bg);
    cvs.draw_border(shadow_box2, border_style::rounded,
                    colors::opencode::success, colors::opencode::input_bg);
    primitives::draw_aligned_text(cvs, shadow_box2, "小阴影",
                                  horizontal_align::center, vertical_align::center,
                                  colors::opencode::success, colors::opencode::input_bg);

    y += 9;
}

// ============================================================
// 第九部分：表格
// ============================================================
static void section_table(canvas& cvs, int& y) {
    int x = 3;

    cvs.draw_text(x, y, "表格", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    // 画表头
    std::vector<int> col_widths = {20, 15, 15, 10};
    primitives::draw_table(cvs, point{x, y}, col_widths, 4,
                           colors::opencode::border, colors::opencode::bg,
                           border_style::single);

    // 填充表头
    cvs.draw_text(x + 1, y, "  名称", colors::opencode::accent, colors::opencode::bg, cell_flags::bold);
    cvs.draw_text(x + 22, y, "  状态", colors::opencode::accent, colors::opencode::bg, cell_flags::bold);
    cvs.draw_text(x + 38, y,   "  版本", colors::opencode::accent, colors::opencode::bg, cell_flags::bold);

    // 填充数据行
    const char* rows[][3] = {
        {"  OpenCode",  "  v1.5.0", "  OK"},
        {"  Canvas",     "  v2.1.0", "  OK"},
        {"  Terminal UI", "  v3.0.0", "  OK"},
    };

    for (int r = 0; r < 3; ++r) {
        int ry = y + 2 + r;
        cvs.draw_text(x + 1, ry, rows[r][0], colors::opencode::fg, colors::opencode::bg);
        cvs.draw_text(x + 22, ry, rows[r][2],
                      r == 2 ? colors::opencode::success : colors::opencode::fg,
                      colors::opencode::bg);
        cvs.draw_text(x + 38, ry, rows[r][1], colors::opencode::dim, colors::opencode::bg);
    }

    y += 8;
}

// ============================================================
// 第十一部分：Spinner 加载指示器
// ============================================================
static void section_spinner(canvas& cvs, int& y) {
    int x = 3;

    cvs.draw_text(x, y, "加载指示器 (Spinner)", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    // 不同风格展示
    struct spinner_demo {
        std::string name;
        spinner_style style;
    };

    spinner_demo demos[] = {
        {"Braille", spinner_style::braille},
        {"Dots",   spinner_style::dots},
        {"Line",   spinner_style::line},
        {"Arc",    spinner_style::arc},
        {"Simple", spinner_style::simple},
    };

    // 渲染所有风格的静态帧
    for (size_t i = 0; i < 5; ++i) {
        int dx = x + static_cast<int>(i) * 15;
        spinner_config cfg;
        cfg.style = demos[i].style;
        cfg.size = spinner_size::medium;
        cfg.color = colors::opencode::accent;
        cfg.text = demos[i].name;
        cfg.show_text = true;

        spinner sp(cfg);
        sp.render(cvs, dx, y);
        y += 1;
    }

    y += 2;

    // 展示不同颜色
    cvs.draw_text(x, y, "颜色变体:", colors::opencode::fg, colors::opencode::bg);
    y += 1;

    terminal_color colors[] = {
        colors::opencode::accent,
        colors::opencode::success,
        colors::opencode::warning,
        colors::opencode::error,
        colors::opencode::info,
    };
    const char* color_names[] = {"accent", "success", "warning", "error", "info"};

    for (int i = 0; i < 5; ++i) {
        spinner_config cfg;
        cfg.style = spinner_style::dots;
        cfg.color = colors[i];
        cfg.text = color_names[i];
        cfg.show_text = true;

        spinner sp(cfg);
        sp.render(cvs, x + i * 15, y);
    }
    y += 2;

    cvs.render();
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
}

// ============================================================
// 第十二部分：ListView 列表视图
// ============================================================
static void section_list_view(canvas& cvs, int& y) {
    int x = 3;

    cvs.draw_text(x, y, "列表视图 (ListView)", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    // 创建列表视图
    list_view_config lv_cfg;
    lv_cfg.show_scrollbar = true;
    lv_cfg.fg = colors::opencode::fg;
    lv_cfg.bg = colors::opencode::bg;
    lv_cfg.selected_fg = colors::opencode::bg;
    lv_cfg.selected_bg = colors::opencode::accent;

    list_view lv(lv_cfg);
    lv.add_item(list_view_item(1, "打开文件", "📂"));
    lv.add_item(list_view_item(2, "保存文件", "💾"));
    lv.add_item(list_view_item(3, "导出数据", "📤"));
    lv.add_item(list_view_item(4, "导入设置", "📥"));
    lv.add_item(list_view_item(5, "打印文档", "🖨️"));
    lv.add_item(list_view_item(6, "退出程序", "❌"));

    // 选中第二项
    lv.select_item(2);

    // 渲染到画布
    rect list_area{x, y, 30, 8};
    cvs.draw_border(list_area, border_style::rounded,
                    colors::opencode::border, colors::opencode::bg);
    rect inner_area{x + 1, y + 1, 28, 6};
    lv.render(cvs, inner_area);

    y += 10;

    // 展示带图标的版本
    cvs.draw_text(x, y, "多选模式:", colors::opencode::fg, colors::opencode::bg);
    y += 1;

    list_view_config lv_cfg2;
    lv_cfg2.multi_select = true;
    lv_cfg2.show_icons = true;
    lv_cfg2.show_scrollbar = false;
    lv_cfg2.fg = colors::opencode::fg;
    lv_cfg2.bg = colors::opencode::bg;
    lv_cfg2.selected_fg = colors::opencode::bg;
    lv_cfg2.selected_bg = colors::opencode::success;

    list_view lv2(lv_cfg2);
    lv2.add_item(list_view_item(1, "选项 A"));
    lv2.add_item(list_view_item(2, "选项 B"));
    lv2.add_item(list_view_item(3, "选项 C"));
    lv2.add_item(list_view_item(4, "选项 D"));

    lv2.select_item(1);
    lv2.select_item(3);

    rect list_area2{x, y, 25, 6};
    cvs.draw_border(list_area2, border_style::rounded,
                    colors::opencode::border, colors::opencode::bg);
    rect inner_area2{x + 1, y + 1, 23, 4};
    lv2.render(cvs, inner_area2);

    y += 8;
}

// ============================================================
// 第十三部分：TreeView 终端树形视图
// ============================================================
static void section_tree_view(canvas& cvs, int& y) {
    int x = 3;

    cvs.draw_text(x, y, "树形视图 (TreeView)", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    // 构建树
    tree_view_config tv_cfg;
    tv_cfg.show_lines = true;
    tv_cfg.show_icons = true;
    tv_cfg.indent_size = 2;
    tv_cfg.fg = colors::opencode::fg;
    tv_cfg.bg = colors::opencode::bg;
    tv_cfg.selected_fg = colors::opencode::bg;
    tv_cfg.selected_bg = colors::opencode::accent;
    tv_cfg.line_color = colors::opencode::dim;
    tv_cfg.arrow_color = colors::opencode::dim;

    tree_view_terminal tv(tv_cfg);

    // 项目结构树
    tv.add_node(tree_view_node{1, -1, "项目根目录", "📁", true, true, false});
    tv.add_node(tree_view_node{2, 1,  "src", "📁", true, true, false});
    tv.add_node(tree_view_node{3, 2,  "main.cpp", "📄", true, false, false});
    tv.add_node(tree_view_node{4, 2,  "utils.cpp", "📄", true, false, false});
    tv.add_node(tree_view_node{5, 1,  "include", "📁", true, true, false});
    tv.add_node(tree_view_node{6, 5,  "header.h", "📄", true, false, false});
    tv.add_node(tree_view_node{7, 1,  "CMakeLists.txt", "📄", true, false, false});
    tv.add_node(tree_view_node{8, 1,  "README.md", "📄", true, false, false});

    // 选中 src 目录
    tv.select_node(2);

    // 渲染到画布
    rect tree_area{x, y, 35, 10};
    cvs.draw_border(tree_area, border_style::rounded,
                    colors::opencode::border, colors::opencode::bg);
    rect inner_area{x + 1, y + 1, 33, 8};
    tv.render(cvs, inner_area);

    y += 12;

    // 操作提示
    cvs.draw_text(x, y, "↑↓ 导航  ← 折叠/父节点  → 展开/子节点  Enter 切换  Space 选中",
                  colors::opencode::dim, colors::opencode::bg);
    y += 2;
}

// ============================================================
// 第十部分（原）：消息框 + 状态栏
// ============================================================
static void section_messages(canvas& cvs, int& y) {
    int x = 3;

    cvs.draw_text(x, y, "消息框 & 状态栏", colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    y += 2;

    utils::draw_message_box(cvs, rect{x, y, 60, 5}, "通知",
                            "操作已完成。\n所有测试通过，未发现错误。",
                            colors::opencode::title, colors::opencode::bg,
                            colors::opencode::fg, colors::opencode::border);
    y += 7;

    // 状态栏
    utils::draw_status_bar(cvs, y, 70,
                           "  Ready | 15 tasks | 100% complete",
                           colors::opencode::fg, colors::opencode::input_bg);
    cvs.render();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
}

// ============================================================
// 主函数
// ============================================================
int main() {
    auto& ui = terminal_ui_manager::instance();
    ui.initialize({});

    // 使用终端全尺寸画布
    int tw = ui.get_terminal_width();
    int th = ui.get_terminal_height();

    // 如果终端太小，用默认值
    if (tw < 80) tw = 80;
    if (th < 30) th = 35;

    canvas cvs(tw, th, colors::opencode::bg);

    // 清屏
    std::cout << "\033[2J\033[H" << std::flush;

    // ========== 绘制所有区域 ==========

    // 顶部标题横幅
    for (int x = 0; x < tw; ++x) {
        cvs.set_cell(x, 0, cell{U' ', colors::opencode::bg, colors::opencode::bg});
    }
    cvs.draw_text(3, 0, "  Terminal UI 可视化展示",
                  colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    cvs.draw_text(tw - 20, 0, "OpenCode 风格",
                  colors::opencode::dim, colors::opencode::bg);
    primitives::draw_separator(cvs, 0, 1, tw, direction::horizontal,
                               U'─', colors::opencode::dim, colors::opencode::bg);

    int current_y = 3;

    // 第一部分：配色展示
    cvs.clear();
    section_palette(cvs, current_y);

    // 第二部分：边框
    section_borders(cvs, current_y);

    // 第三部分：文本样式
    section_text_styles(cvs, current_y);

    // 第四部分：对齐
    section_alignment(cvs, current_y);

    // 第五部分：进度条（静态）
    section_progress(cvs, current_y);

    // 渲染到终端，清屏后继续
    cvs.render();
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));

    // 清屏进入第二阶段
    cvs.clear();
    std::cout << "\033[2J\033[H" << std::flush;
    current_y = 3;

    for (int x = 0; x < tw; ++x)
        cvs.set_cell(x, 0, cell{U' ', colors::opencode::bg, colors::opencode::bg});
    cvs.draw_text(3, 0, "  Terminal UI 可视化展示 (续)",
                  colors::opencode::title, colors::opencode::bg, cell_flags::bold);
    cvs.draw_text(tw - 20, 0, "交互效果",
                  colors::opencode::dim, colors::opencode::bg);
    primitives::draw_separator(cvs, 0, 1, tw, direction::horizontal,
                               U'─', colors::opencode::dim, colors::opencode::bg);
    current_y = 3;

    // 进度条动画
    section_progress_animate(cvs, current_y);

    // 控件
    section_controls(cvs, current_y);

    // 分隔线+面板
    section_separators(cvs, current_y);

    // 阴影
    section_shadow(cvs, current_y);

    // 表格
    section_table(cvs, current_y);

    // 消息框+状态栏
    section_messages(cvs, current_y);

    // 第十一部分：Spinner 加载指示器
    section_spinner(cvs, current_y);

    // 第十二部分：ListView 列表视图
    section_list_view(cvs, current_y);

    // 第十三部分：TreeView 树形视图
    section_tree_view(cvs, current_y);

    // 底部完成提示
    cvs.draw_text(3, th - 2, "  Demo 完成 | 按 Ctrl+C 退出",
                  colors::opencode::dim, colors::opencode::bg);

    cvs.render();
    std::cout.flush();

    // 保持画面
    std::this_thread::sleep_for(std::chrono::seconds(5));

    // 恢复终端
    std::cout << "\033[2J\033[H" << std::flush;
    std::cout << ansi::reset;
    std::cout << ansi::cursor_show;

    return 0;
}
