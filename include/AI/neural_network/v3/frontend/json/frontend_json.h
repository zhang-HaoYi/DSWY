// frontend_json.h - V3 JSON 前端：NetworkConfig → 规范化 IR（T3）
//
// 职责与边界：
// - **复用 v1 JSON 语法解析**（ConfigParser::parse_json），不重写 JSON 语法、
//   不修改 v1 解析器；
// - 把解析结果（NetworkConfig）**迁到 IR**：复用 T2 lower_network_config 的
//   v1 等价语义（端口序 input_index、outputs 收集镜像 forward_dag、图输入命名），
//   再做 T3 的 canonicalize（命名/顺序规范化，两前端同 hash 的根）；
// - 不直接喂 DAGBuilder（T2 过渡件 lower.h 保留给 T2 测试；T3 测试走本前端）。
//
// 文件读取使用 std::filesystem::path（Windows 宽字符路径）⇒ 中文/宽路径可用；
// v1 ConfigParser 只接受 JSON 文本，故由本模块负责读文本。
//
// 错误码（compile.h 注释表 / compile.md 错误码表登记）：
//   V3C1019 JSON 文本解析或 NetworkConfig→IR 搬运失败（细节含 V3L*）

#pragma once

#include <filesystem>
#include <string>

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/v3/frontend/frontend.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::frontend {

// 已解析的 NetworkConfig → IR（含 canonicalize）。
mylib::result<FrontendResult> lower_json_config(const NetworkConfig& cfg,
                                                FrontendDiagnostics* diag = nullptr);

// JSON 文本 → IR（v1 ConfigParser::parse_json 解析语法）。
mylib::result<FrontendResult> lower_json_text(const std::string& text,
                                              FrontendDiagnostics* diag = nullptr);

// JSON 文件 → IR（宽路径读取；文件不存在 / 解析失败均确定性失败）。
mylib::result<FrontendResult> lower_json_file(const std::filesystem::path& path,
                                              FrontendDiagnostics* diag = nullptr);

}  // namespace AI::neural_network::v3::frontend
