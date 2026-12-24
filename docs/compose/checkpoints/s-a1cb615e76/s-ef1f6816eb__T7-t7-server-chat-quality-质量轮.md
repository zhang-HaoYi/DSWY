# T7-t7-server-chat-quality-质量轮

生成时间：2026-12-23T12:14:14.957Z
> 会话：s-ef1f6816eb

## 本轮目标
T7（Server页+Chat页）质量轮只读审查：对照 frontend.md/v1_api.md/server.md/task.md 与 tui.md §12 逐项核协议与轮询纪律、键位与退出语义、C1/C7/C10 与 STANDARDS 条款，并独立复跑构建与 ctest（不复用实现轮证据）。

## 变更文件
- 审查 examples/灵枢/src/ui/tui_page_chat.cpp（协议面）：请求体 tui_chat_build_body 与 roles/run_chat.cpp:57-83 逐字段同构（model/messages/stream:true/max_tokens/chat_template_kwargs.enable_thinking=false）；SSE 走 comm::llama::make_stream_socket_transport（tui_page_chat.cpp:298-299），grep examples/灵枢/src/ui 无 http_client include；v1_auth=1 经 ctl_usable 读 lingshu.ctl 附 Bearer（:277-294，C11）；成功轮才进历史并按轮数+字符预算裁剪（finish_success :219-237 → tui_chat_trim_history，C12），失败轮不进历史；模型清单走 forward_command cmd=list + tui_page_parse_model_names（:350-385）；发送前 probe_health 降级（:251-258）；结论：无协议缺陷
- 审查 examples/灵枢/src/ui/tui_page_model_server.{h,cpp}：端点表 6 行子集与 server.md 第1章逐行一致（:499-509）；R/S/X/C 分别接 ctl_usable+probe_health 一次性回读 / spawn_self_server+wait_until_ready(50x100ms) / request_shutdown+500ms 收口回读 / forward_command cmd=list（:117-216）；grep 确认无 GET /api/task 调用、无 log/ 读取、无轮询（/api/task 仅出现在注释与端点表数据行 :503）；Server Logs 标题注明「降级：后端无日志端点」（:395）；按钮置灰：启动 healthy 置灰、停止非 healthy 置灰（:317-324）与 tui.md §12.1 一致；结论：轮询纪律符合 2026-12-23 新裁定，无行为缺陷
- 审查键位与状态条：tui_chat_key_action 经 is_non_text_key 排除 Ctrl 码页 0x0200-0x021F，测试断言 Ctrl+H/I/J/M/V 与鼠标折键 ignore（test:281-286）；数字键对话页按文本消费（chat key>=32 → edit，test:476-477 与 tui.md:499 一致）、服务页不消费（test:340-341）；kTuiProbeEntryOk 入口探活口径未改（lingshu_tui_pages.cpp:408 与 git show HEAD 一致）
- 审查退出语义：TuiChatState/TuiServerState 均 new 后不释放（tui_page_chat.cpp:103-106、tui_page_model_server.cpp:81-84），流式单轮 120000ms 超时（:53，与 run_chat.cpp:35 同值），工作线程只写加锁的泄漏态对象，退出路径无悬垂静态析构竞争（已记入 tui.md §12.2 已知限制）
- 审查文档同步与注释禁令：frontend.md +17/-0 新增 §3.3 六行接缝表与 Server Logs/不轮询/C1 口径；tui.md 新增 §12（TOC+§9.1 行+12.1/12.2/12.3），§12.3 人工验收恰 8 行（tui.md:508-515）；examples/灵枢/README.md 单测清单追加本任务测试；6 个新文件状态机扫描注释禁令（反引号/**/emoji）0 命中，LINGSHU_BUILD_UI 仅出现在注释、无条件编译，include 无 Window/declarative/sidebar/dock/toolbar、无 window:: 引用
- 问题1（文档口径）：tui_page_model_server.h:13-14 与 tui.md:459 称本页「只做按键触发的一次性状态回读」，但 tui_page_model_server.cpp:260-276 ensure_initialized 在首帧自动 submit_action(refresh)（非按键触发），tui.md §12.1 亦未记首帧回读——属文档/注释表述与代码不符（行为仍为一次性、无任何轮询）
- 问题2（注释自相矛盾）：tests/ling_shu/test_lingshu_tui_server_chat.cpp:10-11 文件头称「…与数字键一律不消费（交全局兜底）」，同文件 :476-477 断言对话页 on_key_('1') 返回 true（数字键按文本消费），与 tui.md:499 口径相反
- 问题3（交叉引用失效）：tests/ling_shu/test_lingshu_tui_server_chat.cpp:16 写「真实对话往返与启停操作归人工验收…见 tui.md 第 9 章」，但 tui.md §9.2 人工验收清单无 T7 条目，T7 八行清单在 §12.3（tui.md:504-515）

## 关键决策
（无）

## 验证方式与结果
独立复跑（未复用实现轮证据）：构建前 Get-CimInstance Win32_Process 查 cmake/ninja/make/cl/link/MSBuild 无活跃进程（CHECK_DONE 空列表）→ build 工具执行 cmake --build build --config Debug --target test_lingshu_tui_server_chat ling_shu 退出码 0（产出 build/tests/Debug/ling_shu/test_lingshu_tui_server_chat.exe 与 build/bin/Debug/灵枢/ling_shu.exe）→ ctest --test-dir build -C Debug -R lingshu --output-on-failure 退出码 0：100% tests passed, 0 failed out of 30（test_lingshu_tui 24/30 Passed、test_lingshu_tui_pages 27/30 Passed、test_lingshu_tui_server_chat 30/30 Passed 0.03s；含 resource/run/task 等非 TUI 用例本轮全绿）→ 直接运行测试可执行文件 18 tests ran / PASSED 18 / EXIT=0；静态核验：http_client 0 命中、LINGSHU_BUILD_UI 仅注释、/api/task 无调用、kTuiProbeEntryOk 与 HEAD 一致、注释禁令 0 命中、手册链接目标（frontend.md/v1_api.md/server.md/task.md/primitives.md）均存在

## 未完成项
- 3 处文档/注释口径问题待修复轮处理（问题1 首帧回读表述、问题2 测试文件头数字键表述、问题3 人工验收交叉引用指向 §12.3）
- tui.md §12.3 八行人工验收未跑（需真实控制台与后端）：离线展示/启动/停止/命令通道/对话往返/后端已死/翻页/模型切换
- LINGSHU_BUILD_UI=ON 独立构建树本轮未跑（本任务未触碰该宏，仍归 T8）
- 与 T5 下载覆盖层 Ctrl+D 同屏开合未在同一控制台实测

## 遗留风险
- 三处问题均为文档/注释表述类，协议、行为、测试无缺陷；若按「只做按键触发」字面修代码（去掉首帧回读）会让健康后端首帧误显探活:不可达，建议改文档/注释补「首帧自动回读一次」而非改行为
- 对话与启停在分离工作线程、退出不等待在途请求：窗口期依赖状态对象只分配不释放 + 120s 流式超时兜底，进程退出即终止线程（已记 tui.md §12.2 已知限制）
- forward_command 固定读超时：后端 hang 时一次按键会被占住至超时（本地健康后端毫秒级）

## 下一步建议
修复轮修正 3 处文档/注释口径 → 复跑 ctest -R lingshu 30/30 复验 → 转 T8 最终质量轮；人工验收 tui.md §12.3 八行交用户
