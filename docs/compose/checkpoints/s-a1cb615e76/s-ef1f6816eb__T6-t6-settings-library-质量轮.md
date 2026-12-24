# T6-t6-settings-library-质量轮

生成时间：2026-12-23T12:18:56.940Z
> 会话：s-ef1f6816eb

## 本轮目标
T6 Settings 页 + Library 页质量轮独立验收：参数编辑与 --set 逐段同源、新裁定轮询纪律、Library 加载走既有 v1 ensure_model 链路、后台 detached 线程退出竞态、tui.md §10 与 config.md 同步、C7/C10 与 STANDARDS，并独立复跑构建与 ctest -R lingshu（不复用实现轮证据）

## 变更文件
- 只读审查：tui_page_settings.h(135)/.cpp(888)、tui_page_library.h(65)/.cpp(525)、tests/ling_shu/test_lingshu_tui_settings.cpp(490)，逐段对照 command_router.cpp do_set(121-207)、model_config.cpp load/write(184-332)、runtime_params.cpp validate_runtime_params(387-413)、lingshu_config.cpp validate_config_value(314)/load_config(380)/legacy 键告警(636-651)、v1_runtime.cpp ensure_model(120-219)
- 独立复跑（构建前确认无 cmake/ninja/cl/MSBuild 活跃进程，等待 T7 构建退净后执行）：build target test_lingshu_tui_settings exit 0，build target ling_shu exit 0（ling_shu.vcxproj 545-548 含两页 TU，exe 20:07:21 新于源码 19:31）
- ctest --test-dir build -C Debug -R lingshu：首轮 29/30（test_lingshu_run_api 三用例均 PASSED 后在退出期 register_onexit_function 处 SEGFAULT，属进程拉起型偶发）；该例单跑复跑 Passed；第二轮全量 30/30 100%（test_lingshu_tui / test_lingshu_tui_pages / test_lingshu_tui_settings 三例每轮 Passed）
- 问题1（功能）tui_page_library.cpp:71/194/214：running_status_ 只写不读，回读失败/回读中状态永不显示
- 问题2（提示自相矛盾）tui_page_settings.cpp:76/:398/:651 声称空模型名「显示内置默认」，实际 :786-797 仍读 config.json 历史值并标 [config兜底]（:129/:766）
- 问题3（滚动钳制差 2）tui_page_settings.cpp:592 visible_height=bounds.height-6 仅用于非参数分区，而 :462 行块高 inner.height-2=bounds.height-4，可多滚 2 行留 2 空行

## 关键决策
（无）

## 验证方式与结果
构建两目标 exit 0；ctest 第二轮 30/30（Total 17.55s）；11 键面与 runtime_param_defaults 9 键+budget_config_keys 2 键逐一对齐；settings_apply_edit 顺序 缺 model= 拒绝 -> is_model_param_key -> validate_config_value -> validate_runtime_params -> write_model_params 与 do_set 同源（gguf 越界文案完全一致）；C7 grep 无 Window/declarative/window::，C10 仅 parser/json/json_value.h，注释禁令 grep 无反引号/排版 **/emoji，命名符合 §1.1；tui.md §9.1/§10/§10.3 与 config.md §5:137、§6.4:180 同步核对通过；settings/library 均无自建 /api/task 轮询（仅 forward_task 一次性回读），llama 进度指向 Ctrl+D 覆盖层

## 未完成项
- tui.md §10.3 人工验收清单（真实控制台）5 项未跑，交用户
- 三处问题待修复轮：running_status_ 接入状态行、空模型名提示与实际来源一致、非参数分区滚动可视高改 bounds.height-4

## 遗留风险
- 工作区 HEAD 已为 71f0abf0（任务给定基线 8837e8f0 是其祖先，其间 4 个提交含用户与伙伴改动），审查以当前树为准
- T7 于 20:03 并发构建 test_lingshu_tui_server_chat.exe，本轮 ctest 与之并行负载，首轮 run_api 偶发或与此有关
- 后台 detached 线程依赖进程级泄漏单例（new 不析构）规避退出竞态，已读码确认线程只写单例成员、不触碰已析构对象，退出不炸不悬挂

## 下一步建议
把三处问题交修复轮；人工验收清单交用户；最终由 T8 做全量跨模块验收
