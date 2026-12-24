# T7-server-chat-pages-实现轮

生成时间：2026-12-23T11:51:02.065Z
> 会话：s-ef1f6816eb

## 本轮目标
T7 实现轮：新增模型服务页与对话页并接入五页框架——Server=状态回读/端点表/启停/Server Logs 降级，Chat=v1 真对话流式与错误降级；协议纯逻辑配 DEBUG_TEST 注册 CTest；tui.md、frontend.md、README 同轮同步。

## 变更文件
- examples/灵枢/src/ui/tui_page_common.h（新）：两页共用纯函数 tui_page_wrap（按显示宽度折行、显式换行、空行保留）、tui_page_window_start（滚动窗口起点钳制）、tui_page_parse_model_names（cmd=list 的 data.models 解析）
- examples/灵枢/src/ui/tui_page_chat.h/.cpp（新）：对话页静态自注册（focusable=true）；版面 = 1 行页头 + 消息流（折行四级配色渲染 + PageUp/Down 与方向键翻页 + 滚动条）+ 库件 text_input 输入框（Ctrl+V 粘贴）；协议纯函数 tui_chat_build_body / tui_chat_classify_payload / tui_chat_extract_delta / tui_chat_trim_history / tui_chat_max_tokens / tui_chat_layout / tui_chat_key_action；请求在分离工作线程：probe_health 探活降级（后端未启动给人读原因）→ load_runtime_params 推 max_tokens 与历史预算 → POST /lingshu/v1/chat/completions stream:true + chat_template_kwargs.enable_thinking=false → make_stream_socket_transport 逐事件读 SSE（C8 禁 http_client）→ 增量追加当轮助手行 → 事件边界收口（不等 EOF）→ 成功轮进前端内存滑窗并按轮数/字符预算裁剪（C12），失败轮走 [本轮失败] 错误行并累计提示；v1_auth=1 时附 ctl Bearer（C11）；模型清单首帧与 Ctrl+R 异步走 forward_command cmd=list，Ctrl+P/N 切模型
- examples/灵枢/src/ui/tui_page_model_server.h/.cpp（新）：模型服务页静态自注册（focusable=true）；版面 = 2 行状态块（tui_server_status_line 探活标签+原因+ctl 结果、draw_button pressed 路径键位按钮 刷新R/启动S/停止X/命令C 且按探活状态置灰）+ primitives::draw_table 端点表（server.md 第1章六行子集，数据行数=块高-3）+ Server Logs 只读记录（时间戳、折行、翻页、滚动条）；操作在分离工作线程：R=ctl_usable+probe_health 一次性回读（不轮询）、S=spawn_self_server+wait_until_ready(50x100ms)+回读、X=request_shutdown(/admin/shutdown)+500ms 收口回读、C=forward_command cmd=list 回显业务码与已安装模型条数；port=0 同步记日志不起线程
- examples/灵枢/CMakeLists.txt：LINGSHU_SOURCES 追加 tui_page_common.h、tui_page_chat.h/.cpp、tui_page_model_server.h/.cpp 五行（即时重读当前内容后靶向插入，未动伙伴行）
- tests/ling_shu/test_lingshu_tui_server_chat.cpp（新，18 用例）：折行/滚动窗口/模型清单解析、v1 请求体契约、SSE 分类与增量抽取、历史裁剪、max_tokens、两页布局（含退化高度与窄宽度）、键位分派（全局键与 Ctrl+H/I/J/M 与鼠标折键不消费）、端点表与表格行数、探活标签与状态行、注册表与离线绘制按键烟雾（port=0 零网络零线程）
- tests/ling_shu/CMakeLists.txt：追加 test_lingshu_tui_server_chat 独立目标（sources 含两页 cpp + lingshu_tui_pages.cpp + RUN_PARAMS/FRONTEND/ctl_file，DEPENDS parser file id network communication_git communication_llama ui_terminal debug_test）并 add_dependencies 并入 test_ling_shu（末尾靶向插入）
- docs/开发手册/examples/灵枢/tui.md：目录新增第 12 章、§9.1 测试表新增 test_lingshu_tui_server_chat 行、新增 §12（12.1 模型服务页版面/操作接缝/三条边界降级、12.2 对话页版面/协议面表/页内键位表/四条已知限制、12.3 人工验收补充 8 行）
- docs/开发手册/examples/灵枢/frontend.md：目录新增 3.3、新增 §3.3 TUI 页面接缝表（probe_health/spawn_self_server/request_shutdown/forward_command/transport/ctl_usable 六行）与 Server Logs 降级、不自建 /api/task 轮询、C1 检查面说明
- examples/灵枢/README.md：单测清单追加 test_lingshu_tui_server_chat（靶向插入，未动其它条目）

