# T5-term-input-utf8-修复审查轮

生成时间：2026-12-12T05:01:31.874Z
> 会话：s-89623bebf9

## 本轮目标
R1 W版修复闭环审查

## 变更文件
- 无（只读，未改任何源码/CMake/测试；构建全程在 %TEMP%\dsh-qbuild2-s89623bebf9，未写用户 build/）

## 关键决策
（无）

## 验证方式与结果
1) 修复闭环：回读诊断检查点（%TEMP%/dsh-checkpoints/s-89623bebf9/T5-term-input-utf8-修复轮.md 前半，含 MS Learn/busybox/RL/emacs/eryksun 外部佐证与反证推理）与修复记录（同文件后半）；回读 terminal_ui.h 原文 380-406 行——read_input_record_nowait 的 PeekConsoleInputW(385)+ReadConsoleInputW(386) 与 read_input_record_blocking 的 ReadConsoleInputW(401) 三处显式 W，上方 383-384 两行注释；全仓 grep ConsoleInput 仅命中这三处 + old/CONTEXT.md:47 文档行（豁免）+ terminal_ui.h:273 GetNumberOfConsoleInputEvents（与字符集无关）；git grep 无任何 UNICODE/_UNICODE 定义（exit 1），且调用已显式 W、无 #ifdef UNICODE 间接，A 版宏形态风险消除；read_input_record_* 全仓仅 poll_event_nowait:290 / poll_event_blocking:366 两个调用方，输入读取面完整覆盖；B1 衔接成立：translate_record:419 读 uChar.UnicodeChar、translate_key:476 (WCHAR,WORD,DWORD) unicode==0 门控，W 版保证 UnicodeChar 由 conhost 按 UTF-16 填充、与 B1 门控语义一致。2) 接触面：git diff HEAD -- include/UI/Terminal/terminal_ui.h = +40/-14，逐 hunk 归属——kPasteKey(3行)/translate UnicodeChar+dwControlKeyState/public-private seam/translate_key 签名与门控均为实现轮内容（与实现轮、质量轮检查点描述逐条吻合），修复增量恰为 2 注释行 + 3 处调用行（numstat 差 5+/3−）；mtime 核对：修复窗口 12:30-12:55 内 include/src/tests/examples 仅 terminal_ui.h(12:41:14) 被写（另两文件属 v3 trainer 他人在途任务），console.cpp 2026/8/17、interactive_menu.h 2026/9/6、text_input.h 与 tests/ui 2026/12/11 22:58-23:06 均零触碰；diff 中无 wRepeatCount、无代理对合并、无 Tab 消费新增、无 R2 日志插桩，text_input.h:519/554 警示文案未动——诊断「不动」项全部成立，无顺手优化。3) 独立复跑（构建锁协议）：查锁空→12:50:17 New-Item %TEMP%/dsh-qbuild2-s89623bebf9.lock→构建前 Get-Process cmake/msbuild/cl/link/ninja/mspdbsrv 无活跃进程→build 工具在 %TEMP%/dsh-qbuild2-s89623bebf9（VS 18 生成器）构建 --target test_terminal_input_utf8 test_terminal_ui 成功（仅已知无害 MSB8029）→运行→12:51:07 释放锁。test_terminal_input_utf8 5/5 PASSED exit 0（translate_reads_unicode_char、translate_ascii_and_special_keys、chinese_key_in_reaches_text_input、ctrl_v_yields_paste_key、ctrl_v_pastes_clipboard_text）；test_terminal_ui 11/11 PASSED exit 0。model 目标按指令跳过。4) 规范：新增两行注释过 STANDARDS §3.2（无 **、无反引号、无围栏、无 emoji，行124-129 原文比对）；未新增标识符，无命名问题。5) 残余风险与缝隙：无头测试通过 ≠ 实机 IME 修复，实机验收待用户（中文上屏/回车/切英文对照/卡死鉴别三问/WT 与 conhost 双宿主）；R2 上屏记录送达形态仍未证；Peek+Read 非原子性属既有、修复后两处均 W 无 A/W 混用竞态。

