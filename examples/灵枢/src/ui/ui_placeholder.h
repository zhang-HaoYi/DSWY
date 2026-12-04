/**
 * @file ui_placeholder.h
 * @brief 下阶段声明式窗口 UI 的接入点占位声明
 *
 * 只在 LINGSHU_BUILD_UI=ON 时由 CMake 收录 ui_placeholder.cpp 参与编译；
 * OFF 构建不编译该 TU，调用点（roles/role_launcher.cpp）以 LINGSHU_BUILD_UI
 * 条件编译包住，因此 OFF 链接期不会引用本声明。
 *
 * 填充点：下阶段的窗口 UI 在此函数之后接入（声明式窗口 UI 的初始化与消息循环）。
 */

#pragma once

namespace lingshu {

/// UI 占位接口：当前为空实现，仅打印一行占位说明
void enter_ui_placeholder();

} // namespace lingshu
