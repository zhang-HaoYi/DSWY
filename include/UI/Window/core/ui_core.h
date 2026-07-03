#pragma once

// WindowUI 核心层统一入口
// 包含所有核心接口和类型定义

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "ui_types.h"
#include "ui_event.h"
#include "ui_renderer.h"
#include "ui_device.h"
#include "ui_context.h"
#include "font_manager.h"
#include "style.h"

namespace ui {

    // WindowUI 版本信息
    static constexpr int version_major = 2;
    static constexpr int version_minor = 3;
    static constexpr int version_patch = 0;

    // 版本字符串
    inline std::string get_version_string() {
        return std::to_string(version_major) + "." + 
               std::to_string(version_minor) + "." + 
               std::to_string(version_patch);
    }

}
