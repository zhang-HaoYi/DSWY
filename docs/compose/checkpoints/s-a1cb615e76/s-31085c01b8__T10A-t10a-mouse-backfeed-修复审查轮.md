# T10A-t10a-mouse-backfeed-修复审查轮

生成时间：2026-12-24T07:16:55.896Z
> 会话：s-31085c01b8

## 本轮目标
独立回读源码与手册原文，复核质量轮 Q1/Q2/Q3 闭环、独立定向复跑 9 项 CTest、规范与 C7/C9 边界，判定修复轮是否通过

## 变更文件
（无）

## 关键决策
- 判定：通过（Q1/Q2/Q3 全部闭环，无新回归；9/9 定向 CTest 通过；规范与 C7/C9 合规）
- Q1 闭环：include/UI/Terminal/control/widget.h:75-101 按子控件自身绝对 get_bounds() 逆序分发、任一子控件消费即停；move 命中前 clear_children_hover()（:89,:165-171），移出父区分支（:76-82）按子控件自身矩形递归清 hover；与 terminal_panel::render 的绝对坐标口径（widget.h:215-235,:243-246）一致。
- Q1 测试覆盖：tests/ui/test_terminal_control_mouse.cpp 新增 3 个 DEBUG_TEST——heterogeneous_parent_child_hit_dispatch（:250-320）覆盖父子异构矩形点击不误触、嵌套 panel 内绝对矩形、hover 进出与移出父区、滚轮只命中 scroll_view；overlapping_children_consume_stops_dispatch（:322-334）覆盖重叠子控件逆序消费即停（lower->calls==0, upper->calls==1）；popup_menu_wheel_and_move_require_inside（:336-357）覆盖菜单外滚轮/横移不消费。旧兼容 handle_mouse(int,int,bool)（test_terminal_control_mouse.cpp:217,246）与既有控件测试回归绿。
- Q2 闭环：docs/开发手册/examples/灵枢/tui.md:60,61,65,69,205,214,216,286,321,325 与 examples/灵枢/src/ui/lingshu_tui_pages.h:138-152,179-187,239-243 及 lingshu_tui_pages.cpp:560-576 一致（TuiPageMouse、TuiPageDef::on_mouse_、nav_hover/content_mouse、内容区优先）；docs/开发手册/ui/Terminal/control/ 下 console_output.md、container.md、scroll_view.md、split_panel.md、popup_menu.md、widget.md 与对应源码统一虚入口 override 一致，旧三参数非虚接口说明保留（widget.md 无旧接口，§6 记无，符合源码）。
- Q3 闭环：examples/灵枢/src/ui/search_page_logic.h:382-386 共享纯函数 detail_markdown_rect，search_page_hit_test:431-443 详情列 wheel 仅命中 README 区；tui_page_model_search.cpp:418,460-463 复用同一函数滚动 detail；tests/ling_shu/test_lingshu_model_search.cpp:329-351 断言 README 区 wheel_detail、顶部信息行/状态行 wheel 为 none、move/press 仍命中。

## 验证方式与结果
构建前 Get-CimInstance Win32_Process 查无 cmake/ninja/make/cl/link/MSBuild；通过 build 工具定向构建 cmake --build build --target test_terminal_control_mouse test_lingshu_model_search ling_shu --config Debug 退出码 0（未全量构建）；ctest --test-dir build -C Debug -R 相关 9 项（test_terminal_ui、test_terminal_mouse、test_terminal_layout、test_terminal_control_mouse、test_terminal_new_controls、test_lingshu_tui_pages、test_lingshu_model_search、test_lingshu_tui_settings、test_lingshu_tui_server_chat）9/9 Passed；test_terminal_control_mouse.exe 直跑 8/8 DEBUG_TEST 通过；§4 debug::test + CTest 注册（tests/ui/CMakeLists.txt:28、tests/ling_shu/CMakeLists.txt:640-649）；§3.2 新增/变更注释无禁用 token（仅历史既有 text_input.h:539 反引号容忍）；§6 手册同轮同步；§7 十项核对通过；C7 仅 UI/Terminal 与项目自有头、无 window::/declarative 分支；C9 9 张 examples/灵枢/ui参考 PNG 完整；git diff --cached 为空（未 git add/commit）；CMakeLists.txt/Platform.cmake 等并行路径 mtime 仍为 12/23，未被触碰。

## 未完成项
（无）

## 遗留风险
- 既有环境问题（与本轮无关）：test_terminal_input_utf8.ctrl_v_pastes_clipboard_text 受剪贴板占用失败；test_terminal_list_view 历史未链 ui_terminal 的 LNK2019（见实现轮/质量轮遗留）
- 真实终端人工鼠标视觉验收仍需用户在真机按 ui参考 9 图确认（本轮为内存画布与纯函数测试覆盖）

## 下一步建议
可交父会话结束 T10A，并按既有建议由用户在真机终端完成人工鼠标验收