## 关键决策
（无）

## 验证方式与结果
构建（build/ VS Debug）：cmake --build build --config Debug --target test_lingshu_tui_server_chat ling_shu 通过；每次构建前用 Get-CimInstance Win32_Process 查 cmake/ninja/make/cl/link/MSBuild，全程 NO_ACTIVE_BUILD 无争用；ctest --test-dir build -C Debug -R lingshu --output-on-failure -> 100% tests passed, 0 failed out of 30（含必过的 test_lingshu_tui、test_lingshu_tui_pages 与新增 test_lingshu_tui_server_chat 18 用例 0.41s；resource/task 等非 TUI 用例本轮全绿无偶发）；C7 grep：examples/灵枢/src/ui 的 include 无 Window/declarative/sidebar/dock/toolbar 路径、无 window:: 引用，LINGSHU_BUILD_UI 只出现在注释；注释禁令 grep：6 个新文件反引号 0 命中、双星号仅 /** Doxygen 头注与 char** 参数（代码）；ling_shu --help 冒烟正常输出（静态自注册不崩）；手册同轮同步已核对（tui.md TOC/§9.1/§12、frontend.md TOC/§3.3、README 单测清单）

## 未完成项
- 真实控制台人工验收未做：对话往返、启停回读、消息流与日志翻页、离线展示（本执行环境 stdin 非控制台），已落 tui.md §12.3 八行清单转人工
- LINGSHU_BUILD_UI=ON 独立构建树未跑：本任务未触碰该宏与 ui_placeholder，仍由既有 noui_gate_on 回归 ON 编译链
- 与 T5 下载覆盖层（Ctrl+D）的联调仅按口径分工核对，未在同一控制台实测两者同时开合

## 遗留风险
- 对话与启停跑在分离工作线程：TUI 退出不等待在途请求（页面状态对象只分配不释放，规避退出期与在途写入竞争），单轮由 120s 流式超时兜底；进程退出即终止线程
- 模型清单与状态回读是一次性调用不轮询：后端 hang 时 forward_command 固定 10s 读超时会占住一次按键（本地健康后端为毫秒级）
- draw_table 行分隔线与内容行同格（primitives.md 第 4.4/5.2 节已知几何）：表头与数据行后画并按列宽补空格盖线，窄宽度下长路径会被截断
- 页内输入框为库件 text_input：raw 模式下中文输入法不可直接组字（库件既有限制），中文靠 Ctrl+V 粘贴；数字键按文本消费，切页需先 Esc/Tab 回导航
- 与 T5/T6 同轮并行：examples/灵枢/CMakeLists.txt、tests/ling_shu/CMakeLists.txt、tui.md 三个会被多方触碰的文件均为即时重读 + 最小靶向插入，未整段重写

## 下一步建议
T7 质量轮独立复跑（重建 + ctest -R lingshu + C7/注释禁令 grep 复验 + tui.md/frontend.md 逐项比对）；人工验收 tui.md §12.3；随后进入 T8 最终质量轮统一验收
