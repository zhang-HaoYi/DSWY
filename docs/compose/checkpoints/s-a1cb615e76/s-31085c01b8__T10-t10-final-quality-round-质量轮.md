# T10-t10-final-quality-round-质量轮

生成时间：2026-12-24T08:36:22.761Z
> 会话：s-31085c01b8

## 本轮目标
T10 最终质量关口（路线1验收）：独立复跑并跨模块核对 T10A/B/C 全部实现与修复闭环、用户原话七项、C1–C10、STANDARDS §7 十项与手册一致性；只读不改代码/文档、不 git add/commit。

## 变更文件
（无）

## 关键决策
- 判定：通过。七项逐条核对通过（第5项「后续在说」保持未动）；C1–C10 逐条落地；T10A/B/C 之间无回退；独立定向构建与 ctest 全绿；历史遗留四项经取证确非本任务回归。
- 用户原话1（鼠标反哺不够、库内其他空间可悬浮）通过：库层 include/UI/Terminal/control/mixin/event_handler.h:31-32 提供虚 set_hovered/is_hovered，widget.h:75-101 统一虚 handle_mouse(mouse,bounds) 按子控件自身绝对 get_bounds() 逆序分发、任一消费即停、move 前 clear_children_hover()(:165-171) 与移出父区分支递归清 hover；list_view.h:54-55,222-226,341-346,474-487 与 widgets.h:122,151-155,205-213,235-239,356,385-389,462-463,523-528,621-627,694-698,767-773 等实现 hover 高亮与点击/滚轮；旧三参数非虚接口保留兼容。tests/ui/test_terminal_control_mouse.cpp 8/8 通过，含 Q1 修复三例 heterogeneous_parent_child_hit_dispatch / overlapping_children_consume_stops_dispatch / popup_menu_wheel_and_move_require_inside。
- 用户原话2（焦点导航/多分栏鼠标/输入框删除键/详情页滚轮/反哺库控件）通过：lingshu_tui_pages.h:140,150,184-186,221-222,239-243 与 lingshu_tui_pages.cpp:560-576 内容区鼠标优先交 TuiPageDef::on_mouse_ 并点击同步 focus_=page，五页分别注册 def.on_mouse_（chat.cpp:934、library.cpp:509、model_search.cpp:750、model_server.cpp:732、settings.cpp:976）；各页含 hover/点击/滚轮（search_page_logic.h:476-490,586-655；tui_page_settings.cpp:727-802；tui_page_library.cpp:421-447；tui_page_model_server.cpp:484-515；tui_page_chat.cpp:597-613）；Tab 三面板/分区循环、Esc 回导航；搜索页 search_page_logic.h:333-334,348-350,415-425 排除 0x0100-0x03FF 非字符码并把退格/Delete 送 edit_query；详情列滚轮仅在 detail_readme_rect 命中（search_page_logic.h:642-647、T10A Q3 修复，test_lingshu_model_search.cpp:329-351 钉住）。
- 用户原话3（ctrl+d 背景空白，建议填充背景）通过：lingshu_tui_pages.cpp:820-867 tui_overlay_draw 先整屏 oc::bg 压暗再以 oc::input_bg 填实居中面板（含边框/空白行/短行右侧），draw_titled_border 与 draw_text_bounded 背景统一 oc::input_bg；test_lingshu_tui_pages.cpp:707 overlay_draw_fills_panel_background 逐格断言；tui_overlay_lines 与 10s 轮询未改。
- 用户原话4（当前只有导航栏响应鼠标）通过：同原话1/2，五页内容区均经 on_mouse_ 直投，无需先切焦点；导航 hover/切页/滚轮与内容区优先分发已实测。
- 用户原话5（对话界面有些问题，后续在说）保持未动：未做 Chat 业务行为改动，tui_page_chat.cpp 仅在 T10A 鼠标接缝/焦点导航口径内注册 on_mouse_ 与输入/消息流直投，T10B/C 未触碰。
- 用户原话6（设置界面靠齐 LM Studio 格式）通过：纯终端实现，未引入 Window UI 构型；tui_page_settings.cpp:984-994 settings_param_key_order 11 键不变，:1132-1142 settings_param_groups 三组（Context and Offload 4 / Advanced 5 / Guardrails / Resource Budget 2）无重复全覆盖，:1144-1160 中文标签与 config.md:50 一致，:1173-1220 settings_display_lines 输出 ▾/▸ 分组标题、左标签右值、ON/OFF、[config兜底]/[默认] 与「采样（只读，未接入）」占位，:1230-1281 llama 与全局卡片按 Runtime / Engines & Frameworks 与 General / Hardware / Guardrails 重排；校验 settings_validate_edit(:1045-1062)/settings_apply_edit(:1064-1096) 仍与 --set 同源、先拦 model= 空名再校验，悬垂引用已修；test_lingshu_tui_settings.cpp 17/17 含 T10B 4 个新用例。
- 用户原话7（模型下载处展示同仓库其他量化变体）通过：model_variants.h 提供 is_gguf_path/variants_from_files/quant_tag_from_path/narrow_install_variant/prepare_install_files；command_router.cpp:536 do_variants 接 /api/command variants，:605-613 与 :699-702 支持 install 第二参数与校验后唯一一次 resolve 进度（不存在变体 0 次 progress）；tui_page_model_search.cpp:517-578 详情列 Download Options 与 README 共存，:521-522 detail_variant_rows 在 avail>=5 时保证 README 至少 3 行，:530-533 由 detail_status_line 显示变体失败原因，:589-674 键鼠命中含 wheel_variants/hover_variants/click_variants，llama 分支不显示；test_lingshu_variants.cpp 13/13（含 3 个修复用例）。
- C1–C10 逐条通过：C1 TUI 源无 LINGSHU_BUILD_UI 条件编译（仅注释与既有 ui_placeholder 占位），默认 Debug 配置 ling_shu 编译通过；C2 --TUI/--tui 登记、互斥退2、probe_health/spawn_self_server/wait_until_ready 复用、--help 含说明；C3 config/model/<owner>/<name>/params.json + 同目录 README.md、两级/一级与缺目录默认/写侧建目录；C4 全局键留 config.json、旧模型参数不迁移；C5 搜索详情 markdown_renderer 渲染魔搭 README、llama 分支无 readme；C6 search_cached 与双级 README/变体缓存命中 0 网络；C7 examples/灵枢/src/ui 全部 UI include 仅 UI/Terminal/**（17 条）+ 项目自有头，无 window::/declarative；C8 translate_key Ctrl 码页 0x0200-0x021F 与 is_non_text_key，test_terminal_ctrl_keys 与手册同步；C9 STANDARDS §7 十项逐条核对（见下）；C10 仅控制台 VT 与原始输入，terminal_ui_manager 尺寸/缩放，无 GUI/显示服务器依赖。
- STANDARDS §7 十项核对：1 命名蛇形/大驼峰/尾下划线/k 前缀/全大写宏——合规；2 命名空间 ui::terminal 与 lingshu 项目内部，无新缩写——合规；3 头源分离与蛇形文件名（新增头均在 examples/灵枢/src 项目内，库改动位于 include/UI/Terminal 对应同类头）——合规；4 §3.2 注释禁令：34 个 T10 相关 .h/.cpp 注释扫描仅 2 处历史既有（markdown_renderer.h:191 分隔线说明属 §3.1 允许、text_input.h:539 反引号 HEAD 已存在），新增文件 0 违规、新增注释 0 违规；5 新测试均 test_ 命名与 debug::test 并注册 CTest（test_terminal_control_mouse、test_lingshu_variants 等）；6 新增/变更库行为配测试覆盖且回归绿；7 test_ling_shu 聚合目标与 ling_shu Debug 构建通过；8 examples 仅灵枢交付物、9 PNG 完整未动；9 手册与代码同轮同步（tui.md/config.md/commands.md/model_scope.md/frontend.md 与 ui/Terminal 分册）；10 根文档分工未越界、5 本灵枢手册 202 条相对链接中 0 死链（Terminal 分册 7 条 ../../ 历史错层链接在 HEAD 已存在，非 T10A 新增；另 2 条为代码示例中的伪链接），tui.md/config.md §9.1 测试清单 12 处显式用例名与源码 DEBUG_TEST 一一对应。

## 验证方式与结果
独立复跑证据（本轮未复用实现轮证据）：构建前 Get-CimInstance Win32_Process 查无 cmake/ninja/make/cl/link/MSBuild；build 工具定向构建 ling_shu、test_terminal_control_mouse、test_terminal_mouse、test_terminal_new_controls、test_terminal_ui、test_terminal_layout、test_lingshu_tui_pages、test_lingshu_model_search、test_lingshu_tui_settings、test_lingshu_tui_server_chat、test_lingshu_variants（Debug，exit 0）及聚合 test_ling_shu（Debug，exit 0）；ctest --test-dir build -C Debug -R lingshu 全绿 31/31（17.47s）；T10 相关 10 项定向 ctest 10/10；T10A 9 项 + C8 test_terminal_ctrl_keys + test_terminal_input_utf8 均 Passed；直跑 DEBUG_TEST 计数：test_terminal_control_mouse 8/8、test_lingshu_tui_pages 24/24、test_lingshu_tui_settings 17/17、test_lingshu_model_search 21/21、test_lingshu_variants 13/13、test_lingshu_task_api 12/12。历史遗留取证：① test_terminal_list_view 定向构建复现 LNK2019（ansi_optimizer 未解析），git blame tests/ui/CMakeLists.txt:48 为 2026-08-22 历史行未链 ui_terminal，非本任务回归；② test_terminal_input_utf8 剪贴板占用为环境态，本轮直跑 7/7 通过；③ test_lingshu_task_api.rolling_retention 既有 a/b 完成顺序竞态，本轮 ctest 连跑 3 次均 Passed、直跑 12/12，其源文件与 examples/灵枢/src/task 均非 T10 修改；④ 8 月存量挂起三例 tests/ai/test_backward_batch_split.cpp(2026/8/24)、tests/communication/test_ffmpeg.cpp(2026/8/17)、tests/mycloud/test_client_network.cpp(2026/8/17) 对 lingshu/灵枢/UI/Terminal 引用计数 0，非本任务回归。边界：examples/灵枢/ui参考/ 9 PNG 完整（mtime 12/22 未动）；git diff --cached 空、未 git add/commit，HEAD 940a3bd2 由外部并行任务推进；根 CMakeLists.txt / cmake/Platform.cmake / tests/CMakeLists.txt / examples/灵枢/CMakeLists.txt mtime ≤ 12/23 未触碰用户并行路径，tests/ling_shu/CMakeLists.txt 与 tests/ui/CMakeLists.txt 仅含 T1–T10 灵枢测试注册；根 README/CHANGELOG/CONTEXT 尚未更新属 T8 P1-P4 待办，不计本轮失败。

## 未完成项
- 真实魔搭网络与真实控制台鼠标/视觉的人工验收仍需用户在真机按 ui参考 9 PNG 与 tui.md §9.2 清单确认（本轮为内存画布、纯函数与 CTest 覆盖）

## 遗留风险
（无）

## 下一步建议
结论：通过。可交父会话结束 T10 并最终结案；人工真机验收挂用户侧，根 README/CHANGELOG/CONTEXT 更新按 T8 P1-P4 独立待办处理。
