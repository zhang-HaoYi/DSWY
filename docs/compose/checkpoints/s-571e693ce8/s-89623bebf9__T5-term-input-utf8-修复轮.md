# T5-term-input-utf8-修复轮

生成时间：2026-12-12T04:39:00.255Z
> 会话：s-89623bebf9

## 本轮目标
真实控制台中文 IME 卡死的修复前只读诊断：逐环节回读输入链（读取 API→translate→text_input→interactive_menu→model ui_session 接线），定位无头测试测不出的残余断点

## 变更文件
- 无（只读诊断，未改任何源码/CMake/测试，未构建）

## 关键决策
（无）

## 验证方式与结果
回读原文（非摘要）：实现轮检查点 docs/compose/checkpoints/s-571e693ce8/s-6b2f9669a0__T5-term-input-utf8-实现轮.md 全文35行 + 质量轮检查点 %TEMP%/dsh-checkpoints/s-89623bebf9/T5-term-input-utf8-质量轮.md；当前 T5 diff（terminal_ui.h translate_record/translate_key 改 UnicodeChar+dwControlKeyState、text_input.h kPasteKey 拦截+守卫 initialize）；方案 T5 条目与 q15 两项裁定原文（plans/2026-12-11-examples-model-接班yolov8-demo.md:71-74,148-160）；STANDARDS §8:271-273 原文。输入链全文回读：terminal_ui.h（enable_raw_mode:214-243、poll_event_nowait:286-298、read_key:335-353、PeekConsoleInput/ReadConsoleInput:380-404、translate_record:412-450、translate_key:474-504）、text_input.h（handle_key:109-132、run:174-254、paste_clipboard:394-439、input_text:492-527）、interactive_menu.h（run:78-117、process_key 数字/default:230-239）、examples/model/ui/ui_session.cpp:50-61 input_text 包装、run_menu.cpp:439-477 第10项视频源接线。grep 证据：全仓 ReadConsoleInput/PeekConsoleInput 命中仅 terminal_ui.h:383/384/399 三处；全仓 CMake/cmake/props 无 UNICODE/_UNICODE 定义 → 宏展开为 A 版；console.cpp:11-19 构造即 set_console_utf8(:34-37 SetConsoleCP(CP_UTF8))，即输入代码页恒为 65001；MES initialize→terminal_ui.h:91 再设一次。外部查证（web）：MS Learn ReadConsoleInput Remarks「uses either Unicode characters or 8-bit characters from the console's current code page」；busybox-w32 commit 532706d「ReadConsoleInputA() with a console input code page of CP_UTF8 can crash the console/terminal on Windows 10/11，改用 ReadConsoleInputW()」（issue #335 CJK 不能输入）；R 项目 readline commit「ReadConsoleInputA no longer working with MBCS locale → 改 ReadConsoleInputW」；emacs w32inevt.c A/W 分流仅 W 用 uChar.UnicodeChar；eryksun 对 conhost CP65001 编码缺陷的调试记录（python issue23424/msg235655）。反证推理：若 A 版不转换（uChar 恒 Unicode），T5 读 UnicodeChar 应已修好中文，但实机仍卡死 → A 转换路径或上屏记录不送达二者必居其一。历史锚点：git log——67ca5584 红字警示「中文输入法致卡死」、6a0225b7 渲染循环改非阻塞 PeekConsoleInput+ReadConsoleInput、e8dca343 移除 VT input 修长按崩溃；读取 API 自始为 A 版宏。B1-B9 断点表在仓库任何文件中不存在（docs grep 无 B2-B9/断点表），仅检查点载 B1/B5/B7 三条，本轮按输入链全文重建候选断点

## 未完成项
- R1 修复（terminal_ui.h 三处改 PeekConsoleInputW/ReadConsoleInputW）未执行——只读轮禁改，交父/修复轮
- R2 IME 上屏 KEY_EVENT 送达形态需实机诊断日志（translate_record 逐条记录 INPUT_RECORD 到文件，验收后撤）确认
- 实机鉴别三选一未做：卡死后光标是否仍闪、窗口能否 resize、切英文 ASCII 是否仍有响应
- B1-B9 断点表原文在父会话上下文，仓库文件中未找到，无法逐条对照（仅 B1/B5/B7 有据）
- Windows Terminal 与经典 conhost 两种宿主未分别实测

