# T2-ctrl-keycode-质量轮

生成时间：2026-12-22T07:59:44.322Z
> 会话：s-a1cb615e76

## 本轮目标
只读独立验收 T2 ui::terminal Ctrl 键码扩展：逐条核对 C8 键码可达与无冲突、独立重建复跑、kPasteKey 0x0216 改值影响、手册与源码同轮一致、STANDARDS 合规、无 LINGSHU_BUILD_UI、无越界改动

## 变更文件
- include/UI/Terminal/terminal_ui.h — 回读源码确认 kCtrlKeyBase=0x0200(:266)、kPasteKey=kCtrlKeyBase|0x16=0x0216(:270)、ctrl_key(char) constexpr(:274-281)；Windows translate_key 的 Ctrl 分支置于 unicode==0 特殊键分支之后、回车/退格/Tab 分支之前(:516-522)，控制字节 0x01-0x1A 与字母 a-z/A-Z 两种形态均产出 kCtrlKeyBase|字节；POSIX 纯函数 translate_posix_byte(:544-556) 为 public，8/9/10/13 保留原语义、EOF 返 KEY_NONE、27 与 >=32(含 UTF-8 0x80-0xBF) 原样放行；read_key 的 #else 分支改为 translate_posix_byte(std::cin.get())(:368)。两通路代码均在
- 键码冲突核查（C8）— include/UI 与 src/UI 全量 grep 0x02xx 仅 terminal_ui.h 一处；特殊键页仅 0x0100-0x0108(:500-508)，ASCII 0-127，UTF-8 原始字节 0x80-0xBF，与 0x0201-0x021A 无交集；kPasteKey=0x0216 不落在任何既有键码域
- include/UI/Terminal/control/text_input.h(:128-134) 与 control/widgets.h(:574-585) — 插入分支前加 is_ctrl_combo（kCtrlKeyBase 起 0x20 区间即 0x0200-0x021F）排除；两处改动均为 Ctrl 键码必需（0x0216 落在原 [0x100,0x110000) 插入窗口内会被当 U+0216 误插），text_input 的 kPasteKey 粘贴分支(:123)仍在插入分支之前，粘贴链不受影响
- kPasteKey 改值影响面 — 全仓 grep 0x16/kPasteKey：消费方仅 text_input.h:123 用符号 kPasteKey，无任何硬编码 0x16/22 的粘贴判定残留；tests/ui/test_terminal_input_utf8.cpp 已改为 kCtrlKeyBase|0x16 并补 ctrl_key('c') 断言(:144-159)；examples 无 kPasteKey 引用
- tests/ui/test_terminal_ctrl_keys.cpp（新增，252 行）— 7 个 DEBUG_TEST 覆盖 26 键双形态+ctrl_key 同口径、键码不冲突、既有键码回归、POSIX 字节路径、两平台 H/I/J/M 差异、translate_record 端到端、两控件不误插；经 mylib_add_simple_test(test_terminal_ctrl_keys ui_terminal debug_test message) 注册（tests/ui/CMakeLists.txt:17-18）
- 手册同轮核对 — README.md:115-124 键码表与 terminal_ui.md §3.4.1(:96-137)、§4.5(:212-236)、§5(:289)、§8(:348) 逐项回读源码比对：0x0201-0x021A、Ctrl+V=0x0216、ctrl_key('s')=0x0213、H/I/J/M=0x0208/0209/020A/020D、平台差异表、translate_key/translate_posix_byte/translate_record 签名（:496/:544/:433）全部一致；text_input.md:137、widgets.md:206/231 的 0x0200-0x021F 排除口径与代码一致；测试链接 ../../../../tests/ui/test_terminal_ctrl_keys.cpp 路径有效
- STANDARDS 核查 — 新增/修改注释无反引号、无 Markdown 加粗、无 emoji（仅 Doxygen /** 与 char** 代码）；测试用 debug::test+DEBUG_TEST+init/run_all_tests 并注册 CTest（CTestTestfile 四配置 + NOT_AVAILABLE 确认）；改动全部落 include/ 与 tests/，头源分离合规；命名发现一处轻微偏离：tests/ui/test_terminal_ctrl_keys.cpp:25-27 常量 k_scan_codes/k_scan_keys 为 k+蛇形（STANDARDS §1.1 要求 k+大驼峰），但仓内 tests/ 存在大量同形先例（k_dot_eps、k_diff_threshold 等）
- C1/LINGSHU_BUILD_UI — grep 确认 T2 全部 9 个文件无 LINGSHU_BUILD_UI（命中项全在 examples/灵枢 与 tests/ling_shu，属其他任务）
- 越界检查 — git diff -G 'kCtrlKeyBase|kPasteKey|ctrl_key|translate_posix_byte' 命中文件恰为 T2 声明的 9 个文件；工作区其余大量脏文件（AI/neural fp16、ling_shu model_config、灵枢 example 等）不含任何 Ctrl 键码标识，属并行任务 T1 等的改动，与本任务无关；9 个文件的 diff 全文逐块回读，无与 Ctrl 键码无关的改动
- 历史链接失败独立验证 — tests/ui/CMakeLists.txt:37-39 三目标仅依赖 debug_test message（缺 ui_terminal），git blame 显示 2026-08-22 注册；本轮 diff 无任何 ansi_optimizer/console_writer 引用；ansi_optimizer 依赖源自 include/UI/Terminal/canvas.h:628（成员 optimizer_，最后提交 2026-09-04 行尾规范化），本轮未改 canvas.h；build 目录三目标 vcxproj 为 2026-12-19、有 .obj 无 .exe。独立复跑三个目标均以同一 LNK2001（ui::terminal::ansi_optimizer::ansi_optimizer 无法解析）失败，确认为历史遗留、与 T2 无关

## 关键决策
（无）

## 验证方式与结果
构建前争用检查：Get-Process 过滤 cmake|ninja|make|msbuild|cl|link|clang → NO_ACTIVE_BUILD_PROCESS（构建前查两次，均无活跃构建进程）,独立构建（未复用实现轮证据）：build 工具执行 cmake --build build --config Release --target test_terminal_ctrl_keys test_terminal_input_utf8 test_terminal_ui test_terminal_new_controls test_terminal_html test_terminal_html_visual → exit 0，六个 exe 全部生成（build/tests/Release/ui/）,独立运行六个 exe：test_terminal_ctrl_keys 7/7 PASSED exit 0；test_terminal_input_utf8 7/7 PASSED exit 0；test_terminal_ui 11/11；test_terminal_new_controls 全过；test_terminal_html 7/7；test_terminal_html_visual 3/3，均 exit 0,CTest：ctest --test-dir build/tests -C Release -R 'test_terminal|test_console_writer|test_ansi_optimizer' → 8/11 Passed（#267-271、275、278、279），仅 #272-274 spinner/list_view/tree_view Not Run（exe 缺失）；CTestTestfile 含 add_test(test_terminal_ctrl_keys) 四配置,历史失败独立复跑：cmake --build ... --target test_terminal_spinner / test_terminal_list_view / test_terminal_tree_view 三次均 exit 1，同一 LNK2001 无法解析 ui::terminal::ansi_optimizer::ansi_optimizer → LNK1120，与实现者自述一致且证据链（注册时间、依赖缺失、canvas.h 来源、diff 无 ansi_optimizer）确认与本任务无关

## 未完成项
- POSIX 真机按键未验证（Windows 主机；translate_posix_byte 为平台无关纯函数已单测覆盖，read_key POSIX 分支与 enable_raw_mode 既有桩未运行验证）
- test_terminal_spinner/list_view/tree_view 三个历史链接失败目标本轮未修（按范围纪律），建议单独挂账补链 ui_terminal
- tests/ui/test_terminal_ctrl_keys.cpp:25-27 常量命名 k_scan_codes/k_scan_keys 偏离 STANDARDS §1.1（k+大驼峰），有仓内先例，建议顺手整改
- Ctrl+Space/Ctrl+数字等形态不产出 Ctrl 键码，手册仅以 Ctrl+1 举例，README 未单列未编码集合全表

## 遗留风险
（无）

## 下一步建议
父会话可据本结论判定 T2 通过；建议把三目标补链与 POSIX raw 模式（termios）单独立项，命名偏离可作为小整改挂账
