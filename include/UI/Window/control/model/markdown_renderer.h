#pragma once

// Markdown 渲染控件
// 接收 markdown 字符串，渲染格式化文本
// 支持打字机效果（AI 流式输出）
// 一期支持：标题、段落、粗体、斜体、行内代码、代码块、列表、分隔线

#include "../base.h"
#include "../../core/ui_renderer.h"
#include "../../core/font_manager.h"
#include "../../core/text_metrics.h"
#include "../../theme.h"
#include "code_renderer.h"
#include <string>
#include <vector>
#include <algorithm>
#include <regex>
#include <functional>

namespace ui {
namespace control {

// Markdown 块类型
enum class md_block_type {
    h1, h2, h3,         // 标题
    paragraph,          // 段落
    code_block,         // 代码块
    list_item,          // 列表项
    horizontal_rule,    // 分隔线
    blank_line,         // 空行
    blockquote          // 引用块
};

// Markdown 块结构
struct md_block {
    md_block_type type = md_block_type::paragraph;
    std::string content;            // 块内容
    std::string language;           // 代码块语言
    int level = 0;                  // 标题级别 (1-3)
    bool ordered = false;           // 有序/无序列表
    int list_index = 0;             // 有序列表索引
};

// Markdown 渲染控件
class markdown_renderer : public control_base {
public:
    // === 工厂模式 ===
    static constexpr control_type get_static_type() {
        return control_type::markdown_renderer;
    }

    static control_base* create() { return new markdown_renderer(); }

    markdown_renderer() {
        bounds_ = rect(0, 0, 600, 400);
        init_default_theme();
    }

    control_type get_type() const override { return control_type::markdown_renderer; }

    // === 核心接口 ===
    void set_markdown(const std::string& md) {
        markdown_ = md;
        blocks_ = parse_markdown(md);
        if (typewriter_mode_) {
            current_display_length_ = 0;
            typewriter_complete_ = false;
        } else {
            current_display_length_ = md.length();
            typewriter_complete_ = true;
        }
    }

    const std::string& get_markdown() const { return markdown_; }

    // === 打字机模式（AI 流式输出） ===
    void set_typewriter_mode(bool enable) {
        typewriter_mode_ = enable;
        if (!enable) {
            current_display_length_ = markdown_.length();
            typewriter_complete_ = true;
        }
    }

    void set_typewriter_speed(float chars_per_sec) {
        typewriter_speed_ = std::max(1.0f, chars_per_sec);
    }

    void update(float dt) {
        // 打字机更新
        if (typewriter_mode_ && !typewriter_complete_ && !markdown_.empty()) {
            elapsed_time_ += dt;
            float interval = 1.0f / typewriter_speed_;
            size_t chars_to_add = static_cast<size_t>(elapsed_time_ / interval);
            
            if (chars_to_add > 0) {
                current_display_length_ = std::min(current_display_length_ + chars_to_add, markdown_.length());
                elapsed_time_ = 0.0f;
                
                if (current_display_length_ >= markdown_.length()) {
                    typewriter_complete_ = true;
                    if (on_complete_) on_complete_();
                }
            }
        }
        
        // 块展开动画
        if (animation_enabled_) {
            animation_timer_ += dt;
            std::vector<md_block> visible_blocks = get_visible_blocks();
            
            // 确保动画数组大小匹配
            if (block_alpha_.size() != visible_blocks.size()) {
                block_alpha_.resize(visible_blocks.size(), 0.0f);
                block_slide_offset_.resize(visible_blocks.size(), 20.0f);
                block_animated_.resize(visible_blocks.size(), false);
            }
            
            // 更新每个块的动画状态
            for (size_t i = 0; i < visible_blocks.size(); ++i) {
                if (!block_animated_[i]) {
                    // 开始动画
                    float progress = animation_timer_ / animation_duration_;
                    if (progress >= 1.0f) {
                        progress = 1.0f;
                        block_animated_[i] = true;
                    }
                    
                    // 缓动函数
                    float eased_progress = ease_out_cubic(progress);
                    block_alpha_[i] = eased_progress;
                    block_slide_offset_[i] = 20.0f * (1.0f - eased_progress);
                }
            }
        }
    }

    bool is_complete() const { return typewriter_complete_; }

    void skip_to_end() {
        current_display_length_ = markdown_.length();
        typewriter_complete_ = true;
        if (on_complete_) on_complete_();
    }

