#pragma once
// MCP stdio 服务入口
// newline-delimited JSON-RPC 2.0：从 stdin 读一行、向 stdout（已改道的 saved fd）写一行应答
// stdout 纪律：run_mcp_server() 最先做 fd 级 stdout 改道，之后才构造 ToolExecutor，
// 保证 print() 写 std::cout 的日志全部落 stderr，协议流零污染。
int run_mcp_server();
