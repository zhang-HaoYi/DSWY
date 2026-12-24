# T10B-t10b-overlay-settings-修复轮

生成时间：2026-12-24T07:51:30.575Z
> 会话：s-31085c01b8

## 本轮目标
仅修复质量轮 Q1：同步 docs/开发手册/examples/灵枢/tui.md §9.1 自动化测试清单与 config.md §5 测试覆盖条目，登记 T10B 5 个新增 DEBUG_TEST 与 T10B 标记；不改代码、不 git add/commit、不碰用户并行路径

## 变更文件
- docs/开发手册/examples/灵枢/tui.md:286：test_lingshu_tui_pages 行标「T4 新增，T9/T10A/T10B 扩充」，覆盖末尾补「T10B 下载覆盖层面板背景填充（overlay_draw_fills_panel_background，逐格断言面板外压暗 oc::bg 与面板内含边框/空白行/短行右侧 oc::input_bg）」，对应 tests/ling_shu/test_lingshu_tui_pages.cpp:707
- docs/开发手册/examples/灵枢/tui.md:288：test_lingshu_tui_settings 行标「T6 新增，T10B 扩充」，覆盖末尾补 T10B 分组 11 键覆盖与中文标签、折叠与只读采样占位展示行、llama 与全局卡片、键鼠折展与空格开关及编辑校验，登记 4 个 DEBUG_TEST：lmstudio_param_groups_cover_eleven_keys(:586)、grouped_display_lines_fold_and_toggle(:617)、lmstudio_llama_and_global_cards(:701)、grouped_fold_key_mouse_and_edit(:771)
- docs/开发手册/examples/灵枢/config.md:139：T6 设置页编辑链路条目末尾补提 T10B 分组/折叠/只读采样占位测试并列 4 个用例名，附交叉链接 [tui.md](./tui.md) §9.1

## 关键决策
- 按手册现有表格风格仅做就地精确补记，未改任何源码、测试、CMake 或既有正文口径；未 git add/commit
- 显式写出 5 个 DEBUG_TEST 用例名便于 grep 与用例逐条核对，同时保留原有 T4/T6/T9/T10A 历史标记

## 验证方式与结果
回读 tui.md:286,288 与 config.md:139 三处原文确认格式与表格列完整；grep 核对 5 个用例名在 docs/开发手册/examples/灵枢 与 tests/ling_shu 两侧一一对应（pages.cpp:707；settings.cpp:586,617,701,771）；新增交叉链接 ./tui.md 目标存在；git diff --cached 空，未新增暂存；仅上述 2 个文档文件被本轮修改

## 未完成项
- 真实终端人工目视验收（Ctrl+D 背景与设置页分组折展）仍待用户真机确认
- 质量轮遗留风险：全量 ctest 受三个 8 月存量无关测试模态挂起影响；本轮仅做文档清单轻量复验，未复跑构建与 CTest

## 遗留风险
（无）

## 下一步建议
交父会话按 Q1 已修复判定复验，并安排质量轮再次确认 §9.1 测试清单同步后收尾 T10B
