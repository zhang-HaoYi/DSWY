# T2-ctrl-keycode-实现轮

生成时间：2026-12-22T07:40:10.035Z
> 会话：s-a1cb615e76

## 本轮目标
扩展 ui::terminal 键码翻译层 translate_key，让 Ctrl+A..Z 在 Windows 控制键状态位与 POSIX 控制字节两条通路上都产出可靠键码，编码不与既有 0x0100-0x0108 特殊键页及 ASCII 键码冲突，新增 DEBUG_TEST 注册 CTest，并与开发手册同轮同步。

## 变更文件
- include/UI/Terminal/terminal_ui.h — 新增 kCtrlKeyBase=0x0200 键码页与 ctrl_key(char) 辅助函数；kPasteKey 改为 kCtrlKeyBase|0x16=0x0216（Ctrl+V 走统一编码）；translate_key 增加 Ctrl 判定（控制字节 0x01-0x1A 或字母形态，带 LEFT/RIGHT_CTRL_PRESSED 时返回 kCtrlKeyBase|控制字节），该判定置于回车/退格/Tab 分支之前；新增平台无关纯函数 translate_posix_byte(int) 承载 POSIX 0x01-0x1A 控制字节翻译（8/9/10/13 保留既有语义、EOF 返回 KEY_NONE、UTF-8 原始字节原样放行）；read_key 的 POSIX 分支改经 translate_posix_byte
- include/UI/Terminal/control/text_input.h — handle_key 的字符插入分支排除 Ctrl 键码页 0x0200-0x021F，否则 Ctrl+A 会被当码点 U+0201 插入文本；排除后按未知键返回 false
- include/UI/Terminal/control/widgets.h — terminal_text_input::handle_key 同样排除 Ctrl 键码页（该控件插入分支含 0x100 起的码点窗口）
- tests/ui/test_terminal_ctrl_keys.cpp（新增）— 7 个 DEBUG_TEST：Windows 路径 26 键映射与 ctrl_key 同口径、键码不冲突（KEY_NONE/0/ASCII/0x0100-0x0108/两两唯一）、既有键码回归、POSIX 字节路径、两平台一致性与 H/I/J/M 差异、translate_record 端到端、文本输入与文本框不误插 Ctrl 键码
- tests/ui/CMakeLists.txt — 用 mylib_add_simple_test(test_terminal_ctrl_keys ui_terminal debug_test message) 注册新测试并入 CTest
- tests/ui/test_terminal_input_utf8.cpp — 按新口径更新两处断言：Ctrl+V 期望值 0x16 改为 kCtrlKeyBase|0x16、Ctrl+C 由 0 改为 ctrl_key('c')
- docs/开发手册/ui/Terminal/README.md — 公共约定键码表下新增 Ctrl 组合键表（0x0201-0x021A、Ctrl+V=0x0216、Windows 与 POSIX 差异、未编码集合）与 ctrl_key 绑定写法、测试链接
- docs/开发手册/ui/Terminal/terminal_ui.md — 新增 3.4.1 节（编码规则、常量表、选址理由、Windows/POSIX 两通路规则表、平台差异表、验收测试）；4.5 输入 API 补 translate_key/translate_posix_byte/translate_record 签名与 kCtrlKeyBase/kPasteKey/ctrl_key；5 行为详解 POSIX 行改为经 translate_posix_byte 翻译；8 常见问题补 Ctrl 快捷键绑定问法
- docs/开发手册/ui/Terminal/control/text_input.md — 同步 handle_key 插入条件的 Ctrl 键码页排除口径
- docs/开发手册/ui/Terminal/control/widgets.md — 同步 terminal_text_input 按键说明与行为详解表的 Ctrl 键码页排除口径

## 关键决策
（无）

## 验证方式与结果
构建前均用 Get-Process 检查无活跃 cmake/ninja/make/msbuild 后再启动（争用协议）。cmake --build build --config Release 依次通过：test_terminal_ctrl_keys、test_terminal_input_utf8、test_terminal_ui、test_terminal_new_controls、test_terminal_html、test_terminal_html_visual、test_canvas_diff、test_console_writer、test_ansi_optimizer 全部 exit 0；运行 9 个测试 exe 全部 exit 0，其中新增 test_terminal_ctrl_keys 7/7 PASSED、既有 test_terminal_input_utf8 7/7 PASSED（无回归）、test_terminal_ui 11/11、test_terminal_new_controls 全过、test_terminal_html 7/7、test_terminal_html_visual 3/3、test_console_writer 9/9、test_ansi_optimizer 24/24。CTest 注册经 build/tests/ui/CTestTestfile.cmake 确认含 add_test(test_terminal_ctrl_keys)（四配置）。示例回归：ai_cli 目标 exit 0；examples 聚合目标 exit 0（前两次因共享 build 目录中并行任务重建 mylib_debug.lib/mylib_rhi.lib 等出现 LNK1104，等待其结束后重跑通过）。注释合规扫描：diff 新增行与新测试文件无反引号、无加粗标记、无 emoji。

## 未完成项
- POSIX 运行时验证未做：本机为 Windows 主机，无 POSIX 环境；translate_posix_byte 为平台无关纯函数已在 Windows 上单测覆盖，但 read_key 的 POSIX 分支与 POSIX 真机按键未运行验证（且 POSIX 的 enable_raw_mode 仍是既有桩，返回 false，raw 模式补全不在本任务范围）
- test_terminal_spinner / test_terminal_list_view / test_terminal_tree_view 三个既有测试目标链接失败（缺 mylib_ui_terminal 依赖，报 ansi_optimizer 无法解析）：证据表明为历史遗留——本任务前后 build 目录中从未存在其 exe、本轮 diff 未新增任何 ansi_optimizer/console_writer 引用、canvas.h 上次改动为 2026-09-04；按只做本任务的范围纪律未修，建议单独挂账补链 ui_terminal
- Ctrl+方向键 / Ctrl+功能键未单独编码（Windows 沿用方向键键码，POSIX 为转义序列未解析），按任务口径属可选集合

## 遗留风险
- kPasteKey 由 0x16 改为 0x0216 是既有键码改值：仓库内仅 test_terminal_input_utf8 一处硬编码已同步，若仓外或后续代码直接写字面量 0x16 判断粘贴会失效
- Windows 侧 Ctrl+H/I/J/M 产出 0x0208-0x020D，POSIX 侧保留 8/9/10/13，跨平台快捷键绑定需避开这四个字母（已写入手册）
- 共享 build 目录与并行子代理仍可能在构建中途重建同一批库，出现 LNK1104 时需等待后重跑

## 下一步建议
质量轮独立复跑：重新构建并运行 test_terminal_ctrl_keys 与既有 Terminal 测试、核对手册 3.4.1 与源码签名一致、复核 kPasteKey=0x0216 改值对 text_input 粘贴链的影响；建议把三个历史链接失败目标的补链与 POSIX raw 模式（termios）实现单独立项。
