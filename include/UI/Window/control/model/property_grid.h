#pragma once

// property_grid —— 通用属性表格控件（rviz Displays 属性树风格）
// 左列：展开箭头 + 图标 + 标签（按 depth 缩进）；右列：行内控件（label/text/checkbox/
//       dropdown/spinbox/color）；底部：Add / Duplicate / Remove / Rename 按钮组。
// 设计要点：
//   * 行数据扁平存储（id/parent_id），可见列表 DFS 重建 —— 与 tree_view 同构
//   * 行内控件复用库内既有控件实例（checkbox/dropdown/text_input/color_picker），
//     网格负责布局、滚动、事件转发与回调聚合；零新第三方依赖
//   * 覆盖 handle_event（control_base 不派发 mouse_wheel），滚动/键盘/文本都走这里
//   * 程序化 set_row_value / select_row / expand_row 不触发回调（回声安全）
//   * 必须作为顶层 scene 控件使用（container/panel 子控件路径会丢 wheel/key/text_input）
//
// API 设计定稿：C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-9d827f1287\
//                T2-property-grid-api-design.md（§3/§4/§5/§6 为签名与行为基准）

#include "../base.h"
#include "../../core/ui_renderer.h"
#include "../../core/ui_event.h"
#include "../../core/font_manager.h"
#include "../../theme.h"
#include "../../utils/color.h"
#include "checkbox.h"
#include "dropdown.h"
#include "button.h"
#include "color_picker.h"
#include "../text_input.h"          // text_input 位于 control/text_input.h（非 model/）
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ui {
namespace control {

// ===== 行类型 / 值类型 / 按钮枚举 =====
// 行类型 = 值列（右列）渲染/交互方式；左列恒为「箭头 + 图标 + 标签」
enum class property_row_kind : uint8_t {
    none     = 0,   // 值列留空（纯分组头，如 rviz「Links」）
    label,          // 只读文本（如 Status: ok / Background Color 的 "48; 48; 48"）
    text,           // 可编辑单行文本（如 Fixed Frame、Robot Description）
    checkbox,       // 复选框（如 Default Light、各 Display 的使能开关）
    dropdown,       // 下拉选择（如 Topic / Color Scheme / Link Tree Style）
    spinbox,        // 数值：文本框 + 上下步进箭头（如 Frame Rate=30、Alpha=0.7）
    color           // 颜色：色块 + 只读 "r; g; b[; a]" 文本 + 点击展开内联取色器
};

// 值的种类（property_value 的标签）
enum class property_value_kind : uint8_t {
    none,         // 无值
    boolean,      // checkbox
    integer,      // 整数 spinbox（如 Frame Rate）
    real,         // 浮点 spinbox（如 Alpha）
    string,       // label / text / dropdown 当前项
    color,        // color 行
    number_list   // 多数值文本，如 rviz「Position = 1.1843; 0.16394; 0.0116」
};

// 底部按钮组（四按钮；本项目目标图只画 Add/Remove/Rename，Duplicate 由 T3 按图隐藏）
enum class property_grid_button : uint8_t { add, duplicate, remove, rename };

// ==============================================================================
// struct ui::control::property_value —— 带标签的值（tagged union，手写）
// 约定：kind 决定取哪个字段；kind 不匹配时 as_* 一律安全回落，绝不抛异常。
// 内联工厂与 as_* 为纯值语义实现，直接放头文件（设计定稿 §3 实现提示）。
// ==============================================================================
struct property_value {
    property_value_kind kind = property_value_kind::none;
    bool                b = false;      // kind == boolean
    long long           i = 0;          // kind == integer
    double              d = 0.0;        // kind == real
    std::string         s;              // kind == string
    color               c{};            // kind == color（ui::color：r/g/b/a 各 uint8_t）
    std::vector<double> nums;           // kind == number_list（x[; y[; z[; w]]]）

    property_value() = default;

    // ===== 工厂（统一 make_*，与 ui::color::from_* 命名区分）=====
    static property_value make_none() { return property_value(); }

    static property_value make_boolean(bool v) {
        property_value p;
        p.kind = property_value_kind::boolean;
        p.b = v;
        return p;
    }
    static property_value make_integer(long long v) {
        property_value p;
        p.kind = property_value_kind::integer;
        p.i = v;
        return p;
    }
    static property_value make_real(double v) {
        property_value p;
        p.kind = property_value_kind::real;
        p.d = v;
        return p;
    }
    static property_value make_string(std::string v) {
        property_value p;
        p.kind = property_value_kind::string;
        p.s = std::move(v);
        return p;
    }
    static property_value make_color(color v) {
        property_value p;
        p.kind = property_value_kind::color;
        p.c = v;
        return p;
    }
    static property_value make_number_list(std::vector<double> v) {
        property_value p;
        p.kind = property_value_kind::number_list;
        p.nums = std::move(v);
        return p;
    }

    // ===== 安全访问：kind 不匹配时返回缺省值，绝不抛异常 =====
    bool is_none() const { return kind == property_value_kind::none; }

    bool as_boolean(bool def = false) const {
        return kind == property_value_kind::boolean ? b : def;
    }
    // 仅 integer 返回；real 不回落为整数，否则返回 def
    long long as_integer(long long def = 0) const {
        return kind == property_value_kind::integer ? i : def;
    }
    // integer 返回 (double)i，real 返回 d，否则 def
    double as_real(double def = 0.0) const {
        if (kind == property_value_kind::real) return d;
        if (kind == property_value_kind::integer) return static_cast<double>(i);
        return def;
    }
    // 非 string 返回静态空串
    const std::string& as_string() const {
        static const std::string empty;
        return kind == property_value_kind::string ? s : empty;
    }
    color as_color(color def = color::transparent()) const {
        return kind == property_value_kind::color ? c : def;
    }
    // 非 number_list 返回静态空 vector
    const std::vector<double>& as_number_list() const {
        static const std::vector<double> empty;
        return kind == property_value_kind::number_list ? nums : empty;
    }

    // ===== 相等（用于「值没变就不触发回调」判断）=====
    bool operator==(const property_value& other) const {
        if (kind != other.kind) return false;
        switch (kind) {
            case property_value_kind::none:        return true;
            case property_value_kind::boolean:     return b == other.b;
            case property_value_kind::integer:     return i == other.i;
            case property_value_kind::real:        return d == other.d;
            case property_value_kind::string:      return s == other.s;
            case property_value_kind::color:       return c == other.c;
            case property_value_kind::number_list: return nums == other.nums;
        }
        return false;
    }
    bool operator!=(const property_value& other) const { return !(*this == other); }
};

// ==============================================================================
// struct ui::control::property_row —— 纯数据行（可拷贝，控件实例不在行内）
// ==============================================================================
struct property_row {
    // ===== 树结构 =====
    int id         = -1;   // 网格内唯一；<0 表示由 add_row 自动分配（分配后回写本字段）
    int parent_id  = -1;   // 父行 id；-1 = 根
    int depth      = 0;    // 层级深度（add_row 时按 parent 链自动维护，调用方通常不填）
    int sort_order = 0;    // 同级排序（升序）；相同则保持插入顺序

    // ===== 左列（标签列）=====
    std::string label;                    // 属性名 / 节点名（如 "Alpha"、"LaserScan"）
    std::string icon;                     // 前缀图标文本（如 "✓"、"◈"、"🗺"），空 = 不画
    color       icon_color = color::transparent();   // 图标色（透明 = 用主题 on_surface_variant）

    // ===== 行为 =====
    property_row_kind kind      = property_row_kind::label;  // 值列类型
    bool is_group   = false;   // 分组节点：左列画展开箭头（无子行时不画箭头，仅缩进）
    bool expanded   = false;   // 展开状态（仅 is_group 有意义）
    bool enabled    = true;    // false = 整行灰显、不响应点击、值列控件 set_enabled(false)
    bool readonly   = false;   // true = 值列只读（label 渲染，不创建编辑器/不响应编辑）

    // ===== 值 =====
    property_value value;                       // 当前值

    // ===== 类型专属元数据 =====
    std::vector<std::string> options;           // dropdown 候选项（顺序即显示顺序）
    double spin_min   = 0.0;                    // spinbox 下限
    double spin_max   = 100.0;                  // spinbox 上限
    double spin_step  = 1.0;                    // spinbox 步进（上/下箭头、滚轮）
    int    spin_decimals = 2;                   // spinbox 显示小数位；value.kind==integer 时按整数格式
    bool   color_allow_alpha = false;           // color 行是否显示 alpha（"r; g; b; a"）

    // ===== 其他 =====
    std::string description;                    // 行说明（本轮只存不画，P2 帮助区用）
    void*       user_data = nullptr;            // 网格不解释、不释放
};

// ==============================================================================
// class ui::control::property_grid
// ==============================================================================
class property_grid : public control_base {
public:
    // ===== 工厂注册（与 scroll_list/tree_view 完全同款）=====
    static constexpr control_type get_static_type() {
        return control_type::property_grid;
    }
    static control_base* create() { return new property_grid(); }

    property_grid();
    ~property_grid() override;

    control_type get_type() const override {
        return control_type::property_grid;
    }

    // ===================== 行数据管理 =====================
    // id < 0 时自动分配（next_id_++）并回写 row.id；返回最终 id（失败返回 -1：parent_id 不存在）
    int  add_row(property_row row);
    // 批量添加：只重建一次可见列表（比逐条 add_row 快）
    void add_rows(const std::vector<property_row>& rows);
    // 递归删除该行及其全部子孙行；选中行被删则清选中；返回是否有删除
    bool remove_row(int row_id);
    void clear_rows();                                   // 清空全部行 + 选中 + 滚动 + 编辑态

    property_row*       find_row(int row_id);            // 不存在返回 nullptr
    const property_row* find_row(int row_id) const;
    size_t row_count() const;
    const std::vector<property_row>& rows() const;       // 扁平原序（非可见序）
    std::vector<int> child_ids(int row_id) const;        // 直接子行 id（按 sort_order）
    int  parent_of(int row_id) const;                    // 不存在返回 -1
    int  depth_of(int row_id) const;                     // 不存在返回 -1
    std::vector<int> visible_row_ids() const;            // 展开后自上而下（逻辑可见，不含滚动裁剪）

    // ===================== 值 / 属性写读（程序化，不触发 on_value_*）=====================
    bool set_row_value(int row_id, const property_value& v);      // 值相同则 no-op
    property_value get_row_value(int row_id) const;               // 不存在返回 make_none()
    bool set_row_label(int row_id, const std::string& label);
    bool set_row_kind(int row_id, property_row_kind kind);        // 重建该行编辑器
    bool set_row_options(int row_id, std::vector<std::string> options);   // dropdown
    bool set_row_enabled(int row_id, bool enabled);
    bool set_row_readonly(int row_id, bool readonly);
    bool set_row_icon(int row_id, const std::string& icon, color icon_color);
    bool set_row_description(int row_id, const std::string& desc);
    // spinbox 元数据（一次给全，避免四次重建）
    bool set_row_spin_range(int row_id, double min_v, double max_v, double step, int decimals);

    // ===================== 选中 =====================
    void select_row(int row_id);     // 程序化：不触发 on_select；行不存在 = 忽略
    void clear_selection();          // 程序化：不触发 on_select
    int  selected_row_id() const;    // 无选中 / 行已删 = -1

    // ===================== 层级展开（详见设计定稿 §5）=====================
    void expand_row(int row_id);
    void collapse_row(int row_id);
    void toggle_row(int row_id);
    void expand_all();
    void collapse_all();
    bool is_expanded(int row_id) const;      // 不存在或非分组 = false
    bool has_children(int row_id) const;

    // ===================== 布局 / 滚动 / 外观 =====================
    void set_row_height(int px);             // 默认 26；只改值，下次布局生效
    int  row_height() const;
    void set_label_width(int px);            // 左列像素宽；<=0 = 自动 max(96, bounds.width/2)
    int  label_width() const;
    void set_indent_size(int px);            // 每层缩进，默认 16
    int  indent_size() const;
    void set_toolbar_visible(bool visible);  // 默认 true
    bool toolbar_visible() const;
    void set_auto_disable_buttons(bool on);  // 默认 true：无选中时自动禁用 duplicate/remove/rename
    void set_scroll_offset(int px);          // clamp 到合法范围
    int  scroll_offset() const;
    void scroll_to_row(int row_id);          // 仅在行完全不可见时滚动
    rect content_rect() const;               // 行区可视矩形（扣除工具栏与滚动条）
    int  visible_row_count() const;
    int  row_at(int x, int y) const;         // 命中行 id；命中工具栏/空白/滚动条 = -1

    // ===================== 底部按钮组 =====================
    void set_button_enabled(property_grid_button b, bool enabled);  // 手动覆盖（auto_disable 关闭时用）
    bool button_enabled(property_grid_button b) const;
    // 逐按钮显隐（默认四键全显；目标图只画 Add/Remove/Rename 时
    // set_button_visible(property_grid_button::duplicate, false）即可）。
    // 隐藏按钮不参与布局均分、不绘制、不响应命中、不参与 auto_disable。
    void set_button_visible(property_grid_button b, bool visible);
    bool button_visible(property_grid_button b) const;
    // 触发与内建按钮**完全相同**的逻辑（使能判断 → 回调），供应用自带按钮复用
    void invoke_action(property_grid_button b);

    // ===================== 内联改名 =====================
    void begin_rename();     // 对 selected_row_id 进入内联改名（左列变 text_input 并获焦）
    void cancel_rename();    // 放弃并还原 label，不触发 on_rename
    bool is_renaming() const;

    // ===================== 回调（类型 + 注册，触发时机见设计定稿 §4）=====================
    using value_handler          = std::function<void(int row_id, const property_value& value)>;
    using select_handler         = std::function<void(int row_id)>;
    using expand_handler         = std::function<void(int row_id, bool expanded)>;
    using add_handler            = std::function<void(int selected_row_id)>;              // 无选中 = -1
    using row_handler            = std::function<void(int row_id)>;                       // duplicate / remove
    using rename_handler         = std::function<void(int row_id, const std::string& new_name)>;
    using rename_request_handler = std::function<void(int row_id)>;                       // 注册后不内联改名

    void set_on_value_changed(value_handler h);
    void set_on_value_commit(value_handler h);
    void set_on_select(select_handler h);
    void set_on_expand_changed(expand_handler h);
    void set_on_add(add_handler h);
    void set_on_duplicate(row_handler h);
    void set_on_remove(row_handler h);
    void set_on_rename(rename_handler h);
    void set_on_rename_request(rename_request_handler h);   // 逃生口：改用应用自己的对话框

    // ===================== control_base 标准接口 =====================
    void update(float delta_time) override;                 // 转发给可见行内 text_input/checkbox（光标闪烁/勾选动画）
    void render(ui_renderer* renderer) override;            // 见设计定稿 §6.4 绘制契约
    bool handle_event(ui_event& e) override;                // 见设计定稿 §6.3 事件契约（必须整体覆盖）

    // 暴露行内控件给 scene 的焦点释放 / TAB 导航（scene.h 的 for_each_child / navigate_focus）
    const std::vector<control_base*>& children() const override;
    std::vector<control_base*>& children() override;
    bool is_focusable() const override { return true; }
    void set_focused(bool focused) override;
    bool is_focused() const override { return focused_; }

    // set_text/get_text 继承自 property_mixin（不绘制，仅存 text_）；
    // T3 装配请用 scene::add_control_model<property_grid>()，
    // 不要用 scene::add_control<property_grid>(...)（它会把参数转发给 set_text）。

private:
    // ===== 行数据 =====
    std::vector<property_row> rows_;          // 扁平存储
    std::vector<int>          visible_rows_;  // 展开后可见行 id（DFS + sort_order）
    int  next_id_ = 1;                        // 自动分配 id 起点

    // ===== 状态 =====
    int  selected_id_   = -1;
    int  hovered_id_    = -1;
    int  scroll_offset_ = 0;
    bool focused_       = false;

    // ===== 行内控件（视图层，与行数据分离）=====
    struct row_editors {
        std::unique_ptr<checkbox>   box;      // kind == checkbox
        std::unique_ptr<dropdown>   combo;    // kind == dropdown
        std::unique_ptr<text_input> field;    // kind == text / spinbox 数字框
        std::unique_ptr<text_input> rename;   // 内联改名临时框（仅 renaming_row_id_ 用）
    };
    std::unordered_map<int, row_editors>          row_editors_;   // 懒创建，行删除时同步销毁
    std::vector<control_base*>                    editors_;       // 所有行内控件平铺（children() 返回）
    std::unique_ptr<color_picker>                 color_picker_;  // 复用库内取色器（零新依赖）
    int  color_editor_row_id_ = -1;             // 当前展开取色器的行（内联编辑子行）
    int  color_dirty_         = false;          // 取色器本轮是否产生过改值（用于松手提交）
    int  renaming_row_id_     = -1;             // 当前内联改名的行
    int  editing_row_id_      = -1;             // 当前获焦的行内输入框所在行（失焦提交用）

    // ===== 底部按钮（复用库内 button，禁用态由本类改配色，见 R4）=====
    std::unique_ptr<button> btn_add_, btn_dup_, btn_del_, btn_ren_;
    int  toolbar_hovered_ = -1;                 // property_grid_button 序号，-1 = 无
    int  toolbar_pressed_ = -1;
    bool button_enabled_[4] = {true, false, false, false};   // 与 property_grid_button 对齐
    bool button_visible_[4]  = {true, true, true, true};     // 逐按钮显隐（Q5 按图隐藏用）
    bool auto_disable_buttons_ = true;
    bool toolbar_visible_ = true;
    bool scrollbar_dragging_ = false;

    // ===== 外观参数 =====
    int row_height_   = 26;
    int label_width_  = 0;                      // <=0 自动
    int indent_size_  = 16;
    int arrow_width_  = 16;                     // 展开箭头列宽
    int icon_width_   = 16;                     // 图标列宽
    int scrollbar_w_  = 8;
    int toolbar_h_    = 34;

    // ===== 回调 =====
    value_handler          on_value_changed_, on_value_commit_;
    select_handler         on_select_;
    expand_handler         on_expand_changed_;
    add_handler            on_add_;
    row_handler            on_duplicate_, on_remove_;
    rename_handler         on_rename_;
    rename_request_handler on_rename_request_;

    bool suppress_callbacks_ = false;           // 程序化回填期间置 true，抑制行内控件回调转发

    // ===== 内部（设计定稿 §3 私有骨架）=====
    void rebuild_visible();                     // DFS 重建 visible_rows_
    void rebuild_editors();                     // 行增删/类型变更后重建 editors_ 平铺表
    void layout_editors();                      // 按当前可见列表与滚动摆放每个编辑器 bounds
    row_editors& ensure_editors(int row_id);    // 懒创建该行编辑器并按 kind 初始化
    void apply_value(int row_id, const property_value& v, bool commit);  // 写值 + 按 suppress 标志发回调
    int  hit_cell(int x, int y, bool* in_value_cell) const;              // 命中行 + 是否落在值列
    void draw_row(ui_renderer* r, int row_id, const rect& row_rect, bool selected, bool hovered);
    void draw_toolbar(ui_renderer* r);
    void draw_scrollbars(ui_renderer* r, int content_h);
    void commit_rename();                       // 内联改名提交（Enter/失焦）
    void close_color_editor();                  // 收起取色器

    // ===== 内部补充（私有实现细节，不属公开 API 面）=====
    int  effective_label_width() const;         // label_width_ <=0 时的自动宽度
    rect toolbar_rect() const;                  // 底部按钮组区域
    rect value_cell_rect(const rect& row_rect) const;   // 行的值列单元格
    rect row_rect_of(int row_id) const;         // 由可见序号推出行矩形（不可见返回空 rect）
    int  visible_index_of(int row_id) const;
    int  button_index_at(int x, int y) const;   // 工具栏内按钮序号，-1 = 无
    rect button_rect(int idx) const;            // 按钮矩形（按可见按钮均分；不可见返回空 rect）
    button* button_ptr(int idx);                // 序号 → 按钮实例
    void clamp_scroll();
    void refresh_button_states();               // auto_disable 时按选中刷新四按钮使能
    void sync_editor(int row_id);               // 程序化把 row.value 推给该行编辑器（suppress）
    void destroy_editors(int row_id);           // 销毁该行编辑器并重建平铺表
    text_input* focused_field() const;          // 当前获焦的行内输入框（无则 nullptr）
    void apply_field_value(int row_id, bool commit);   // 读输入框文本 → 写值/发回调
    void step_spin(int row_id, int dir);        // spinbox 步进（dir = ±1）
    void open_color_editor(int row_id);         // 展开内联取色器
    void finish_color_edit();                   // 松手：取色器改值会话提交
    dropdown* open_dropdown() const;            // 当前展开的下拉（无则 nullptr）
    bool handle_grid_key(ui_event& e);          // 网格级键盘导航
    void track_focus();                         // 检测行内输入框失焦 → 提交
    void draw_row_value(ui_renderer* r, const property_row& row, const rect& cell, bool selected);
};

} // namespace control
} // namespace ui