## 未完成项
- 实机 IME 验收待用户（无头测试通过 ≠ 卡死已修）：中文上屏、回车确认、切英文 ASCII 对照、卡死鉴别三问、Windows Terminal 与经典 conhost 双宿主
- R2（IME 上屏 KEY_EVENT 送达形态）仍需实机诊断日志验证，改 W 后是否根治未经本机实证
- 台账数字差异待父复核：实现轮/质量轮记 terminal_ui.h +46/-11，当前实际 +40/-14（按修复=+5/-3 应为 +51/-14，差 11 行新增）——只读无修复前快照无法 100% 定案，证据倾向 +46 系把 git diff --stat 总变更行数(35+11=46)误记为新增数（诊断轮修复前所记行号 383/384/399、translate_record 412-450、translate_key 474-504 与「当前减 2 注释行」完全吻合，且实现轮描述的全部内容在场、无缺失）
- text_input.h:519/554 「请勿开启中文输入法…会卡死」警示文案在实机验收通过后需同步更新（本轮按不动面未改）

## 遗留风险
- R1 主张依赖外部文档推断（MS Learn + busybox/R/emacs 三方互证），conhost 具体失败形态未经本机实证——改 W 是否根治须实机验收；若仍卡死则指向 R2，修复面可能超出 translate 层
- 无头测试不覆盖真实 conhost 输入路径，5/5+11/11 仅证明编译与翻译链未回归
- 修复轮检查点与父任务描述的行号（:383/:384/:399）为改前位置，改后实际为 :385/:386/:401（注释在 :383-384）——记录性偏差，不影响代码实质
- Peek+Read 非原子（同线程单读者，既有行为未因本次修复引入或恶化）
- 修复轮检查点 +46/-11 与当前 diff 不符的 11 行差额为未定案记录差异（见未完成项）
- 剪贴板环境争用（质量轮记录，paste_clipboard 既有实现未动）

## 下一步建议
闭环 PASS 交父：三处 W 改动精确覆盖诊断指认的全部 A 版输入读取点且全仓无残留、接触面仅 terminal_ui.h 且诊断「不动」项零触碰、独立复跑 5/5+11/11 绿、注释过 §3；交用户实机验收（中文上屏/回车/切英文对照/卡死鉴别/双宿主），若仍卡死启动 R2 诊断；父复核 +46/-11 台账差异

---

# T5-term-input-utf8-修复审查轮

生成时间：2026-12-12T07:00:05.066Z
> 会话：s-89623bebf9

## 本轮目标
右键双份修复闭环审查（fix-rclick：diff 接触面核对、WT_SESSION 门控机制回读、边缘回归、独立复跑、Ctrl+V 回显未修项确认）

## 变更文件
- 无（只读：未改任何源码/CMake/测试；构建仅写 %TEMP%\dsh-qbuild2-s89623bebf9 临时树，未写工作区 build/）

## 关键决策
（无）

