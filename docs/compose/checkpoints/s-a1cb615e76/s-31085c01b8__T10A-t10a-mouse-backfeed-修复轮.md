# T10A-t10a-mouse-backfeed-修复轮

生成时间：2026-12-24T07:13:38.769Z
> 会话：s-31085c01b8

## 本轮目标
定向修复质量轮 Q1 库层父子控件组合命中错误、Q2 手册同步遗漏，并一并修 Q3 鼠标命中边界，独立复跑变更测试。

## 变更文件
- include/UI/Terminal/control/widget.h：terminal_widget::handle_mouse 逆序分发子控件时改为传子控件自身绝对 get_bounds()，任一子控件消费即停；move 命中前清子树悬浮态（clear_children_hover），避免消费即停漏清兄弟；移出父区域分支同样按子控件自身矩形递归清 hover；与 render 的绝对坐标口径一致。
- include/UI/Terminal/control/popup_menu.h：统一虚入口 wheel 与 move 均以菜单自身矩形 menu_rect 判定命中，菜单外滚轮/同 y 横移不消费、不改选中与悬浮态。
- examples/灵枢/src/ui/search_page_logic.h、tui_page_model_search.cpp：detail_markdown_rect 提升为共享纯函数，search_page_hit_test 详情列 wheel 仅命中 README 渲染区（顶部信息行/状态行不消费滚轮），页面侧复用共享函数。
- tests/ui/test_terminal_control_mouse.cpp：新增 3 个 DEBUG_TEST（heterogeneous_parent_child_hit_dispatch 覆盖父子异构矩形点击只命中对应子控件/嵌套面板/hover 进出/滚轮只命中对应子控件；overlapping_children_consume_stops_dispatch 覆盖重叠子控件逆序消费即停；popup_menu_wheel_and_move_require_inside），目标 test_terminal_control_mouse 已注册 CTest。
- tests/ling_shu/test_lingshu_model_search.cpp：详情列滚轮断言改钉 README 渲染区命中，并补顶部信息行/状态行滚轮不消费断言。
- 手册同轮同步：docs/开发手册/examples/灵枢/tui.md 补 TuiPageMouse、TuiPageDef::on_mouse_、TuiMouseAction 的 nav_hover/content_mouse、tui_handle_mouse 内容区优先接缝；docs/开发手册/ui/Terminal/control/{widget,console_output,container,scroll_view,split_panel,popup_menu}.md 补统一虚入口 handle_mouse(const terminal_mouse_event&, const rect&) 与 hover/滚轮口径，保留旧三参数非虚接口说明。

## 关键决策
- get_bounds() 与 render 同为屏幕绝对字符格坐标（canvas 无 clip），故子控件分发直接传 c->get_bounds()；父级形参 bounds 保留为调用方给出的绘制矩形。
- move 命中时消费即停，先清子树悬浮态再逆序分发，保证兄弟切换与移出父区时 hover 正确清除。
- Q3 详情列滚轮限定在 detail_markdown_rect，顶部信息/状态行交回外壳忽略，避免在顶部消费却无滚动。

## 验证方式与结果
构建前 Get-CimInstance 查无 cmake/ninja/make/cl/link/MSBuild 进程；定向构建 cmake --build build --target test_terminal_control_mouse test_lingshu_model_search ling_shu --config Debug 退出码 0（未全量构建）；ctest --test-dir build -C Debug -R '^(test_terminal_control_mouse|test_lingshu_model_search)$' 2/2 Passed（test_terminal_control_mouse 8 个 DEBUG_TEST 全过，test_lingshu_model_search 全过）；相关 9 项 ctest（test_terminal_ui、test_terminal_mouse、test_terminal_layout、test_terminal_control_mouse、test_terminal_new_controls、test_lingshu_tui_pages、test_lingshu_model_search、test_lingshu_tui_settings、test_lingshu_tui_server_chat）9/9 Passed；git diff --cached 为空（未 git add/commit）；新增/改动 C++ 注释无 §3.2 禁用 token；未触碰 examples/灵枢/ui参考/；C7/C9 保持。

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
交质量轮独立复跑与手册对照。