## 遗留风险
- R1 主张依赖外部文档推断 conhost A 路径行为（MS 文档+busybox/R/emacs 三方互证），conhost 具体失败形态（crash/hang/读失败毒记录滞留）未经本机实证——须实机验证后再定论
- 若 R1 改 W 后仍卡死，指向 R2（上屏记录不送达/形态为 key-up-only 或 unicode==0/回车被 IME 消费），修复面可能超出 translate 层，需重新按 q15 最小接触面裁定
- 后备方向 SetConsoleCP(CP_UTF8)（console.cpp:36）属 message/console 全仓级接触面，超出 q15 授权，不得擅动
- 本诊断结论若误判，改 W 本身无害（A 不转换时 W 语义等价），风险主要在掩盖 R2

## 下一步建议
父裁定后执行修复轮：首选改 terminal_ui.h:383/384/399 为显式 PeekConsoleInputW/ReadConsoleInputW（单文件三行，输入链路必需处，STANDARDS §8+q15 授权），随后安排实机验收（中文上屏/回车确认/切英文对照/卡死鉴别三问），必要时加临时 INPUT_RECORD 诊断日志验证 R2

---

# T5-term-input-utf8-修复轮

生成时间：2026-12-12T04:45:59.390Z
> 会话：s-89623bebf9

## 本轮目标
R1 A版控制台读取改 W 版

## 变更文件
- include/UI/Terminal/terminal_ui.h:383 — PeekConsoleInput → PeekConsoleInputW（read_input_record_nowait，渲染循环非阻塞读取入口；代码页恒 CP_UTF8 下 A 版读取被 conhost 按代码页转换/毒化，致中文 IME 记录读取卡死）
- include/UI/Terminal/terminal_ui.h:384 — ReadConsoleInput → ReadConsoleInputW（紧随 Peek 之后的实际消费，Peek W 而 Read A 会语义不一致，必须同改）
- include/UI/Terminal/terminal_ui.h:399 — ReadConsoleInput → ReadConsoleInputW（read_input_record_blocking，read_key 阻塞回退路径，同一输入链必须同改）
- 改前复核（停下条件未触发）：全仓 grep ReadConsoleInput|PeekConsoleInput|WriteConsoleInput 仅命中上述三处 + old/CONTEXT.md 文档行（非代码）；全仓无 define UNICODE/_UNICODE → 宏确为 A 版；三处调用均为 &rec,1 无 char 缓冲区尺寸假设，INPUT_RECORD A/W 同构，translate_record 已读 uChar.UnicodeChar，W 改动安全。console.cpp SetConsoleCP、R3 wRepeatCount、R4 代理对、R5 Tab、R6 警示、R2 instrumentation、B5 均未触碰

## 关键决策
（无）

## 验证方式与结果
构建锁协议：锁 %TEMP%/dsh-qbuild2-s89623bebf9.lock 获取（fix-t5 @ 2026-02-12T12:42:03+08:00）→ 构建 → finally 释放；全程未写 E:\文档\work_space\C++\My_lib\build\。在 %TEMP%\dsh-qbuild2-s89623bebf9（Visual Studio 18 2026 生成器）构建：(1) --target test_terminal_input_utf8 test_terminal_ui 成功；复跑 test_terminal_input_utf8 = 5/5 PASSED（translate_reads_unicode_char、translate_ascii_and_special_keys、chinese_key_in_reaches_text_input、ctrl_v_yields_paste_key、ctrl_v_pastes_clipboard_text），test_terminal_ui = 11/11 PASSED，两进程均 exit 0。(2) --target model 构建成功（model.vcxproj -> bin\Release\model\model.exe），仅存量 C4244 数值转换警告、0 error，未遇 examples/model 在途文件报错