## 验证方式与结果
1) diff 接触面（git diff/numstat/mtime 三重核对）：text_input.h 对 HEAD 累计 +23/-2，逐 hunk 拆分= kPasteKey 块(+6)与 B7 守卫(+4)属此前实现轮（质量轮当时实测 +10/-0 互证）、右键分支 hunk @@ -132,9 +132,20 = +13/-2 为 fix-rclick 唯一增量（13 行=7 行机制注释+#ifndef _WIN32/#else host_pastes 定义+#endif+if(!host_pastes) paste_clipboard()），无模式位/外观/键位/复制功能改动，console.cpp 与 src/UI 零触碰（git status 空）；terminal_ui.h mtime 12:41:14（W 版修复轮窗口，构建 12:42）证明 fix-rclick（14:35-14:45）未触碰，其累计 +40/-14 逐 hunk 归属实现轮（kPasteKey/translate UnicodeChar+dwControlKeyState/public seam）+W 轮 3 调用行+2 注释行，与前次修复审查轮归因一致（+46/-11 台账差 11 行已定案为 stat 总数 35+11 误记）；tests/ui/CMakeLists.txt mtime 2026-12-11 22:58 未被本轮改（+3 行注册属早前轮，+14 行 test_window_ui DISABLED 属用户基线，质量轮已归属）；tests/ui/test_terminal_input_utf8.cpp（untracked，mtime 14:36:29）确含 make_mouse_record + right_click_single_trigger + paste_renders_cells_and_frame 两新用例。2) 机制回读：GetEnvironmentVariableW(L"WT_SESSION",nullptr,0)>0 存在性判定为正确惯用法，且测试实证两分支行为（无 WT 粘一次/有 WT 跳过）；外部佐证复核——MS 交互设置文档 experimental.rightClickContextMenu 默认 false=右键粘贴（learn.microsoft.com/zh-cn/windows/terminal/customize-settings/interaction）、opencode#48004 与 claude-code#59010 证实右键粘贴与鼠标事件转发应用并存；跳过应用侧后链路=WT 宿主注入按键→read_*ConsoleInputW→translate_record 读 UnicodeChar→text_input 插入，中文不乱码由 chinese_key_in_reaches_text_input/ctrl_v_pastes_clipboard_text(paste_clipboard CF_UNICODETEXT 流式代理对解码) 绿证；conhost 原生侧抑制回读 terminal_ui.h:230-233 既有代码（ENABLE_EXTENDED_FLAGS + ~ENABLE_QUICK_EDIT_MODE，不在任何 diff hunk）。3) 边缘：门控仅在 handle_mouse 右键分支，kPasteKey 路径（handle_key）零接触，ctrl_v 两用例复跑绿；宿主未注入→不粘贴行为记录于检查点遗留风险段（代码注释未明示，低）；测试断言回读：单触发（translate 释放→none/双击→double_click/拖动→move）与 WT 门控（ti2 空+cursor==0）真实钉住，但「仍消费该次右键」断言因 button==2 必不入左键分支而空转（低）。4) 独立复跑（构建锁协议）：查锁空→New-Item rev-t5b 锁→Get-Process cmake/msbuild/cl/link/ninja 无活跃（仅 mspdbsrv 残留=fix-rclick 14:35 构建产物，记录）→build 工具重建 --target test_terminal_input_utf8 test_terminal_ui 成功（仅 MSB8029 已知无害警告）→test_terminal_input_utf8 7/7 PASSED exit 0（含 right_click_single_trigger、paste_renders_cells_and_frame）、test_terminal_ui 11/11 PASSED exit 0→finally 释锁（内容核对为本代理）。帧字节独立复核：进程 stdout 原始字节（内存捕获）含 ESC[2;2H 后逐格 UTF-8 文本 e4b8ad/e69687/e589aa（中/文/剪）与 ESC[0m 分隔，回显链字节级成立（检查点原表述「ESC[2;2H中文剪贴abc」为连续子串过强，实际被每格 reset 分隔，实质结论不变，低）。5) 未修项闭环：Ctrl+V 回显缺陷在检查点「未完成项」明确列为未修+交实机三问（测试宿主 WT/conhost、剪贴板控制字符、同框中文键入对照），遗留风险段亦载宿主层可能与 INPUT_RECORD 诊断后手——无遗忘、无伪造结论，本轮对回显链确未动刀（diff 零回显/渲染改动）。

## 未完成项
- 实机验收待用户：WT/conhost 右键各一次确认单份粘贴；Ctrl+V 回显三问信息回收（宿主/剪贴板控制字符/中文键入对照）
- 若实机右键仍双份或 WT 内不粘贴，按风险条目重启诊断（opencode#48004 式鼠标捕获抑制宿主粘贴场景）
- text_input.h:519/554 中文输入法警示文案待实机验收后同步（既有未动项）

## 遗留风险
- WT_SESSION 单判据边缘：WT 面板再启的经典 conhost 子窗口继承 WT_SESSION→右键不粘贴（Ctrl+V 可用），仅记录于检查点，代码注释未明示宿主未注入场景
- M1 的「WT 转发点击给应用」一腿依赖用户实机观测与间接文档（opencode#48004 报告部分配置下宿主粘贴会被鼠标捕获抑制），WT 版本/配置差异可能改变行为
- conhost 快速编辑抑制依赖文档+模式位探针（0x1f7→0x1b0），合成 PostMessage 探针未驱动 conhost 鼠标路径，无本机右键实证
- 测试用例 6 结束时 SetEnvironmentVariableW(WT_SESSION,nullptr) 未恢复原值：测试进程若本身跑在真 WT 下会丢失该变量（对现有后续用例无影响，测试卫生项）
- GetEnvironmentVariableW 对「存在但空值」环境变量返回 0 的极端情形会退回应用侧粘贴（WT_SESSION 恒非空，现实无影响）

## 下一步建议
交父结论：fix-rclick 闭环 PASS（问题清单 5 条均低/信息级，无阻断）；交用户实测右键单份与 Ctrl+V 三问回收，回显缺陷按检查点后手处置
