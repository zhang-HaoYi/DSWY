#pragma once
// ============================================================================
// @file views.h
// @brief 灵枢 · 视图层构建
// ----------------------------------------------------------------------------
// 五个视图（对话 / 任务 / Claw / 技能 / 知识库）的控件组装与布局。
// 视图内不直接构造业务数据 —— 全部通过 ling_shu::services 接口取数；
// 空数据渲染为空态提示，标注【AI 接入点】的位置等待接入。
// ============================================================================

#include <functional>
#include <string>
#include <vector>

#include "UI/Window/scene.h"
#include "UI/Window/control/base.h"
#include "ling_shu/api.h"
#include "model_selector.h"

namespace ling_shu {

// ============================================================================
// 视图宿主：收集一个视图内的控件，支持整体可见性切换与布局重排
// ============================================================================
struct view_host {
    std::vector<ui::control::control_base*> controls;  // 参与可见性切换 / 布局的控件
    std::vector<ui::control::model*>  dynamic;   // 动态气泡等（所有权在 scene）

    // 切换视图可见性
    void set_visible(bool visible);

    // 内容区重排（w/h 为窗口客户区尺寸），由各视图构建时注入
    std::function<void(int, int)> relayout;
    virtual ~view_host() = default;
};

// ============================================================================
// 通用聊天区：消息面板 + 工具栏 + 输入行（对话 / 任务 / Claw 复用）
// ============================================================================
struct chat_area {
    // ---- 控件 ----
    ui::control::panel*      msg_bg = nullptr;      // 消息区背景
    ui::control::label*      empty_label = nullptr; // 消息区空态提示
    std::vector<ui::control::button*> toolbar_btns; // 附件/代码/搜索 等
    ui::control::panel*      input_bg = nullptr;    // 输入区背景
    ui::control::text_input* input = nullptr;       // 输入框
    ui::control::button*     model_btn = nullptr;   // 模型选择器（向后兼容：指向 model_sel->trigger_btn）
    ui::control::button*     send_btn = nullptr;    // 发送按钮
    ui::control::label*      notice_label = nullptr;// 【AI 接入点】提示条

    // ---- 模型选择器 + 思考中指示器 ----
    model_selector*          model_sel = nullptr;   // 模型选择器（下拉+弹窗）
    std::string              current_model_;        // 当前选中模型
    ui::control::label*      thinking_label = nullptr; // 思考中提示
    bool                     is_thinking = false;   // 是否正在等待回复

    // ---- 思考开关（输入框上方工具栏，控制模型是否输出思考链）----
    ui::control::button*     thinking_btn = nullptr;   // "思考"切换按钮
    bool                     thinking_enabled = true;  // 当前是否启用思考

    // ---- 消息气泡（动态生成）----
    struct bubble {
        ui::control::model* panel_m = nullptr; // 气泡底板
        ui::control::model* sender_m = nullptr;// 发送者名
        // 思考折叠头（按钮，点击展开/折叠；无思考内容时隐藏）
        ui::control::model* reasoning_header_m = nullptr;
        std::string reasoning_full;            // 思考全文（折叠切换时重建行）
        bool reasoning_collapsed = false;      // 是否折叠（新气泡跟随上一气泡）
        // 思考过程行（灰色小字，流式气泡专用；普通气泡为空；
        // 折叠时仅保留最后 4 行）
        std::vector<ui::control::model*> reasoning_lines;
        // 正文行（label 未实现 word_wrap，长消息按宽度预折行为多行 label，
        // 气泡高度随之扩大）
        std::vector<ui::control::model*> body_lines;
        ui::control::model* time_m = nullptr;  // 时间
        bool from_user = false;
    };
    std::vector<bubble> bubbles;
    bubble*             streaming_bubble = nullptr; // 当前流式气泡（结束后置空）

    // ---- 布局参数（relayout 时计算并缓存）----
    int area_x = 0, area_y = 0, area_w = 0, area_h = 0;

    // 发送回调：接入点；返回 false 表示 stub 未接入（显示提示条）
    std::function<bool(const std::string&)> on_send;

    // 宿主场景（build 时捕获，气泡动态挂载用）
    ui::scene* scene_ref = nullptr;