## 未完成项
- 实机 IME 验收待用户（无头测试通过 ≠ 卡死已修）：中文上屏显示、回车确认、切英文 ASCII 对照、卡死鉴别三问（卡死后光标是否仍闪/窗口能否 resize/切英文是否仍响应）、Windows Terminal 与经典 conhost 两宿主分别实测
- 若实机仍卡死 → R2（IME 上屏 KEY_EVENT 送达形态）需临时 INPUT_RECORD 诊断日志，按 q15 最小接触面重新裁定

## 遗留风险
- R1 主张依赖外部文档推断（MS Learn + busybox/R/emacs 三方互证），conhost 具体失败形态未经本机实证——改 W 后是否根治须实机验收
- 若 R1 改 W 后仍卡死，指向 R2（上屏记录不送达），修复面可能超出 translate 层
- 改 W 本身无害（A 不转换时 W 语义等价），主要风险是掩盖 R2
- 无头测试不覆盖真实 conhost 输入路径，5/5+11/11 仅证明编译与翻译链未回归

## 下一步建议
交用户实机验收（重编用户自己的 build/ 做实机 IME 测试）；若仍卡死则启动 R2 诊断（临时 INPUT_RECORD 日志）并按 q15 裁定

---

# T5-term-input-utf8-修复轮

生成时间：2026-12-12T06:45:28.124Z
> 会话：s-89623bebf9

## 本轮目标
右键粘贴双份 + Ctrl+V 回显缺失（用户人工验收原话：「还有一个遗留bug 复制两遍 右键后，会立刻粘贴一遍，然后，又打印一遍。」「Ctrl+V 能粘贴，但没有回显，不过又空格作为占位符。」）

## 变更文件
- include/UI/Terminal/control/text_input.h（本轮 +23/-2，仅 handle_mouse 右键分支）：右键 press/button==2 时先判宿主——WT_SESSION 存在（Windows Terminal 注入）则跳过应用侧 paste_clipboard，由宿主原生右键粘贴注入的按键流进 text_input；经典 conhost（无 WT_SESSION）保持应用侧粘贴。机制依据：WT 默认 experimental.rightClickContextMenu=false 即右键粘贴且会把点击转发给启用鼠标的应用（MS 交互设置文档 + opencode#48004/pi skill 佐证），应用侧再粘一次得两份；conhost 原生右键粘贴依赖 ENABLE_QUICK_EDIT_MODE（Eryksun/Python docs-bugs 与多源佐证），raw 模式已清该位（本机探针实测 0x1f7→0x1b0）故 conhost 原生侧已抑制、必须保留应用侧。未动控件外观/既有键位、未做复制、未动任何控制台模式位（quick-edit 清除为既有代码，无新增副作用）
- tests/ui/test_terminal_input_utf8.cpp（未跟踪新文件内追加）：新增 make_mouse_record 构造器；新增用例 right_click_single_trigger——translate_record 对右键按下→press/button=2、释放→none、双击→double_click、拖动→move 的单触发翻译断言（钉 M2 应用侧双触发防线），以及无 WT_SESSION 时 handle_mouse 单次调用恰好粘一次、WT_SESSION 在场时跳过粘贴且仍消费该次右键（不落入左键定位）；新增用例 paste_renders_cells_and_frame——空框首帧→Ctrl+V 粘贴→差异帧重绘，断言缓冲 get_text 正确、内容区单元格为 中文剪贴abc 码点且宽字符带 U'\0' 占位列、光标落点正确（粘贴回显链无头复现）

## 关键决策
（无）

