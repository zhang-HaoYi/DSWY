# T4-tui-skeleton-nav-实现轮

生成时间：2026-12-22T15:24:31.066Z
> 会话：s-a1cb615e76

## 本轮目标
灵枢 TUI 五页框架与整屏导航骨架：五页枚举/注册表/接缝、标题栏+左右分栏+状态条整屏布局、焦点管理与可单测键位路由，构建绿+ctest 全绿+手册同轮

## 变更文件
- 新增 examples/灵枢/src/ui/lingshu_tui_pages.h/.cpp：五页枚举 TuiPageId（chat/model_server/library/model_search/settings）、TuiPageDef 注册表（title_/draw_/on_key_/focusable_，tui_default_page_def 占位 + tui_register_page 覆盖 + tui_get_page）、焦点模型 TuiFocusArea（nav/page）、路由纯函数 tui_route_key（Ctrl+C 恒退 -> 页消费兜底 -> Esc 两段语义 -> Tab 单向 -> 数字 1-5 -> Ctrl+T/B/L/G/O -> 导航方向键）、映射纯函数 tui_page_from_nav_index/tui_nav_index_from_page、比例钳制 tui_clamp_nav_ratio（手册口径 [0.1,0.9]）、分栏纯函数 tui_split_bounds（nav+1 列分隔条+content，宽<3 退化零宽）、状态条纯函数 tui_build_status_text、整屏 tui_draw_frame（draw_title 标题栏 + list_view 五项导航 + 内容区边框+空骨架占位/状态行 + draw_status_bar）、tui_handle_key 状态机、tui_setup_pages/tui_shell_reset
- 改 examples/灵枢/src/ui/lingshu_tui.cpp：进循环前 tui_setup_pages()；绘制分派（g_page_draw 整帧覆盖器=T3 逃生舱 / 否则 tui_draw_frame）；键位分派（覆盖器=T3 Esc/Ctrl+C 直退 / 否则 tui_handle_key 返回 quit 才退出）；文件头注释同步
- 改 examples/灵枢/src/ui/lingshu_tui.h：TuiPageDraw/tui_set_page_draw 语义改为 T3 兼容整帧覆盖逃生舱，指向五页框架为默认结构
- 改 examples/灵枢/CMakeLists.txt：LINGSHU_SOURCES 无条件追加 lingshu_tui_pages.h/.cpp（C1 不受 LINGSHU_BUILD_UI 管辖）
- 新增 tests/ling_shu/test_lingshu_tui_pages.cpp（DEBUG_TEST 20 用例：路由分发表含 Ctrl+H/I/J/M 绑定面外、映射、钳制、分栏、状态条、注册表覆盖还原、切页状态机、焦点门控与空页归导航、绘制烟雾）+ tests/ling_shu/CMakeLists.txt 注册 CTest 并 add_dependencies 并入 test_ling_shu
- 手册 docs/开发手册/examples/灵枢/tui.md 全量扩写（9 章：约束 C1/C7/C10、双表 API、页框架与焦点/路由接缝、主循环与布局表、分栏选型理由 split_panel 否/panel+手工 bounds 是、完整键位表、构建、T5-T7 最小开始（静态自注册示例+4 步接入）、测试/人工验收清单/易错点）
- 同步 examples/灵枢/README.md（目录树 ui/ 行、单测清单、--TUI 行、T3/T4 陈旧表述）与 docs/开发手册/examples/灵枢/README.md 分册索引行

## 关键决策
（无）

