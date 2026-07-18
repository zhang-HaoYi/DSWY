/**
 * @file communication_module.hpp
 * @brief 进程通信模块主入口
 * 
 * 包含所有进程通信相关类的统一入口
 */

#pragma once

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
