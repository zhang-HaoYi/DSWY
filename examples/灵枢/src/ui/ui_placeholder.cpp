/**
 * @file ui_placeholder.cpp
 * @brief UI 占位接口空实现（仅 LINGSHU_BUILD_UI=ON 参与编译）
 *
 * 本轮不实现任何窗口本体（方案 §3 明确不做），只留开关与接口，
 * 保证 ON / OFF 两配置都能编译绿（约束 C4）。
 * 本文件是退出路径的一部分，只用 std::cout，不走 MES。
 */

#include "ui/ui_placeholder.h"

#include <iostream>

namespace lingshu {

void enter_ui_placeholder() {
    std::cout << "[阶段占位] LINGSHU_BUILD_UI=ON：窗口 UI 占位接口（下阶段声明式"
                 "窗口 UI 的接入点），本轮无窗口本体，随后退出。"
              << std::endl;
}

} // namespace lingshu
