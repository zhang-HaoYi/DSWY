# T5-term-input-utf8-实现轮

生成时间：2026-12-11T15:14:08.015Z
> 会话：s-6b2f9669a0

## 本轮目标
B1 中文 UTF-8 键入兼容修复（translate_record 改读 uChar.UnicodeChar）+ Ctrl+V 键盘粘贴接进既有 paste_clipboard + B7 守卫式补 initialize + 新测试 tests/ui/test_terminal_input_utf8.cpp 注册 CTest

## 变更文件
- include/UI/Terminal/terminal_ui.h：translate_record 改读 uChar.UnicodeChar 并把 dwControlKeyState 传入 translate_key；translate_key 签名改为 (WCHAR unicode_char, WORD scan_code, DWORD control_state)，特殊键路径以 unicode==0 为门（uChar 是联合体、AsciiChar 即低字节，历史 ascii==0/0xE0 判定等价于本参数为 0；ascii==0xE0 且 unicode==0 不可构造，unicode==0xE0 的 à 从扫描码路径改走字符路径属非 ASCII 修复），键码域 0x0100-0x0108 不变，ASCII 逐键等价（回车/退格/Tab/LF/ESC/可打印/其余控制字符归 0），Ctrl+状态位+0x16 产出粘贴键；新增 static constexpr int kPasteKey = 0x16（§1 k 前缀，KEY_* 为历史家族）；translate_record/translate_key 移入 public static 供测试（参照 interactive_menu::handle_key 用于测试先例）
- include/UI/Terminal/control/text_input.h：handle_key 在编辑键之后、插入分支之前拦截 terminal_ui_manager::kPasteKey 调用既有 paste_clipboard()（复用既有剪贴板实现，右键粘贴入口不动，非 Windows #ifdef 空操作口径不变，仅粘贴不复制）；run() 开头加 if (!ui.is_initialized()) ui.initialize() 守卫式补 CP_UTF8（B7：已初始化调用方 config_ 不被覆盖，仅影响此前从未初始化的应用，interactive_menu::run 无条件 initialize({}) 有先例）
- tests/ui/test_terminal_input_utf8.cpp（新建，253 行）：DEBUG_TEST 五用例——translate_reads_unicode_char（中/好/一 经翻译链得正确码点、按键释放忽略）、translate_ascii_and_special_keys（ASCII 与特殊键扫描码逐键等价回归）、chinese_key_in_reaches_text_input（翻译链→handle_key→get_text 返回正确 UTF-8 中文 + 左移/插入/退格/Home/End 回归）、ctrl_v_yields_paste_key（左/右 Ctrl+V→kPasteKey、无 Ctrl 的 0x16 归 0、Ctrl+C 归 0）、ctrl_v_pastes_clipboard_text（真实剪贴板注入中文→粘贴全文/max_length=3 截断/退格语义，结束恢复原剪贴板；非 Windows 分支断言空操作口径）
- tests/ui/CMakeLists.txt：mylib_add_simple_test(test_terminal_input_utf8 ui_terminal debug_test message) 注册 CTest（本 diff 仅 3 行；同文件另有用户基线 test_window_ui DISABLED 14 行非本任务）

## 关键决策
（无）

## 验证方式与结果
构建（每次前置 Get-Process cmake,ninja,cl,link,msbuild 等待，单进程串行）：cmake --build build --config Release --target test_terminal_input_utf8 test_terminal_ui 通过（自动 reconfigure 注册新目标），产物 build/tests/Release/ui/test_terminal_input_utf8.exe；运行新测试 5/5 PASS exit 0；运行既有回归 test_terminal_ui 11/11 PASS exit 0（text_input/menu/mouse 全绿）。第二次构建 test_terminal_spinner 报 LNK2001 ansi_optimizer 缺符号，静态归因为基线既有腐化、与 T5 无关：符号定义在 src/UI/Terminal/ansi_optimizer.cpp（src/UI/CMakeLists.txt:29，属 mylib_ui_terminal），引用链为 canvas.h:628 成员 optimizer_，而 spinner 目标 CMake deps 仅 debug_test message 不含 ui_terminal；canvas.h 与该 deps 行均不在本 diff，spinner exe 在本构建树从未存在。IME 处理静态判定：grep WM_CHAR/VK_PACKET/ToUnicode/Imm*/candidate/composition 在 include/UI/Terminal 与 src/UI 双侧零命中，代码无任何 IME 组合/候选窗处理。diff 核对：git status 仅 4 路径（terminal_ui.h +46/-11、text_input.h +10、tests/ui/CMakeLists.txt +3、新测试文件），未碰 examples/model、dag_trainer、其他 tests 目录、docs

## 未完成项
- 其余 tests/ui 目标（list_view/tree_view/new_controls/canvas_diff/console_writer/ansi_optimizer/html 等）未逐一构建运行：23:05 停工看门狗，且 spinner 系目标（deps 不含 ui_terminal 却经 canvas.h 引用 ansi_optimizer）为基线既有链接腐化，逐一构建大概率复现同一非本任务失败，归属与处置（摘除或补 deps）留父裁定
- examples 聚合目标构建未跑：T1 正并行写 examples/model，构建必与其在写文件冲突且失败不可归因，按并行防抢占纪律放弃
- 真实控制台 IME 实测（中文候选/上屏/渲染、历史 IME 拦截标点键卡死）与真实按键 Ctrl+V 实测：无头环境无法执行，列人工验收
- B5（Tab/部分键码 handle_key 不消费）未修：非中文专属，按不扩面裁定不动

## 遗留风险
- 剪贴板环境争用：首轮运行 ti2 第二次 paste 得空（OpenClipboard/GetClipboardData 单次尝试无重试），加诊断断言+粘贴前重设剪贴板后复跑通过，属环境偶发；paste_clipboard 本身是既有实现未改动，若人工验收偶发粘贴失败应指向剪贴板占用
- translate_record/translate_key 由 private 改 public static 是接口面扩大（测试可构造 seam），仅头文件内可见性变化，无行为影响
- 星平面字符（emoji 等）键入会产生孤立 UTF-16 代理项，translate 不做代理对合并（中文 BMP 不受影响），待人工验收判定是否需后续增强
- kPasteKey=0x16 新键码会到达既有消费方（此前同键归 0）：已静态核对 interactive_menu process_key default 分支、widgets.h/text_editor.h 的 [32,127) 判断均安全忽略，未见误插/误选风险
- B7 守卫式 initialize 仅在 is_initialized()==false 时执行，理论上有消费方依赖「text_input::run 不改 CP/不置 initialized_」的假设，静态未发现此类调用方（initialize 调用点仅 4 处且均在 run 前显式调用）

## 下一步建议
质量轮独立复跑（重跑 test_terminal_input_utf8 与 test_terminal_ui，核对 diff 接触面 4 路径）；父裁定 spinner 系基线腐化处置；安排人工验收：真实控制台中文 IME 键入（候选/上屏/渲染）、Ctrl+V 粘贴中文长文本不卡死、右键粘贴回归；T1 落盘后核对 examples/model/ui 的 input_text 接线
