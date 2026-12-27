/**
 * @file communication_module.hpp
 * @brief 进程通信模块主入口
 * 
 * 包含所有进程通信相关类的统一入口
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include "communication.hpp"
#include "process_pipe.hpp"
#include "shell.hpp"
#include "whisper/whisper_wrapper.hpp"
#include "docker/docker_ipc.hpp"

namespace comm {

// 类型别名，方便使用
using Communication = Communication;
using ProcessPipe = ProcessPipe;

}
