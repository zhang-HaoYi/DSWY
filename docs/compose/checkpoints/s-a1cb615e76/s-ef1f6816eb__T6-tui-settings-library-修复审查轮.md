# T6-tui-settings-library-修复审查轮

生成时间：2026-12-23T12:56:49.373Z
> 会话：s-ef1f6816eb

## 本轮目标
复核 T6 修复轮三问题闭环：P1 running_status_/library_status_line 真实接线（非只写不读）、P2 三处文案与实际来源标注一致且取值逻辑未动、P3 可视高 bounds.height-4 仅作用于非参数分区，并独立复跑。

## 变更文件
- （只读复核，未改任何代码/文档；唯一写入为本检查点）P1 接线真实：tui_page_library.cpp:393-401 状态行经 library_status_line(get_status, running_status_, running_fetching_) 拼装；:198-203 请求先写 kReadbackInProgress，线程 :210-225 写 running_status_ 后 set_status(终态) 覆盖请求提示；:182 refresh_detail 调 library_running_display（回读失败不回落「未加载」）；:450-452 U 键先 set_status(kReadbackRequestHint) 再 start_running_refresh（时序正确）；:335-342 running_version_ 递增后失效详情缓存，回读终态下帧进入详情栏（.cpp:499-500 空串才显示「未加载」）
- 新用例 library_readback_status_visible（test_lingshu_tui_settings.cpp:455-511）断言的是真实接线所依赖的函数：library_status_line / library_running_display / library_detail_fields 均在 .cpp:401/:182/:184 实际调用，非只写不读
- P2 三处文案一致：tui_page_settings.h:76-77 头注、.cpp:397-401 模型行注「（未设置，无模型侧文件，参数按 config 兜底/内置默认标注来源）」、:654-657 清空提示同口径；取值逻辑未动（:792 load_config_legacy_params 仍读 config.json，:799 settings_resolve_param_value 逐行标源，:809-854 settings_apply_edit 仍 is_model_param_key→validate_config_value(:813-814 与 --set 同一实现)→write_model_params）；grep「显示内置默认」全仓仅 2 处，均在 models 详情 params.json 落盘字段语境（tui_page_library.cpp:498、test:418），模型行语境为 0
- P3：settings_lines_visible_height(bounds.height)=max(1, height-4) 仅在 settings_page_key:596 计算、:600 非参数分区分支传入 settings_lines_section_key→handle_lines_scroll_key(:526 settings_max_scroll)；参数分区走 :666-731（list_.handle_key / selected_row），滚动未动；draw_lines_section:465 body_height=inner.height-2 与 -4 口径一致；新用例 lines_section_scroll_bounds（test:514-528）断言 visible(20)=16、settings_max_scroll(30,16)+16<=30，并钉住旧 -6 口径差异
- 手册同步核对：tui.md:284 测试覆盖清单、:331 运行状态行回读口径、:372 §10.3 模型库加载行（回读中→回读成功/回读失败: <error>、详情栏显示回读失败而非 未加载）与代码一致

## 关键决策
（无）

## 验证方式与结果
构建前无活跃构建进程；build 四目标 exit 0（test_lingshu_tui_settings 与 ling_shu 重编通过）,ctest --test-dir build -C Debug -R lingshu → 100% passed 0 failed out of 30（test_lingshu_tui_settings Passed，Total 15.12s）,直跑 build/tests/Debug/ling_shu/test_lingshu_tui_settings.exe → 13 tests ran / PASSED 13 / EXIT=0（含 library_readback_status_visible、lines_section_scroll_bounds 两个新用例）,轮询纪律抽查：tui_page_settings.cpp grep /api/task|poll|轮询 → 0 命中；tui_page_library.cpp 仅 :210 forward_task 一次性回读（含首帧 :333 一次），无自建轮询

## 未完成项
- tui.md §10.3 五项真实控制台人工验收未跑（归用户）
- 回读失败状态/详情为纯逻辑断言，后端不可达/401 真实集成验证归人工验收

## 遗留风险
- 回读完成 set_status 无条件覆盖：回读期间更晚动作提示存在极小窗口被终态覆盖（修复轮已记录，本轮未见实际触发路径）
- 工作区含用户/伙伴并发改动（rhi、ai 文档等 96 条 porcelain），本轮复核只读，未触碰

## 下一步建议
交 T8 最终质量轮；§10.3 人工验收清单交用户
