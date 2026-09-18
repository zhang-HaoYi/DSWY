#pragma once
// ============================================================================
// @file app.h
// @brief 灵枢 · 应用组装层
// ----------------------------------------------------------------------------
// 负责窗口创建（自绘标题栏）、顶部导航、视图路由与整体布局重排。
// ============================================================================

#include "ling_shu/api.h"
#include "views.h"

namespace ling_shu {

class app {
public:
    // 初始化主题 / 服务 / 窗口与全部视图；失败返回 false
    bool initialize();

    // 主循环（事件 → 布局维护 → 渲染），窗口关闭后返回
    void run();

private:
    // 组装顶部导航（Logo + 5 Tab + 右侧动作区），返回导航控件集合
    void build_nav();

    // 切换到指定视图（0=对话 1=任务 2=Claw 3=技能 4=知识库）
    void switch_view(int index);

    // 全量重排（窗口客户区 w×h）
    void relayout_all(int w, int h);

    // IME 候选窗位置跟随对话输入框
    void update_ime_rect();

    services svc_;                 // 服务集合（stub，含 AI 接入点）
    ui::window_id wid_{};          // 窗口 id
    int width_ = 1280, height_ = 800;

    // ---- 导航控件 ----
    ui::control::panel* nav_bg_ = nullptr;         // 导航底板
    std::vector<ui::control::button*> nav_tabs_;   // 5 个视图 Tab
    std::vector<ui::control::button*> nav_actions_;// 通知 / 设置
    ui::control::button* avatar_btn_ = nullptr;

    // ---- 视图 ----
    chat_area chat_area_, task_area_, claw_area_;
    task_view_extras task_extras_;
    std::vector<std::unique_ptr<view_host>> views_;
    int active_view_ = 0;
};

} // namespace ling_shu
