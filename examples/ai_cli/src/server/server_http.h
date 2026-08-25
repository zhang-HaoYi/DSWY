/**
 * @file server_http.h
 * @brief ai-cli 服务端：HTTP 路由、AI 模拟接口与服务器生命周期
 *
 * 职责拆分（从 main.cpp 上移）：
 *   - 响应辅助（JSON/错误/静态文件/MIME）
 *   - 静态资源与 AI 模拟接口路由（status/vision/chat/tts/logs）
 *   - 训练任务路由（POST /tools/train_models、GET /tools/train_models_log）
 *   - 系统信息接口（GET /api/sysinfo）
 *   - run_server：启动 HTTP 服务、注册日志回调、启停系统采集、优雅退出
 */

#pragma once

#include <cstdint>

namespace app {

/// 服务端唯一入口：监听 port，阻塞直至收到退出信号或 /shutdown
int run_server(uint16_t port);

}  // namespace app