# T10B-t10b-overlay-settings-实现轮

生成时间：2026-12-24T07:45:11.107Z
> 会话：s-31085c01b8

## 本轮目标
实现灵枢 TUI 人工验收第 3 项（Ctrl+D 覆盖层背景填充）与第 6 项（设置页靠齐 LM Studio 分组格式，纯终端），并同步手册与 DEBUG_TEST。

## 变更文件
- examples/灵枢/src/ui/lingshu_tui_pages.cpp：覆盖层整屏压暗 + 面板填实 oc::input_bg，边框/文本行背景统一。
- examples/灵枢/src/ui/tui_page_settings.h：新增 SettingsParamGroupDef / SettingsDisplayKind / SettingsDisplayLine 与 settings_param_groups / settings_param_label / settings_default_collapsed / settings_display_value / settings_display_lines / settings_param_visible_height / settings_param_max_scroll / settings_llama_card_lines / settings_global_card_lines 纯函数声明。
- examples/灵枢/src/ui/tui_page_settings.cpp：实现上述纯函数；参数分区改为分组展示与自定义 list_view 渲染；Enter/空格/鼠标折展与字段编辑；llama/全局卡片展示行；修复 reload_rows 后悬垂引用。
- tests/ling_shu/test_lingshu_tui_pages.cpp：新增 overlay_draw_fills_panel_background，钉住面板内空白格与边框均为 oc::input_bg、面板外为 oc::bg。
- tests/ling_shu/test_lingshu_tui_settings.cpp：新增 4 个 DEBUG_TEST（11 键分组覆盖与中文标签、展示行折叠/ON-OFF/来源/滚动协同、llama 与全局卡片、折展键鼠交互与编辑校验不变）。
- docs/开发手册/examples/灵枢/tui.md：同步 §6.1/§6.2/§10.2/§10.3/§11.3/§11.4。
- docs/开发手册/examples/灵枢/config.md：同步 §1 中文标签与 §6.4 TUI 设置页口径。

## 关键决策
- 第 3 项：tui_overlay_draw 先以 oc::bg 填实整屏压暗，再以 canvas::draw_rect(..., fill_mode::filled) 把居中面板（含边框内整块）填为 oc::input_bg，边框与文本行背景统一 oc::input_bg，彻底遮挡底层五页；tui_overlay_lines 与 10s 轮询逻辑不动。
- 第 6 项：11 键语义/三来源取值/gguf 越界校验/--set 同源/model= 必需/全局快捷键分工全部不变；新增三组纯数据分组 Context and Offload、Advanced、Guardrails / Resource Budget，折叠态驱动 settings_display_lines 生成展示行，底部一行明确标注「采样（只读，未接入）」。
- 分组标题 Enter/空格与鼠标单击折叠，字段 Enter 进值编辑、空格切 0/1 显示 ON/OFF 并配 primitives::draw_checkbox；展开组左侧强调条、左标签右对齐数值，复用 list_view 的 highlight/scroll/hover 与 text_utils，不回退 T10A 鼠标行为。
- llama 分区按 Runtime / Engines & Frameworks 卡片重排（settings_llama_card_lines），全局只读分区按 General / Hardware / Guardrails 卡片重排（settings_global_card_lines），保留 V 强制刷新、R 重读与 Ctrl+D 进度指引。
- 修复 reload_rows 后沿用旧 SettingsParamRow& 导致悬垂引用的既有隐患（写入状态行前先拷贝 key 字符串）。

## 验证方式与结果
定向构建（每次构建前 Get-CimInstance Win32_Process 确认无 cmake/ninja/make/cl/link/MSBuild）：test_lingshu_tui_pages、test_lingshu_tui_settings、test_lingshu_model_search、test_lingshu_tui_server_chat、ling_shu 全部 Debug 编译通过（EXIT 0）。,ctest --test-dir build -C Debug -R "lingshu|ling_shu" --output-on-failure -j 4：30/30 全绿（含本轮 5 个新增用例与既有 11 键/校验/覆盖层用例）。,自查 STANDARDS §3.2（变更注释无加粗/反引号/围栏/emoji）、§4（新行为配 DEBUG_TEST 并注册 CTest）、§6（手册同轮同步）、§7、§8（复用 list_view/canvas::draw_rect/primitives::draw_checkbox/text_utils）、C7（只 include UI/Terminal 与本例自有头）、C9；ui参考 9 张 PNG 未动；根 README/CHANGELOG/CONTEXT 未动；未 git add/commit。

## 未完成项
- 全量 ctest -C Debug 未跑完：与本次改动无关的既有测试 test_backward_batch_split（vector subscript out of range）、test_ffmpeg、test_client_network 弹出 CRT Debug Assertion/abort 模态框导致挂起；本轮按用户裁定只定向构建并回归灵枢相关 30 个测试。

## 遗留风险
- 全量 ctest 受上述三个无关测试模态挂起影响，无法在子代理轮内给出全仓全绿证据；需父会话或对应用例负责人处置。
- 真实终端下的视觉排版（窄宽折行、CJK 渲染）仅经内存画布断言与参考图对照，未做实机人工目视验收。

## 下一步建议
把本轮检查点交回父会话汇总；质量轮独立复跑灵枢 30 个测试并按需人工目视核对 Ctrl+D 背景与设置页三分区。,若需全仓 ctest 全绿，请另行处理 test_backward_batch_split / test_ffmpeg / test_client_network 的既有调试断言。