    // === 字体/排版配置 ===
    void set_font_size(int size) { font_size_ = size; }
    void set_font_family(const std::string& family) { font_family_ = family; }
    void set_headline_font_size(int h1, int h2, int h3) {
        h1_size_ = h1;
        h2_size_ = h2;
        h3_size_ = h3;
    }
    void set_color(const color& text_color) { text_color_ = text_color; }

    // === 代码块主题 ===
    void set_code_theme(const code_theme& theme) { code_theme_ = theme; }

    // === 渲染 ===
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer || blocks_.empty()) return;

        // 同步主题
        sync_theme();

        auto* font = font_manager::instance().get_default_font(font_size_);

        // 计算已显示的文本长度对应的块
        std::vector<md_block> visible_blocks = get_visible_blocks();

        int y = bounds_.y + 8;
        int x = bounds_.x + 8;
        int max_width = bounds_.width - 16;

        for (size_t i = 0; i < visible_blocks.size(); ++i) {
            const auto& block = visible_blocks[i];
            
            // 应用动画效果
            if (animation_enabled_ && i < block_alpha_.size()) {
                // 这里简化处理，实际需要根据动画状态调整渲染
                int block_height = render_block(renderer, block, x, y + static_cast<int>(block_slide_offset_[i]), max_width, font);
                y += block_height + block_spacing_;
            } else {
                int block_height = render_block(renderer, block, x, y, max_width, font);
                y += block_height + block_spacing_;
            }
        }
    }

    // === 事件 ===
    bool handle_event(ui_event& e) override {
        // Markdown 渲染控件不处理交互事件
        return false;
    }

    // === 焦点 ===
    bool is_focusable() const override { return false; }

    // === 回调 ===
    void set_on_complete(std::function<void()> callback) { on_complete_ = callback; }

private:
    std::string markdown_;
    std::vector<md_block> blocks_;
    std::vector<md_block> visible_blocks_cache_;

    // 打字机状态
    bool typewriter_mode_ = false;
    float typewriter_speed_ = 30.0f;    // 30 字符/秒
    size_t current_display_length_ = 0;
    float elapsed_time_ = 0.0f;
    bool typewriter_complete_ = true;
    std::function<void()> on_complete_;

    // 字体配置
    int font_size_ = 14;
    int h1_size_ = 28;
    int h2_size_ = 22;
    int h3_size_ = 18;
    std::string font_family_ = "Segoe UI";
    color text_color_;
    color bg_color_;
    color code_bg_color_;
    color code_text_color_;
    color link_color_;

    // 代码块主题
    code_theme code_theme_;

    // 排版配置
    int line_spacing_ = 4;
    int block_spacing_ = 12;
    int paragraph_indent_ = 0;
    int code_padding_ = 12;

    // 动画相关
    std::vector<float> block_alpha_;        // 每个块的透明度
    std::vector<float> block_slide_offset_; // 每个块的滑动偏移
    std::vector<bool> block_animated_;      // 是否已动画完成
    bool animation_enabled_ = true;         // 是否启用动画
    float animation_duration_ = 0.3f;       // 动画持续时间
    float animation_timer_ = 0.0f;          // 动画计时器

    // 初始化默认主题
    void init_default_theme() {
        auto& pal = theme_manager::get().palette();
        text_color_ = pal.on_surface;
        bg_color_ = pal.surface;
        code_bg_color_ = pal.surface_variant;
        code_text_color_ = pal.on_surface_variant;
        link_color_ = pal.primary;

        code_theme_.bg_color = code_bg_color_;
        code_theme_.text_color = code_text_color_;
        code_theme_.keyword_color = color::from_hex(0x569CD6);
        code_theme_.string_color = color::from_hex(0xCE9178);
        code_theme_.comment_color = color::from_hex(0x6A9955);
        code_theme_.number_color = color::from_hex(0xB5CEA8);
        code_theme_.border_radius = 8;
        code_theme_.font_size = 14;
    }

    // 同步主题
    void sync_theme() {
        auto& pal = theme_manager::get().palette();
        if (text_color_.a == 0) text_color_ = pal.on_surface;
        if (bg_color_.a == 0) bg_color_ = pal.surface;
        if (code_bg_color_.a == 0) code_bg_color_ = pal.surface_variant;
        if (code_text_color_.a == 0) code_text_color_ = pal.on_surface_variant;
        if (link_color_.a == 0) link_color_ = pal.primary;
    }