## 验证方式与结果
构建锁协议：%TEMP%/dsh-qbuild2-s89623bebf9.lock 获取（fix-rclick @ 2026-12-12T14:35+08:00）→ Get-Process cmake/msbuild/cl/link/ninja/mspdbsrv 无活跃 → build 工具在 %TEMP%/dsh-qbuild2-s89623bebf9（VS 18 生成器）构建 --target test_terminal_input_utf8 test_terminal_ui → finally 释放锁；全程未写 E:\文档\work_space\C++\My_lib\build\。修复前复跑：test_terminal_input_utf8 6/7（right_click_single_trigger 恰在 WT_SESSION 断言处 2 failures，即修复钉生效前红）、paste_renders_cells_and_frame OK；test_terminal_ui 11/11。修复后复跑：test_terminal_input_utf8 7/7 PASSED exit 0（translate_reads_unicode_char、translate_ascii_and_special_keys、chinese_key_in_reaches_text_input、ctrl_v_yields_paste_key、ctrl_v_pastes_clipboard_text、right_click_single_trigger、paste_renders_cells_and_frame），test_terminal_ui 11/11 PASSED exit 0。机制证据：(a) 模式位实探——本会话控制台 GetConsoleMode 默认 0x1f7（QUICK_EDIT/MOUSE/EXTENDED 均置位），按 terminal_ui.h:224-236 位运算后 0x1b0、QUICK_EDIT=False，还原 0x1f7；(b) 合成右键（PostMessage WM_RBUTTONDOWN/UP 至控制台窗口）仅得预存 EVT8、无 MOUSE/KEY 记录，说明合成消息不驱动 conhost 鼠标路径、该探针对粘贴门控不作结论（如实记录）；(c) 应用侧单触发由代码（run() 仅转发 press、translate_record 释放→none）+ 新用例钉住；(d) 回显链无头证据——测试进程 stdout 重定向捕获的帧原文含 ESC[2;1H 边框与 ESC[2;2H中文剪贴abc（差异帧把粘贴文本以 UTF-8 写出），单元格与缓冲断言同绿；(e) 右键 handler 不在 T5 diff（git diff 核对：T5 对 text_input.h 仅 kPasteKey 块与 B7 定义，右键分支为既有代码）→ 定性遗留。接触面：本轮仅 text_input.h 右键分支 + T5 测试文件，src/UI/Terminal、控件外观、键位、模式位零改动

## 未完成项
- 右键真实交互交用户实测：Windows Terminal 与经典 conhost 各右键一次，确认每次只粘一份（无头无法验证真实鼠标与宿主注入）
- Ctrl+V 回显缺陷：无头链路（缓冲→渲染单元格→帧输出字节）全绿、未能复现实机『无回显/空格占位』；交用户补三项信息再定位——测试宿主（WT 还是 conhost）、剪贴板内容是否含换行/制表符等控制字符、同一输入框内中文键入是否正常回显（区分粘贴专属还是通用显示问题）
- 若实机仍复现，按 R2 思路开临时 INPUT_RECORD 诊断日志（translate_record 逐条落盘）裁定输入侧，再按 q15 最小接触面修复
- 临时构建目录 %TEMP%/dsh-qbuild2-s89623bebf9 属临时产物，收尾由父会话统一清理

## 遗留风险
- WT_SESSION 判定的边缘场景：从 Windows Terminal 面板再启动的『经典 conhost 子窗口』会继承 WT_SESSION，该子窗口内右键将跳过应用侧粘贴且 conhost 原生粘贴已被 quick-edit 清除抑制 → 右键不粘贴（Ctrl+V 仍可用）；采用 WT_SESSION 单判据是为最小接触面，CodeWhale 同范式先例
- 若用户 WT 配置改为右键开上下文菜单或鼠标捕获抑制右键粘贴（opencode#48004 场景），则 WT 内右键不再粘贴——属宿主配置行为，应用侧已在 WT 跳过，需用户按需调 WT 设置
- 缺陷2 若实为宿主层（WT 的 Terminal.PasteFromClipboard 键绑定直吞 Ctrl+V，或剪贴板含控制符经 paste_clipboard 原样入缓冲），本轮未改该链（无头全绿、无证据不动刀，遵 q15 只修有据缺陷）
- GetEnvironmentVariableW(WT_SESSION) 每次右键一次调用，开销可忽略；非 Windows 分支 host_pastes=false 行为与改前等价
- 合成 PostMessage 探针未驱动 conhost 鼠标路径，conhost 快速编辑门控依赖公开文档（Eryksun/Python docs-bugs、SO 多源）而非本机实证——如用户实测 conhost 也双份，需重启诊断

## 下一步建议
交用户实测（WT/conhost 右键各一次 + Ctrl+V 回显三项信息回收）；缺陷2 若实机仍现则启动 INPUT_RECORD 诊断日志按 q15 裁定；父复核本轮 diff（text_input.h +23/-2 与测试文件两用例）
