# T9-tui-mouse-backfeed-实现轮

生成时间：2026-12-23T08:51:34.526Z
> 会话：s-ef1f6816eb

## 本轮目标
前置事实：T4 用户人工验收通过（2026-12-23，原话「验收正常」）。T9 两部分：① ui::terminal 内开 VT 鼠标跟踪（进入 TUI/原始模式开启、退出恢复，SGR 1006 优先并兼容 1000/1002 组合）+ 报文解码为输入事件 + 鼠标事件码独立区段，灵枢 TUI 自写导航栏与页内容区命中测试（单击切页/选中、双击激活、滚轮滚动导航列表）；② 按用户 2026-12-22 23:07 裁定「如果分栏界面为项目自行编写，走反哺路径反哺进库」，把 T4 自写的比例钳制 + 矩形二分泛化进 include/UI/Terminal，项目侧切到库件且行为完全一致。全程只走 ui::terminal Terminal 分支（C7），STANDARDS 全条款（C9），手册同轮。

## 变更文件
- 库 include/UI/Terminal/terminal_ui.h：新增鼠标语义码页 kMouseKeyBase=0x0300（0x0300-0x03FF，kMouseWheelUpKey=0x0301、kMouseWheelDownKey=0x0302，0x0303-0x03FF 保留）与 is_ctrl_key / is_mouse_key / is_non_text_key / mouse_key 四个判定与折键辅助；选址与 0x0200-0x021F Ctrl 页（含 kPasteKey=0x0216）、0x0100-0x0108 特殊键页、ASCII/UTF-8 字节域全部错开
- 库 terminal_ui.h：VT 鼠标跟踪 kVtMouseEnableSeq=ESC[?1000h ESC[?1002h ESC[?1006h、kVtMouseDisableSeq=逆序 1006l/1002l/1000l，enable_mouse_tracking / disable_mouse_tracking / is_mouse_tracking_enabled（均幂等，shutdown 已初始化分支兜底关闭），序列写 std::cout 并 flush
- 库 terminal_ui.h：报文解码 decode_vt_event（SGR 1006 的 ESC[<b;x;yM/m 与基础 ESC[M Cb Cx Cy，坐标 1 基转 0 基，按钮 0/1/2 -> 1/4/2，滚轮 64/65 -> ±120，位 32 -> move，释放消费但 type=none；返回 >0 消费字节 / 0 不完整 / -1 非鼠标前缀）与 decode_vt_key_codes（按键序列组装，键码须 0-255）；poll_event_nowait 与 poll_event_blocking 读到 ESC 键时经 peek_vt_mouse 向前窥看至多 kVtMousePeekLimit=16 条记录组装鼠标报文，组装失败原样返回 ESC、队列不动
- 库 terminal_ui.h：terminal_mouse_event::button 文档补 4=中键（VT 通路），@brief 改为 Windows MOUSE_EVENT 与 VT 报文统一模型
- 库 include/UI/Terminal/control/text_input.h、control/widgets.h：handle_key 插入前的排除条件由内联 0x0200-0x021F 区间改为 terminal_ui_manager::is_non_text_key（同时覆盖 Ctrl 页与鼠标页 0x0300-0x03FF），kPasteKey 粘贴分支仍在排除之前，粘贴语义不变
- 反哺件 include/UI/Terminal/layout.h（新，头源分离无 .cpp）：kSplitRatioMin/Max=0.1f/0.9f（与 split_panel 口径一致）、enum class split_axis{left_right,top_bottom}、struct SplitBounds{first,second}（大驼峰，STANDARDS 1.1）、clamp_split_ratio(ratio,min,max 可选)、split_bounds(area,ratio,axis=left_right)——分界=(int)(长边*钳制后比例) 钳 [1,长边-2]，长边<3 或另一维非正给原点零尺寸，两块间 1 列/行分隔条
- 项目 examples/灵枢/src/ui/lingshu_tui_pages.h/.cpp：新增 TuiMouseAction{none,nav_select,nav_activate,nav_wheel,content_click}、TuiMouseHit、TuiNavGeometry（列表内区+滚动偏移+行高+项数）、TuiDoubleClickGuard（纯逻辑 observe/reset，窗口 kTuiDoubleClickMs=400、容差 kTuiDoubleClickSlop=1）、tui_hit_test 纯函数、tui_handle_mouse 状态机（单击导航=高亮+切页+焦点落导航；双击=切页并把焦点送进页区，页不可聚焦留导航；滚轮在导航=折键 0x0301/0x0302 定方向走 list_view 方向键语义、同步切页；内容区单击=焦点进页区，空骨架忽略；只认左键，边框/分隔条/标题栏/状态条/项外不命中）
- 项目 lingshu_tui_pages.cpp：tui_clamp_nav_ratio 与 tui_split_bounds 改为库件薄包装（分别转发 clamp_split_ratio 与 split_bounds(left_right)），kTuiNavRatioMin/Max 改为直接取 kSplitRatioMin/Max；TuiShellState 增双击守卫并在 tui_shell_reset 复位
- 项目 examples/灵枢/src/ui/lingshu_tui.cpp/.h：TuiSessionGuard 在 enable_raw_mode 成功后 enable_mouse_tracking、析构时 clear_screen 后 disable_mouse_tracking 再 disable_raw_mode（配对恢复）；主循环改为每帧最多消费 kMaxEventsPerFrame=32 条事件，按键走既有路由、鼠标走 tui_handle_mouse（整帧覆盖器 T3 逃生舱不接鼠标）
- 测试 tests/ui/test_terminal_mouse.cpp（新，7 用例：码页不重叠与非文本判定、折键、模式开关与恢复及序列内容、SGR 解码按下/释放/按钮/移动/坐标、滚轮与基础报文与非法前缀、按键序列组装、text_input 与 terminal_text_input 不误插鼠标码）+ tests/ui/CMakeLists.txt 注册 mylib_add_simple_test(ui_terminal debug_test message)
- 测试 tests/ui/test_terminal_layout.cpp（新，4 用例：比例钳制默认与自定义、左右分栏与非零原点与越界比例、上下分栏对称口径、两侧退化输入）+ tests/ui/CMakeLists.txt 注册
- 测试 tests/ling_shu/test_lingshu_tui_pages.cpp：增 4 用例（mouse_hit_test 命中几何、double_click_guard 时间注入、mouse_handle_state 单击/双击/滚轮/内容区/可聚焦激活、split_bounds_delegates_to_library 与库件逐格等价），用例数 18 -> 22，未新增 CTest 目标故 lingshu 计数口径不变
- 手册 docs/开发手册/ui/Terminal/terminal_ui.md：新增 3.4.2 鼠标语义码页（表 + 选址理由 + 与 text_input/widgets 排除关系 + 验收测试链接）、4.6 VT 鼠标跟踪与鼠标报文解码（模式开关表、解码返回值表、报文产出表、按键组装路径，原 4.6 namespace utils 顺延为 4.7）、行为详解 5 行、常见问题 2 条；3.2 表 button 补 4=中键与双通路来源
- 手册 docs/开发手册/ui/Terminal/layout.md（新页，engine 样式 7 章：定位/引入/类型/API/行为/完整示例/常见问题）+ Terminal README.md 文件清单行、分册计数 37->38、公共约定鼠标折键表、模块分工速查 2 行
- 手册 control/text_input.md、control/widgets.md：插入排除口径改为 is_non_text_key 同时覆盖两页，补鼠标码页与 3.4.2 交叉链接
- 手册 docs/开发手册/examples/灵枢/tui.md：交叉链接补 3.4.2/4.6/layout.md；2.2 API 表补 5 行鼠标条目并标注两个分栏函数为库件薄包装、常量同源；4 主循环第 4 步改限量轮询与鼠标分派 + 新增 TuiSessionGuard 构造/析构配对表；5.1 补 T9 反哺段；5.2 选型表更新 split_panel 拖拽理由并新增「分栏反哺（T9）」行；6 改名「键位与鼠标交互」并分 6.1 键位表 / 6.2 鼠标交互（命中分派、单击=选中、双击=激活的语义设计、7 行鼠标交互表、命中输入与限量轮询说明）；9.1 测试表补 T9 覆盖并登记库侧两个新测试；9.2 人工验收清单增 5 行鼠标项；9.3 易错点增 3 条

## 关键决策
- T4 用户人工验收通过（2026-12-23，原话「验收正常」），T9 为该验收的增补项
- 鼠标事件码独立区段取 0x0300-0x03FF（kMouseKeyBase），避开 Ctrl 页 0x0200-0x021F 与 kPasteKey=0x0216；text_input/widgets 的排除条件统一改为 is_non_text_key 以免鼠标码落进 0x100 起的字符插入窗口
- 激活语义：单击=选中（导航高亮+切页），双击=激活（切页并把焦点送进页内容区，页不可聚焦则留导航）；双击由 TuiDoubleClickGuard 自判（400ms/1 格容差），平台 double_click 事件等价
- 滚轮在导航区按折键 0x0301/0x0302 定方向、走既有方向键语义（高亮移动+同步切页），内容区滚轮不消费；不给 TuiPageDef 预留无消费者的鼠标接缝
- 分栏反哺保留项目侧 tui_split_bounds/tui_clamp_nav_ratio 为薄包装（维持既有 18 用例与手册口径），并新增等价比对用例钉住行为一致

## 验证方式与结果
构建前 Get-CimInstance Win32_Process 查无 cmake/ninja/make/cl/link/MSBuild 活跃进程（期间一次 examples 聚合构建因 run_code 默认 120s 超时被中断，确认无残留进程后带 900s 重跑成功）,cmake --build build --target test_terminal_mouse test_terminal_layout test_lingshu_tui_pages test_terminal_new_controls test_terminal_ctrl_keys ling_shu -> exit 0,cmake --build build --target examples（STANDARDS 4.6 聚合，覆盖全部示例）-> exit 0；收尾 cmake --build build --target examples test_ling_shu test_terminal_mouse test_terminal_layout -> exit 0,ctest --test-dir build -C Debug -R "test_terminal_mouse|test_terminal_layout" -> 2/2 Passed；单跑二进制 layout 4/4、mouse 7/7、test_lingshu_tui_pages 22/22,ctest -C Debug -R "lingshu" -> 27/27 Passed（基线 26/26，第 27 个 test_lingshu_task_cmd 为工作区并行改动新增的用例，本轮只补建其可执行、未改其源；tui_pages 与 tui 均 Passed）,ctest -C Debug -R "test_terminal" -> 8 Passed + 3 Not Run（test_terminal_spinner/list_view/tree_view 为 2026-08-22 历史 LNK2001 缺 ui_terminal 依赖，属既有状态，本轮未触碰）；test_terminal_ui、test_terminal_input_utf8、test_terminal_ctrl_keys、test_terminal_new_controls、test_terminal_html、test_terminal_html_visual 全 Passed,C7：lingshu_tui.{h,cpp}、lingshu_tui_pages.{h,cpp} 的 include 仅 UI/Terminal/**（新增 layout.h、terminal_ui.h 同属该分支）+ std + 本例自有头，无 Window/declarative/sidebar/dock/toolbar、无 window:: 引用,C8：键位绑定面未改，Ctrl+H/I/J/M 仍无绑定且测试 route_ctrl_shortcuts_and_reserved_letters 通过；鼠标码页与 kPasteKey(0x0216) 不重叠由 test_terminal_mouse 钉住,STANDARDS 注释禁令：本轮新增与改动的 11 个 .h/.cpp grep 无反引号、无排版 **（命中仅 Doxygen /** 与 char** argv）、无 emoji（text_input.h/widgets.h 的历史命中行未触碰）,STANDARDS 命名：新结构 SplitBounds 大驼峰、split_bounds/clamp_split_ratio/decode_vt_event 等函数蛇形、kSplitRatioMin 等常量 k+大驼峰、TuiNavGeometry 等成员尾下划线、枚举值蛇形,手册同轮：6 个手册文件改动 + 1 新页，Terminal README 分册计数 37->38 与实际文件数一致；tui.md 键位/鼠标表与源码逐项比对（0.11f、kTuiDoubleClickMs=400、kMaxEventsPerFrame=32、命中口径）

## 未完成项
- 真实控制台人工验收归用户（清单）：① 单击导航各项切页并同步高亮/标题栏/状态条，点边框与分隔条无反应；② 同一导航项 400ms 内连点两下触发双击（当前五页均空骨架，预期焦点仍留导航、只切页）；③ 光标停在导航滚滚轮，高亮上下移动并切页，缩到 24x8 可见列表真正滚动；④ 单击右侧内容区（空骨架预期无变化）；⑤ Ctrl+C/Esc 退出后回显、颜色、光标与鼠标跟踪恢复，shell 下鼠标不再被程序消费；⑥ resize 后点击与滚轮仍命中正确区域
- VT 报文通路的真机验证：本机 Windows 控制台走原生 MOUSE_EVENT，ESC[?1000h/1002h/1006h 序列在 ssh/ConPTY/VT 终端下的宿主侧行为未实测；若宿主以 VT 字节回流，peek_vt_mouse 组装路径为兜底但同样未经真机验证
- 「按钮激活」验收项依赖 T5-T7 页面控件（TuiPageDef 无按钮接缝），本轮只交付双击激活语义
- 页内容区滚轮与页内点击不消费：TuiPageDef 未预留鼠标接缝（决策：不加没有消费者的接口），页面需要时再按 tui.md 第 8 章方式扩展
- POSIX enable_raw_mode 仍是返回 false 的桩，decode_vt_event 的 POSIX raw 输入接线不在本轮范围（解码器为可测纯函数 + Windows VT 组装路径已接）

## 遗留风险
- 向控制台输出 VT 跟踪序列对宿主的副作用仅经代码分析（本库 raw 模式不设 ENABLE_VIRTUAL_TERMINAL_INPUT，故预期宿主不会回流 VT 字节），未经真机确认；若出现点击注入字符，需在质量轮复核 peek_vt_mouse 与序列开关
- 双击判定依赖真实时钟（steady_clock），单测用注入时间戳覆盖；400ms 窗口与 1 格容差的手感待人工验收调整
- 命中测试用上一帧 tui_draw_frame 写入的 nav_bounds_/content_bounds_，只画「终端过小」提示的帧不写这两块（此时点鼠标不命中，已写入手册易错点）
- 工作区存在用户并行未提交改动（tests/CMakeLists.txt、tests/ling_shu/CMakeLists.txt 等在本轮之前即为 M），收尾提交须只暂存本任务 18 个路径
- 本轮向控制台输出的 VT 序列会影响所有经 TuiSessionGuard 进入 TUI 的场景；其他示例（ai_cli、脚本管理器、model）未改用跟踪，行为不变

## 下一步建议
质量轮独立复跑（重建 + ctest 独立证据 + tui.md/terminal_ui.md/layout.md 与源码逐项比对 + C1-C10/C7/C8/C9 复核）；用户按 tui.md 9.2 的 6 项鼠标人工验收（①-⑥）跑真实控制台