    // 解析 Markdown 文本为块列表
    std::vector<md_block> parse_markdown(const std::string& md) {
        std::vector<md_block> blocks;

        // 按行分割
        std::vector<std::string> lines;
        std::string current;
        for (char c : md) {
            if (c == '\n') {
                lines.push_back(current);
                current.clear();
            } else if (c == '\r') {
                // 跳过 \r
            } else {
                current += c;
            }
        }
        if (!current.empty()) lines.push_back(current);

        // 解析每一行
        bool in_code_block = false;
        std::string code_content;
        std::string code_lang;

        for (size_t i = 0; i < lines.size(); ++i) {
            const std::string& line = lines[i];

            // 代码块开始/结束
            if (line.size() >= 3 && line[0] == '`' && line[1] == '`' && line[2] == '`') {
                if (!in_code_block) {
                    // 代码块开始
                    in_code_block = true;
                    code_lang = line.substr(3);
                    // 去除语言标识中的空格
                    size_t lang_end = code_lang.find(' ');
                    if (lang_end != std::string::npos) {
                        code_lang = code_lang.substr(0, lang_end);
                    }
                    code_content.clear();
                } else {
                    // 代码块结束
                    in_code_block = false;
                    md_block block;
                    block.type = md_block_type::code_block;
                    block.content = code_content;
                    block.language = code_lang;
                    blocks.push_back(block);
                    code_content.clear();
                }
                continue;
            }

            // 在代码块内部
            if (in_code_block) {
                if (!code_content.empty()) code_content += '\n';
                code_content += line;
                continue;
            }

            // 空行
            if (line.empty() || line.find_first_not_of(' ') == std::string::npos) {
                md_block block;
                block.type = md_block_type::blank_line;
                blocks.push_back(block);
                continue;
            }

            // 分隔线
            if (line == "---" || line == "***" || line == "___") {
                md_block block;
                block.type = md_block_type::horizontal_rule;
                blocks.push_back(block);
                continue;
            }

            // 引用块
            if (line[0] == '>' && line.size() > 1 && line[1] == ' ') {
                md_block block;
                block.type = md_block_type::blockquote;
                block.content = line.substr(2);
                blocks.push_back(block);
                continue;
            }

            // 标题
            if (line[0] == '#') {
                int level = 0;
                while (level < static_cast<int>(line.size()) && line[level] == '#') level++;

                if (level >= 1 && level <= 3) {
                    md_block block;
                    block.type = static_cast<md_block_type>(level - 1); // h1=0, h2=1, h3=2
                    block.level = level;
                    // 去除 # 号和前导空格
                    size_t content_start = line.find_first_not_of(' ', level);
                    if (content_start != std::string::npos) {
                        block.content = line.substr(content_start);
                    }
                    blocks.push_back(block);
                    continue;
                }
            }

            // 无序列表
            if (line[0] == '-' || line[0] == '*' || line[0] == '+') {
                if (line.size() > 1 && line[1] == ' ') {
                    md_block block;
                    block.type = md_block_type::list_item;
                    block.ordered = false;
                    block.content = line.substr(2);
                    blocks.push_back(block);
                    continue;
                }
            }

            // 有序列表
            if (std::isdigit(line[0])) {
                size_t dot_pos = line.find('.');
                if (dot_pos != std::string::npos && dot_pos + 1 < line.size() && line[dot_pos + 1] == ' ') {
                    md_block block;
                    block.type = md_block_type::list_item;
                    block.ordered = true;
                    block.list_index = std::stoi(line.substr(0, dot_pos));
                    block.content = line.substr(dot_pos + 2);
                    blocks.push_back(block);
                    continue;
                }
            }

            // 普通段落
            md_block block;
            block.type = md_block_type::paragraph;
            block.content = line;
            blocks.push_back(block);
        }

        // 如果代码块未结束，添加剩余内容
        if (in_code_block && !code_content.empty()) {
            md_block block;
            block.type = md_block_type::code_block;
            block.content = code_content;
            block.language = code_lang;
            blocks.push_back(block);
        }

        return blocks;
    }