## 验证方式与结果
构建绿：cmake --build build --target ling_shu test_ling_shu --config Release exit 0（构建前按争用协议轮询无 cmake/ninja/make/MSBuild 活跃）,ctest -C Release -R test_lingshu：26/26 全过，含新增 test_lingshu_tui_pages（#379）与 T3 回归 test_lingshu_tui（#377）,C7 grep：四个 TUI 源 include 仅 UI/Terminal/**、std 头与本例自有头（ui/lingshu_tui.h、ui/lingshu_tui_pages.h）；无 Window/declarative/sidebar/dock/toolbar include、无 window:: 引用,C1 grep：lingshu_tui.*、lingshu_tui_pages.* 无 #ifdef LINGSHU_BUILD_UI（仅注释性提及约束口径）,注释禁令 grep：新/改 5 个代码文件无反引号；** 命中仅为 Doxygen 块注释起始 /** 与 char** argv 代码，零排版违规,键位表：tui.md §6 绑定行无 Ctrl+H/I/J/M（文中仅作『绑定面排除』说明）；测试 route_ctrl_shortcuts_and_reserved_letters 钉住四键返回 none,T3 回归（进程级）：stdin 重定向下 ling_shu --TUI 打印『TUI 需要交互式控制台…已退出』退 0；就绪链（未就绪->拉起 --server->就绪）完整走通，测试后端已 --stop 停止、无残留进程,命名自查：新文件类/枚举大驼峰、函数蛇形、成员尾下划线（TuiPageDef/TuiRouteDecision/TuiSplitBounds/TuiShellState/TuiRegistry/CtrlShortcut 均已带尾下划线）、常量 k+大驼峰、枚举值蛇形

## 未完成项
- 交互式控制台人工验收未做（用户裁定「tui需要人工验收 / 当前骨架状态：正常」，自动化不覆盖真实终端画面）——清单：①五页切换视觉（1-5、Ctrl+T/B/L/G/O、导航↑↓ 同步标题栏/导航高亮/内容边框/状态条）②焦点高亮可见（Tab 两区往返、空页 Tab 留导航、导航焦点反色）③resize 分栏按新尺寸重算无残影、过小窗口提示 4 Esc 两段语义（页->导航->退出）⑤Ctrl+C/Esc 退出后回显/颜色/光标恢复 ⑥状态条后端地址与探活显示
- 鼠标操作缺失（上报项1）：按设计不做，非遗漏——C10 只依赖控制台 VT+原始输入且本任务键位表即验收口径；选件 list_view 手册明确『源码没有鼠标点击接口』，导航无法吃点击；split_panel 的拖拽需事件分发层供按下/移动/释放三类事件而本框架无鼠标路由；启用鼠标还需额外开 VT 鼠标跟踪模式，超出 T4 范围。若后任务要鼠标：开跟踪 + 自写命中测试（按 scroll_offset_/item_height 换算）即可，建议作为独立增强任务

## 遗留风险
- 状态条探活为入口口径（kTuiProbeEntryOk，role_tui 就绪链已探活），TUI 长驻期间后端挂掉不会实时反映——T5+ 可周期探活并把实测文案传给 tui_build_status_text 的 probe_state
- 注册时机：页面自注册须发生在 lingshu_tui_run 前（静态初始化期）；运行中途 tui_register_page 不刷新导航项文本（要等下一次 tui_setup_pages）——已写入手册易错点
- 分栏选型（上报项2）：tui_split_bounds 为自行编写的纯函数，非库组件（未用 terminal_split_panel，理由见 tui.md §5.2：list_view 非控件树成员、split_panel 覆盖子 bounds 不恢复、无鼠标输入源）；暂不反哺入库——当前无第二个消费者，按 STANDARDS §8 建议 T5-T7 完成后评估：若再出现左导航|内容区同款分栏，再把『比例钳制+矩形二分』泛化反哺到 include/UI/Terminal（带单测），否则留在灵枢
- 空页 Tab 与 Esc 在焦点=导航时语义密度高（Esc 即退出），人工验收时按手册 §9.2 两段语义确认

## 下一步建议
T5-T7 按 tui.md §8 新增 tui_page_<页>.cpp 静态自注册 + CMake 源列表一行接入，不改主循环；先由用户跑 §9.2 人工验收清单
