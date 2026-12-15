# T5-term-input-utf8-质量轮

生成时间：2026-12-12T03:09:09.912Z
> 会话：s-89623bebf9

## 本轮目标
T5（终端输入框仅粘贴 + 中文 UTF-8 输入兼容）只读质量验收：diff 接触面核对、测试独立复跑、测试规范/代码质量/注释核对、spinner LNK2001 独立裁量、tests/ui 与 examples 聚合构建面验证（构建全程在 %TEMP%\dsh-qbuild2-s89623bebf9，未写用户 build 基线）

## 变更文件
（无）

## 关键决策
（无）

## 验证方式与结果
1) 接触面：git status/diff 核对 T5 实际改动恰 4 路径——include/UI/Terminal/terminal_ui.h(+46/-11)、include/UI/Terminal/control/text_input.h(+10)、tests/ui/CMakeLists.txt(T5 部分 +3 行 line14-15；同文件 +14 行 test_window_ui DISABLED 属用户基线，与 tests/cv/CMakeLists.txt 同范式基线改动互证)、tests/ui/test_terminal_input_utf8.cpp 新建(实测 257 行)；src/UI/Terminal 无改动(合理跳过)；examples/model/ui/ui_session.cpp:50-61 input_text 包装 ui::terminal::input_text 只读核对——B7 守卫与 kPasteKey 拦截自动生效、无需 model 侧改动，跳过合理，且 examples 聚合构建含 model.exe 通过。无控件外观/既有键位改动，无复制功能(仅 paste_clipboard 读取，Ctrl+C 归 0 有断言)。2) 独立复跑(临时树 %TEMP%\dsh-qbuild2-s89623bebf9，每次构建前 Get-Process 检测无活跃进程)：test_terminal_input_utf8 首轮 4/5(218 行剪贴板读回环境诊断断言失败，粘贴正文断言从未失败)，随后 3 次复跑 5/5 PASS exit 0；test_terminal_ui 11/11 PASS exit 0。3) §4.1/4.5：DEBUG_TEST 五用例覆盖粘贴(用例4/5)与中文输入(用例1/3)；CTestTestfile.cmake 中 add_test(test_terminal_input_utf8) 由 tests/ui/CMakeLists.txt:15 生成(四配置全有)；ctest 本身无法在临时树写 Testing/Temporary(沙箱拒)故以生成文件核验+直接跑 exe。4) 代码质量回读原文：B1 translate_key(WCHAR,WORD,DWORD) unicode==0 门保——UnicodeChar==0 等价旧 AsciiChar==0(联合体低字节)，ASCII 0-127 逐键等价(测试2 回归绿)，低字节0的非ASCII(如 U+4E00)不再误入扫描码路径，门保不吞正常 Unicode、不漏表内特殊键；kPasteKey=0x16 无冲突(无 Ctrl 的 0x16 归 0 有断言；interactive_menu default 仅 0-9、widgets/text_editor [32,127)、KEY_* 常量均不命中 0x16)；B7 守卫 initialize() 在 clear_screen_on_init=false 默认下不覆盖任何既有配置(未初始化时 config_ 本为默认值)，全仓 initialize 调用点 6 处已逐一核对；新增注释过 §3(无 **/反引号/围栏/emoji；测试文件 2 处 ** 为 /** 头注与代码 char** argv 豁免)，kPasteKey 合 §1。5) spinner 裁量=基线腐化接受：全新树复现 LNK2001 ansi_optimizer；T5 diff 不含 spinner 注册行(CMakeLists:34 deps 基线)/canvas.h(未改,:628 optimizer_)/ansi_optimizer.cpp(2026-08-26)/spinner 测试(2026-08-22)；用户 build 基线无 spinner exe。同因扩展：list_view/tree_view 同 LNK2001；另发现基线失败 declarative_basic/window_ui_declarative/html_semantic(SDL_main 未链 SDL2main，dumpbin 证实 obj 符号为 SDL_main，UI/Window include 链与 UI/Terminal 零交集、Terminal 头无 SDL 反向 include 也零命中)、theme_animation.multiple_tweens_with_theme_switch 确定性 3/3 access violation(仅含 UI/Window/animation.h+theme.h，Terminal 引用 0，文件 2026-08-22)。6) 构建面：tests/ui 24 目标 17 过 7 基线失败(3 ansi+3 SDL_main+1 crash)，14 个可运行测试 13 绿；examples 聚合目标构建通过(exit 0，含 model.exe/ling_shu/rocore/yolov8_demo/ai_cli 等全部产出，10 分钟上限截断后续跑收敛)。

## 未完成项
- 人工验收 3 项无法由本只读轮执行，交用户：真实控制台中文 IME 键入(候选/上屏/渲染)、真实 Ctrl+V 粘贴中文长文本不卡死、右键粘贴回归
- 7 个基线腐化目标处置留父裁定：spinner/list_view/tree_view(补 ui_terminal deps 或按 §4.6 摘除，文件均 2026-08 久远)、declarative_basic/window_ui_declarative/html_semantic(补 SDL2main 或查 2026-12-02 提交引入)、test_theme_animation 崩溃查明(均与 T5 零交集，不得计入 T5)
- ctest 无法在临时树写 Testing/Temporary(沙箱拒该路径)，运行以直接执行 exe 替代、注册以 CTestTestfile.cmake 核验；若需 ctest 台账需父在可写树复跑
- 临时构建目录 %TEMP%\dsh-qbuild2-s89623bebf9 属临时产物，收尾由父会话统一清理
- 会话临时目录 %TEMP%\dsh-Z0n480 中途被外部清理导致 pwsh 沙箱启动器失效一次，已写占位文件恢复(基础设施事件，非策略变更)
- B5(Tab/部分键码不消费)按不扩面裁定未修；input_text/input_password 字符串警示「请勿开启中文输入法…会卡死」(text_input.h:519/554，基线字符串)在 T5 修复后语义待人工验收判定后同步更新

## 遗留风险
- 剪贴板环境争用：新测试 4 次运行中 1 次在 218 行诊断断言红(read_clipboard_text 单次读回无重试)，粘贴正文断言从未失败；paste_clipboard 本身是既有实现未改动，人工验收若偶发粘贴失败应先查剪贴板占用；建议修复轮给读回加重试
- translate_record/translate_key private→public static 属测试 seam 接口面扩大(仅头文件可见性)
- 星平面字符(emoji)键入产生孤立 UTF-16 代理项，translate 不做代理对合并(中文 BMP 不受影响)，待人工验收
- kPasteKey=0x16 新键码到达既有消费方(此前归 0)，已静态核对安全忽略，未见动态运行验证
- 临时树构建带 MSB8029(中间目录在 TEMP)警告，已知无害

## 下一步建议
质量轮结论 PASS 交父：4/6 路径接触面核对通过(2 类合理跳过)、核心测试独立复跑绿、spinner 及另 6 个基线腐化独立裁量为非 T5；待父裁定基线腐化处置并安排人工验收 3 项；清理临时构建目录