    // 获取当前可见的块（基于打字机进度）
    std::vector<md_block> get_visible_blocks() {
        if (!typewriter_mode_ || typewriter_complete_) {
            return blocks_;
        }

        // 计算已显示文本对应的块
        std::vector<md_block> visible;
        size_t accumulated = 0;

        for (const auto& block : blocks_) {
            size_t block_len = block.content.length();

            // 空行不计入长度
            if (block.type == md_block_type::blank_line) {
                visible.push_back(block);
                continue;
            }

            // 分隔线不计入长度
            if (block.type == md_block_type::horizontal_rule) {
                visible.push_back(block);
                continue;
            }

            if (accumulated + block_len <= current_display_length_) {
                visible.push_back(block);
                accumulated += block_len;
            } else {
                // 部分显示的块
                md_block partial = block;
                size_t remaining = current_display_length_ - accumulated;
                partial.content = block.content.substr(0, remaining);
                visible.push_back(partial);
                break;
            }
        }

        return visible;
    }

    // 渲染单个块
    int render_block(ui_renderer* renderer, const md_block& block, int x, int y, int max_width, ui_font* font) {
        switch (block.type) {
            case md_block_type::h1:
                return render_heading(renderer, block, x, y, max_width, 1);
            case md_block_type::h2:
                return render_heading(renderer, block, x, y, max_width, 2);
            case md_block_type::h3:
                return render_heading(renderer, block, x, y, max_width, 3);
            case md_block_type::paragraph:
                return render_paragraph(renderer, block, x, y, max_width, font);
            case md_block_type::code_block:
                return render_code_block(renderer, block, x, y, max_width);
            case md_block_type::list_item:
                return render_list_item(renderer, block, x, y, max_width, font);
            case md_block_type::horizontal_rule:
                return render_horizontal_rule(renderer, x, y, max_width);
            case md_block_type::blockquote:
                return render_blockquote(renderer, block, x, y, max_width, font);
            case md_block_type::blank_line:
                return 8; // 空行高度
            default:
                return 0;
        }
    }

    // 渲染标题
    int render_heading(ui_renderer* renderer, const md_block& block, int x, int y, int max_width, int level) {
        int size = (level == 1) ? h1_size_ : (level == 2) ? h2_size_ : h3_size_;
        auto* font = font_manager::instance().get_default_font(size);

        // 标题上方间距
        int top_margin = (level == 1) ? 16 : 12;

        // 渲染标题文本
        color heading_color = text_color_;
        if (level == 1) heading_color = color::from_hex(0x1E88E5); // 蓝色
        else if (level == 2) heading_color = color::from_hex(0x43A047); // 绿色
        else heading_color = color::from_hex(0x8E24AA); // 紫色
        
        renderer->draw_text(block.content, point(x, y + top_margin), font, heading_color);

        // 标题装饰线
        int line_y = y + top_margin + size + 4;
        int line_width = std::min(static_cast<int>(block.content.length() * size * 0.6), max_width);
        color line_color = heading_color.lighter(0.3f);
        renderer->draw_line(point(x, line_y), point(x + line_width, line_y), line_color, 2);

        // 标题下方间距
        int bottom_margin = 8;
        return top_margin + size + bottom_margin + 4; // 加上装饰线高度
    }

    // 渲染段落（支持粗体、斜体、行内代码）
    int render_paragraph(ui_renderer* renderer, const md_block& block, int x, int y, int max_width, ui_font* font) {
        // 解析行内格式
        std::vector<inline_segment> segments = parse_inline_formatting(block.content);

        int current_x = x;
        int current_y = y;
        int line_height = font_size_ + line_spacing_;
        int max_line_width = max_width;

        for (const auto& seg : segments) {
            // 检查是否需要换行
            int seg_width = text_metrics::text_width(font, seg.text, font_size_);

            if (current_x + seg_width > x + max_line_width) {
                // 换行
                current_x = x;
                current_y += line_height;
            }

            // 渲染文本
            color seg_color = text_color_;
            if (seg.is_code) {
                // 行内代码：背景色块 + 等宽字体
                int code_height = font_size_ + 4;
                rect code_bg(current_x - 2, current_y - 2, seg_width + 4, code_height);
                renderer->draw_rect(code_bg, code_bg_color_, color::transparent(), 4);
                seg_color = code_text_color_;
            }

            renderer->draw_text(seg.text, point(current_x, current_y), font, seg_color);
            current_x += seg_width;
        }

        return line_height;
    }

