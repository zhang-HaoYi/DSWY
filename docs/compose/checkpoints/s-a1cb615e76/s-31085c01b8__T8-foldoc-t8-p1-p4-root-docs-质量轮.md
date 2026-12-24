# T8-foldoc-t8-p1-p4-root-docs-质量轮

生成时间：2026-12-24T08:43:39.096Z
> 会话：s-31085c01b8

## 本轮目标
只读复核 T8 P1–P4 四文档实现轮检查点：§9 职责与体量、版本指针与日期、用户裁定与七项原话、T10 事实准确性、examples 单测清单与鼠标交付、链接与边界。

## 变更文件
- （只读质量轮，未修改任何文件，未 git add/commit）

## 关键决策
- 判定：通过。六项判据全部满足，未发现本轮引入的越界、死链、捏造或夸大；2 条非阻断观察（examples/灵枢/README.md:13 预存目录锚点不匹配；CONTEXT.md:20 要点含 31/31 计数，属 §9.2 摘要级与预存里程碑风格边界）不作为否决项。

## 验证方式与结果
1. §9 职责与体量：README.md 665 行 ≤2000，仅门面摘要与链接（:5-6,:10,:485），无流水/验证台账/另写规范；CHANGELOG.md:10-40 为 2026-12-24 唯一详载条目 31 行 ≤120（Added/Changed/Fixed/验证/挂账），全文件日期倒序 0 逆序；CONTEXT.md 242 行 ≤600，实测最大单格 2296 字符 ≤4000（:12 活跃方向；其余 ≤687），仅状态/里程碑一句话要点/已知问题，无逐用例台账。,2. 版本指针：cmake/Variables.cmake:10-13 MYLIB_VERSION=1.14.35；README.md:5-6、CHANGELOG.md:5-6、CONTEXT.md:5,11 三处均为 1.14.35 / 2026-12-24，日期取最新 [Unreleased] 条目 CHANGELOG.md:10，一致。,3. 用户原话逐字：CHANGELOG.md:12 三条裁定原话与七项人工验收原话逐字匹配（含「完整的，但注意，本期不引入window ui构型。」「不要全量构建，只构建你更改过的测试内容」「如果分栏界面为项目自行编写，走反哺路径反哺进库。」及第 5 项「对话界面，有些问题，后续在说」）；第 5 项在 CHANGELOG.md:34、CONTEXT.md:14,185、examples/灵枢/README.md:267 一致挂账待用户补充，未自行发挥。,4. 事实准确性（对照 T10-t10-final-quality-round-质量轮.md:13-25）：灵枢定向 ctest 31/31（17.47s）、test_terminal_control_mouse 8/8、test_lingshu_tui_pages 24/24、tui_settings 17/17、model_search 21/21、variants 13/13、task_api 12/12、T10A 9/9、C1–C10、STANDARDS §7 十项、5 本手册 202 链接零死链均与 T10 一致；七项结论与挂账清单（真机/魔搭网络验收、第 5 项、LINGSHU_BUILD_UI=ON 未建、test_terminal_list_view LNK2019、10 条历史死链、POSIX enable_raw_mode、约 5s 卡帧、ssh/ConPTY 未实测、rolling_retention 竞态、变体缓存无失效入口）无夸大或捏造。,5. examples/灵枢/README.md:63 单测清单与 tests/ling_shu/CMakeLists.txt 的 31 个 add_test 目标逐一核对一致（另有夹具 test_lingshu_fake_llama_fixture，见 CMakeLists.txt:511），与 tests/ui/CMakeLists.txt:18,22,25,28 的 test_terminal_ctrl_keys/_mouse/_layout/_control_mouse 一致；:81,:267 鼠标/覆盖层/量化变体/挂账描述与 lingshu_tui_pages.cpp:566,820-867、tui_page_model_search.cpp、tui_page_settings.cpp:1132,1217 及 event_handler.h:31-32 一致。,6. 链接与边界：四文档 239 条仓库内文件链接 0 死链（与实现轮检查点一致），13 条目录锚点中 12 条命中；git diff --cached 空（未 git add/commit）；16:20 后仓库内仅四份文档 mtime 更新，无本轮删除文件；examples/灵枢/ui参考/终端ui TUI/ 9 PNG 未动；未碰用户并行路径。

## 未完成项
- 非阻断观察 1（预存）：examples/灵枢/README.md:13 目录锚点 #3-命令矩阵9-种启动模式--stop 与 GitHub 锚点生成规则下 :67 标题「## 3. 命令矩阵（9 种启动模式 + --stop）」不匹配（预期 #3-命令矩阵9-种启动模式----stop）；该行 HEAD 未改，非本轮引入，239 条文件链接仍 0 死链。
- 非阻断观察 2（摘要边界）：CONTEXT.md:20 里程碑要点含「灵枢 ctest 31/31、C1–C10 与 STANDARDS §7 十项通过」计数/核对结论，略触 §9.2「验证台账级细节归 CHANGELOG」，但属一句话要点且与 CONTEXT.md:23,25 预存里程碑风格一致，不构成越界详载。

## 遗留风险
（无）

## 下一步建议
交父会话：判定通过，可进入 finalize；两条非阻断观察供后续文档维护时顺手处理（勿在本轮扩大范围）。
