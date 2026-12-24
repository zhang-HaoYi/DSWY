# T6-tui-settings-library-实现轮

生成时间：2026-12-23T11:42:22.514Z
> 会话：s-ef1f6816eb

## 本轮目标
T6 Settings 页与 Library 页实现：参数编辑复用 T1 配置模块与 --set 校验链（model= 口径 + gguf 固定内参越界拦截）、llama 版本信息区静态展示（--search llama 数据，进度归 T5 下载覆盖层 Ctrl+D）、库页 scan_installed_models 扫描 + Model Information 详情 + 走既有 forward/run 协议的加载动作；手册同步与 DEBUG_TEST 注册 CTest。

## 变更文件
- 新增 examples/灵枢/src/ui/tui_page_settings.h/.cpp：设置页静态自注册（focusable_）；三分区 ←/→ 切换（参数编辑 / llama 版本信息 / 全局只读）；纯函数 settings_param_key_order（11 键面）、settings_resolve_param_value（模型侧优先含 0 -> config.json 兜底带降级告警 -> 内置默认）、settings_param_rows、settings_validate_edit（validate_config_value 形态 + validate_runtime_params gguf 越界，与 --set 同源）、settings_apply_edit（缺 model= 拒绝 -> 键面 -> 形态 -> 固定内参 -> write_model_params）、settings_parse_llama_releases；llama 区经后端 /api/command search llama（search_cached 命中 0 网络）后台线程取数，V 强制刷新；模型名与值输入用库件 text_input，参数列表用 list_view
- 新增 examples/灵枢/src/ui/tui_page_library.h/.cpp：模型库页静态自注册；library_scan_rows（复用 scan_installed_models 两层口径）、library_detail_fields（Model Information 键值）、library_sse_error_text（与 run_chat classify_sse_payload 同口径）、library_running_state（running_models 口径）；加载动作走既有 run 协议 POST /lingshu/v1/chat/completions（max_tokens=1）触发后端 V1Runtime::ensure_model（与 --run 同链路），运行状态经 forward_task GET /api/task 回读；分栏用库件 layout.h split_bounds；后台线程 + 进程级泄漏单例规避退出竞态
- 新增 tests/ling_shu/test_lingshu_tui_settings.cpp：10 用例（键面顺序 / 取值三来源 / 校验复用路径与越界 / apply 落盘与拒绝 / 伪造最小 GGUF 走完整 apply 链越界拦截 / 行来源优先级 / llama releases 解析 / 两层扫描 / 详情键值 / SSE 错误与运行状态 / 页面 draw+on_key 冒烟）+ debug::test main
- examples/灵枢/CMakeLists.txt：LINGSHU_SOURCES 追加 tui_page_settings.h/.cpp 与 tui_page_library.h/.cpp 四行（即时重读后最小编辑）
- tests/ling_shu/CMakeLists.txt：文末追加 test_lingshu_tui_settings 独立目标块 + test_ling_shu 聚合依赖（即时重读后追加，不改既有行）
- docs/开发手册/examples/灵枢/tui.md：TOC 增一行、§9.1 测试表增一行、新增 §10 T6 页面：模型库与设置（10.1 库页 / 10.2 设置页三分区 / 10.3 人工验收补充，注明进度见下载覆盖层 Ctrl+D）
- docs/开发手册/examples/灵枢/config.md：§6.4 四条链路表增 TUI 设置页行（settings_apply_edit 与 --set 同口径）、§5 测试清单增 test_lingshu_tui_settings 覆盖条目

## 关键决策
（无）

## 验证方式与结果
构建（Build 工具串行化，构建前确认无活跃 cmake/ninja/cl/MSBuild）：cmake --build build --target test_lingshu_tui_settings --config Debug 与 ling_shu --config Debug 均 exit 0，ling_shu.vcxproj 含两个 T6 页面 TU 且 exe 新于源码；测试 ctest --test-dir build -C Debug -R "lingshu"：首轮 29/29 全过（test_lingshu_tui、test_lingshu_tui_pages、test_lingshu_tui_settings 均 Passed），补冒烟用例后 30 项中 28 过——test_lingshu_inventory.snapshot_detects_real_changes 偶发（复跑 Passed，非本任务路径）、test_lingshu_tui_server_chat Not Run（T7 同轮刚注册、其 exe 尚未构建，属伙伴在途）；C7 grep：T6 四文件 include 只有 UI/Terminal/** 与本例自有头（ui/commands/config/roles/server/parser/communication），无 Window/declarative/sidebar/dock/toolbar、无 window::、无 #ifdef LINGSHU_BUILD_UI；STANDARDS 注释禁令 grep 无反引号/排版 **/emoji（仅 Doxygen /** 开头）；键位无 Ctrl+H/I/J/M/V，Ctrl+D 交全局不消费

## 未完成项
- 人工验收项未跑（真实控制台）：设置页编辑落盘与越界报错视觉、三分区切换、llama 区取数、库页扫描/加载/回读运行状态（tui.md §10.3 清单）
- 库页加载与设置页 llama 取数为后台 detached 线程，长请求（llama-server 首启数十秒、GitHub 取数）期间状态行只在完成后刷新，无进度动画
- test_lingshu_inventory 偶发 1 例与 T7 的 test_lingshu_tui_server_chat 未构建属并行轮外部项，已复跑确认

## 遗留风险
- 共享文件并行编辑：examples/灵枢/CMakeLists.txt、tests/ling_shu/CMakeLists.txt、tui.md 均已即时重读后最小靶向编辑，后续伙伴再改需同样纪律
- text_input 无 set_area：焦点/区域变化时按新区域重建输入框并保留文本，光标会复位到行尾（可接受的交互折衷）
- 加载动作依赖后端 v1_auth 与 lingshu.ctl 令牌：令牌缺失时请求可能 401，状态行显示后端错误原文
- 页面状态为进程级泄漏单例（new 不析构）：换取后台线程写入无退出竞态，代价是进程退出时不回收（有意为之，已注释说明）

## 下一步建议
质量轮独立复跑（复构建 + ctest -R lingshu 全量 + C7/STANDARDS 复核，不复用本实现轮证据）；人工验收清单交用户；如 T5/T7 章节写入 tui.md 需注意 §10 并存