    // 渲染代码块
    int render_code_block(ui_renderer* renderer, const md_block& block, int x, int y, int max_width) {
        // 计算代码块高度
        int line_count = 0;
        for (char c : block.content) {
            if (c == '\n') line_count++;
        }
        if (!block.content.empty() && block.content.back() != '\n') line_count++;
        
        int code_height = line_count * code_theme_.line_height + code_padding_ * 2;
        
        // 绘制阴影效果
        rect shadow_bounds(x + 2, y + 2, max_width, code_height);
        renderer->draw_rect(shadow_bounds, color::from_hex(0x000000).with_alpha(0.1f), color::transparent(), code_theme_.border_radius);
        
        // 调用静态方法渲染代码块
        return code_renderer::render_block(renderer, block.content, block.language, code_theme_, x, y, max_width);
    }

    // 渲染列表项
    int render_list_item(ui_renderer* renderer, const md_block& block, int x, int y, int max_width, ui_font* font) {
        int indent = 24;
        int bullet_x = x + 8;

        // 渲染列表标记
        if (block.ordered) {
            std::string marker = std::to_string(block.list_index) + ".";
            renderer->draw_text(marker, point(bullet_x, y), font, text_color_);
        } else {
            // 无序列表：圆点
            int dot_y = y + font_size_ / 2;
            renderer->draw_rect(rect(bullet_x + 2, dot_y - 2, 4, 4), text_color_, color::transparent(), 2);
        }

        // 渲染列表内容
        renderer->draw_text(block.content, point(x + indent, y), font, text_color_);

        return font_size_ + line_spacing_;
    }

    // 渲染分隔线
    int render_horizontal_rule(ui_renderer* renderer, int x, int y, int max_width) {
        int line_y = y + 8;
        renderer->draw_line(point(x, line_y), point(x + max_width, line_y), text_color_.darker(0.3f), 1);
        return 16;
    }

    // 渲染引用块
    int render_blockquote(ui_renderer* renderer, const md_block& block, int x, int y, int max_width, ui_font* font) {
        // 绘制左竖线
        int line_x = x + 8;
        int line_height = font_size_ + line_spacing_;
        renderer->draw_line(point(line_x, y), point(line_x, y + line_height), color::from_hex(0x1E88E5), 3);
        
        // 渲染引用文本
        color quote_color = text_color_.lighter(0.2f);
        renderer->draw_text(block.content, point(x + 20, y), font, quote_color);
        
        return line_height;
    }

    // 行内格式段
    struct inline_segment {
        std::string text;
        bool is_bold = false;
        bool is_italic = false;
        bool is_code = false;
        bool is_link = false;
        std::string link_url;
    };

    // 解析行内格式（粗体、斜体、行内代码）
    std::vector<inline_segment> parse_inline_formatting(const std::string& text) {
        std::vector<inline_segment> segments;

        size_t i = 0;
        while (i < text.size()) {
            inline_segment seg;

            // 行内代码
            if (text[i] == '`') {
                size_t end = text.find('`', i + 1);
                if (end != std::string::npos) {
                    seg.text = text.substr(i + 1, end - i - 1);
                    seg.is_code = true;
                    segments.push_back(seg);
                    i = end + 1;
                    continue;
                }
            }

            // 粗体
            if (i + 1 < text.size() && text[i] == '*' && text[i + 1] == '*') {
                size_t end = text.find("**", i + 2);
                if (end != std::string::npos) {
                    seg.text = text.substr(i + 2, end - i - 2);
                    seg.is_bold = true;
                    segments.push_back(seg);
                    i = end + 2;
                    continue;
                }
            }

            // 斜体
            if (text[i] == '*' || text[i] == '_') {
                char delim = text[i];
                size_t end = text.find(delim, i + 1);
                if (end != std::string::npos && end > i + 1) {
                    seg.text = text.substr(i + 1, end - i - 1);
                    seg.is_italic = true;
                    segments.push_back(seg);
                    i = end + 1;
                    continue;
                }
            }

            // 普通文本
            size_t next_special = text.size();
            for (size_t j = i; j < text.size(); ++j) {
                if (text[j] == '`' || text[j] == '*' || text[j] == '_') {
                    next_special = j;
                    break;
                }
            }

            if (next_special > i) {
                seg.text = text.substr(i, next_special - i);
                segments.push_back(seg);
                i = next_special;
            } else {
                // 单个特殊字符无法匹配，作为普通文本
                seg.text = text.substr(i, 1);
                segments.push_back(seg);
                i++;
            }
        }

        return segments;
    }

    // 缓动函数
    float ease_out_cubic(float t) {
        return 1.0f - std::pow(1.0f - t, 3.0f);
    }

    float ease_in_out_cubic(float t) {
        return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) / 2.0f;
    }
};

} // namespace control
} // namespace ui