    // 组装控件。toolbar_texts 为工具栏按钮文案；placeholder 输入提示；
    // model_name 模型选择器文案；scene 托管所有控件所有权。
    // show_thinking_toggle：是否在工具栏追加"思考"开关按钮（仅对话视图启用）
    void build(ui::scene& sc,
               const std::vector<std::string>& toolbar_texts,
               const std::string& placeholder,
               const std::string& model_name,
               std::function<bool(const std::string&)> send_handler,
               bool show_thinking_toggle = true);

    // 追加一条消息气泡（用户/助手样式区分）
    void append_message(const chat_message_info& msg);

    // ---- 流式气泡：发送时创建占位，增量到达时整体重建行，结束后定型 ----
    void begin_stream_bubble();   // 创建空的助手流式气泡（UI 线程调用）
    // 用累积全文刷新流式气泡（reasoning=思考过程，content=真实回复；UI 线程调用）
    void update_stream_bubble(const std::string& reasoning, const std::string& content);
    void end_stream_bubble();     // 定型：填时间、解除流式指针
    void cancel_stream_bubble();  // 移除未完成的流式气泡（改走普通错误气泡时用）

    // ---- 消息区滚动：气泡限制在消息区内，滚轮滚动，新消息自动钉底 ----
    // wheel_y 为原始滚轮值（同 scroll_list 语义）；内容未溢出时不消费
    bool scroll_wheel(int wheel_y);
    void scroll_to_bottom();      // 追加/流式更新后调用，钉在最新消息

    // ---- 思考折叠切换：按气泡底板指针定位气泡并翻转折叠态 ----
    void toggle_reasoning(ui::control::model* panel_m);

    // 在区域 (x,y,w,h) 内布局
    void relayout(int x, int y, int w, int h);

    // 控制所有聊天控件（含气泡）的显示/隐藏
    // 切换视图时调用：离开聊天 → false，回到聊天 → true
    void set_all_visible(bool visible);

    // 气泡总数（供测试/调试）
    size_t bubble_count() const { return bubbles.size(); }

private:
    // 消息区滚动状态（气泡用 msg_scroll_ 偏移布局，clip 限制在消息区内）
    int msg_scroll_ = 0;   // 滚动偏移（0=内容顶部，增大=向下看）
    int content_h_  = 0;   // 气泡内容总高（layout_bubbles 计算）
    void layout_bubbles();
    void trim_bubbles(ui::scene& sc);
    void rebuild_reasoning_lines(bubble& b);         // 按折叠态重建思考行
    void apply_msg_clip(ui::control::model* m);      // 给气泡控件设消息区裁剪
};

// ============================================================================
// 视图构建函数（每个返回对应 view_host，控件所有权挂到 scene）
// ============================================================================

// 对话视图：左会话侧栏 + 右聊天区
view_host build_chat_view(ui::scene& sc, const services& svc, chat_area& area);

// 任务视图：左任务树 + 中任务聊天区 + 右工作区面板（变更/上下文/任务三页）
struct task_view_extras {
    ui::control::panel* ws_panel = nullptr;      // 工作区底板
    std::vector<ui::control::button*> ws_tabs;   // 变更/上下文/任务 Tab
    // 三个页面各自的控件组（切 Tab 时整体显隐）
    std::vector<ui::control::control_base*> page_changes;
    std::vector<ui::control::control_base*> page_context;
    std::vector<ui::control::control_base*> page_tasks;
    ui::control::label* empty_changes = nullptr; // 变更空态
    ui::control::label* empty_tasks = nullptr;   // 任务清单空态
    std::vector<ui::control::label*> stat_labels; // 上下文用量（空态文案）
};
view_host build_task_view(ui::scene& sc, const services& svc, chat_area& area,
                          task_view_extras& extras);
// 工作区 Tab 切换（供按钮回调调用）
void switch_ws_tab(task_view_extras& extras, int index);

// Claw 视图：状态栏 + 全宽聊天区
view_host build_claw_view(ui::scene& sc, const services& svc, chat_area& area);

// 技能视图：标题 + 筛选行 + 卡片网格（数据驱动，当前空态）
view_host build_skills_view(ui::scene& sc, const services& svc);

// 知识库视图：左分类导航 + 右条目列表
view_host build_kb_view(ui::scene& sc, const services& svc);

} // namespace ling_shu
