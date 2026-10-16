#pragma once
// 三区终端客户端入口
// 左：list_view 工具列表（格式徽标）；右上：选中工具 call_word 的人读渲染（pretty 行，固定高度可滚动）；
// 右下：text_input 命令行（纯 JSON 或 key=value 双格式）+ console_output 结果回显。
// 启动先画 spinner 加载占位，ToolExecutor 构造完成后填充列表，避免构造期假死。
int run_ui_app();
