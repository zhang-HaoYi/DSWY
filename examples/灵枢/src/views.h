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
    ui::control::button*     model_btn = nullptr;   // 模型选择器
    ui::control::button*     send_btn = nullptr;    // 发送按钮
    ui::control::label*      notice_label = nullptr;// 【AI 接入点】提示条

    // ---- 消息气泡（动态生成）----
    struct bubble {
        ui::control::model* panel_m = nullptr; // 气泡底板
        ui::control::model* sender_m = nullptr;// 发送者名
        ui::control::model* body_m = nullptr;  // 正文
        ui::control::model* time_m = nullptr;  // 时间
        bool from_user = false;
    };
    std::vector<bubble> bubbles;

    // ---- 布局参数（relayout 时计算并缓存）----
    int area_x = 0, area_y = 0, area_w = 0, area_h = 0;

    // 发送回调：接入点；返回 false 表示 stub 未接入（显示提示条）
    std::function<bool(const std::string&)> on_send;

    // 宿主场景（build 时捕获，气泡动态挂载用）
    ui::scene* scene_ref = nullptr;

    // 组装控件。toolbar_texts 为工具栏按钮文案；placeholder 输入提示；
    // model_name 模型选择器文案；scene 托管所有控件所有权。
    void build(ui::scene& sc,
               const std::vector<std::string>& toolbar_texts,
               const std::string& placeholder,
               const std::string& model_name,
               std::function<bool(const std::string&)> send_handler);

    // 追加一条消息气泡（用户/助手样式区分）
    void append_message(const chat_message_info& msg);

    // 在区域 (x,y,w,h) 内布局
    void relayout(int x, int y, int w, int h);

    // 气泡总数（供测试/调试）
    size_t bubble_count() const { return bubbles.size(); }

private:
    void layout_bubbles();
    void trim_bubbles(ui::scene& sc);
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
