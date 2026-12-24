# T10A-t10a-mouse-backfeed-实现轮

生成时间：2026-12-24T06:58:20.512Z
> 会话：s-31085c01b8

## 本轮目标
实现「灵枢 TUI 人工验收」第 1、2、4 项（含搜索页输入框删除键）：库层统一鼠标虚接口与 hover 反哺、五页多分栏子界面鼠标直投与焦点导航、退格/Delete 修复

## 变更文件
- 库层 event_handler.h / widget.h：修正过时注释，新增虚 handle_mouse(mouse,bounds) 与 set_hovered/is_hovered，基类按 bounds 命中并逆序分发子控件，move 离开时清除子树 hover
- 库层 list_view.h：hover_fg/hover_bg、set_hovered/hovered_index/item_index_at、handle_mouse(mouse,area)（悬浮高亮、左键按行选中、滚轮 3 行）、handle_key 识别 kMouseWheelUp/DownKey
- 库层 widgets.h：terminal_button/checkbox/slider/dropdown/text_input/list_view 覆写统一鼠标入口，点击 trigger/toggle/定位光标/选值、move 悬浮高亮，slider 另支持滚轮；widgets.h 含 UTF-8 点击定位光标
- 库层 markdown_renderer.h、text_input.h、scroll_view.h、container.h、console_output.h、split_panel.h、popup_menu.h：滚轮滚动、hover 视觉/状态，保留旧 handle_mouse(int,int,bool) 兼容
- 新增 tests/ui/test_terminal_control_mouse.cpp（debug::test，5 用例）并注册 tests/ui/CMakeLists.txt CTest
- 项目侧 lingshu_tui_pages.h/.cpp：TuiPageDef 增加 on_mouse_ 接缝，tui_handle_mouse 内容区鼠标优先交当前页并同步 focus_=page，新增 TuiMouseAction::nav_hover/content_mouse，导航 hover 高亮与标题 accent
- 项目侧五页注册 on_mouse_：search_page_logic.h 新增 search_page_hit_test 与 SearchMouseAction 纯函数并修复 search_is_printable 排除 0x0100-0x03FF 及退格/Delete 路由；tui_page_model_search.cpp 三块子矩形直投 + Tab 三面板循环；tui_page_chat.cpp 输入/消息流直投 + Tab 子窗格循环；tui_page_model_server.h/.cpp 新增 tui_server_buttons 纯函数共用几何 + 按钮点击/日志滚轮/hover；tui_page_library.h/.cpp 新增 tui_library_layout 纯函数共用几何 + 列表点击/双击/滚轮/hover；tui_page_settings.cpp 模型行/参数列表/值行点击编辑与滚轮/Tab 分区循环
- 测试同步：tests/ling_shu/test_lingshu_tui_pages.cpp（move→nav_hover、内容区滚轮→content_mouse、新增 on_mouse_ 接缝与焦点同步用例）、tests/ling_shu/test_lingshu_model_search.cpp（退格/Delete 非空 ASCII 与 UTF-8 中文查询、三块子矩形鼠标命中）
- 手册同轮同步：docs/开发手册/ui/Terminal/ 的 event_handler.md、widget.md、list_view.md、text_input.md、markdown_renderer.md、widgets.md、README.md；docs/开发手册/examples/灵枢/tui.md §5/§6.2/§9/§10/§11

## 关键决策
- 统一鼠标虚接口采用 bool handle_mouse(const terminal_mouse_event&, const rect& bounds)，保留旧非虚 handle_mouse(int,int,bool) 兼容既有测试；bounds 为绝对字符格矩形
- 按 STANDARDS §8 反哺：hover 高亮、滚轮滚动、点击命中、多分栏子矩形几何统一下沉到库件与纯函数，五页只做组合与状态同步；不引入 window ui 构型（用户裁定）
- 内容区事件先给页面 on_mouse_，未消费再回外壳；点击任一子窗格即完成动作并同步外壳焦点态，无需先切焦点
- 焦点导航：Tab 在搜索三面板、设置三分区与页内子窗格间循环，Esc 保持回导航语义；点击同步焦点
- 搜索输入框 Delete 排除出 search_is_printable，并与 KEY_BACKSPACE 一并送 edit_query，text_input 消费退格/Delete 按码点删除

## 验证方式与结果
构建前 Get-CimInstance Win32_Process 查无 cmake/ninja/make/cl/link/MSBuild 进程；仅定向构建 ling_shu 与改动/相关测试目标，未全量构建，build 目录与 ACL 未改动,cmake --build build --target ling_shu test_terminal_control_mouse test_terminal_mouse test_terminal_new_controls test_terminal_ui test_terminal_layout test_lingshu_tui_pages test_lingshu_model_search test_lingshu_tui_server_chat test_lingshu_tui_settings --config Debug 退出码 0,ctest --test-dir build -C Debug 上列 9 个测试全部 Passed（100%，0 失败）,STANDARDS §7 十项自查与 C7/C9：注释无新增禁用 token（仅历史既有 3 处容忍），TUI 只 include UI/Terminal 与项目自有头，无 window::/declarative 分支；9 张 ui参考 PNG 完整未动；未 git add/commit

## 未完成项
（无）

## 遗留风险
- 既有环境剪贴板占用导致 unrelated test_terminal_input_utf8.ctrl_v_pastes_clipboard_text 连续两次失败（非 TUI 改动引入，未纳入本轮定向 9 测试）；test_terminal_list_view 在 tests/ui/CMakeLists.txt 历史未链 ui_terminal，Debug 下存在既有 LNK2019（非本轮引入）
- 真实控制台人工鼠标验收需用户在真机终端确认视觉反馈与多分栏命中（本轮为内存画布与纯函数测试覆盖）

## 下一步建议
由父会话或用户按 ui参考 9 张图在真实终端完成第 1/2/4 项人工验收，关注多分栏点击/滚轮/悬浮与搜索页退格、Delete 中文删除,质量轮独立复跑本轮定向 9 例并复核 §7/C7/C9 后进入下一任务
