# T1-config-per-model-质量轮

生成时间：2026-12-22T09:05:16.191Z
> 会话：s-a1cb615e76

## 本轮目标
对 T1 模型参数分目录迁移（实现轮+修复轮）做只读独立验收：路径/键面/流向逐条回读源码、独立重建+ctest 复跑、基线失败甄别、越界与 STANDARDS/C1/C4 检查、端到端抽验

## 变更文件
- 只读审查，未修改任何源码/手册；本轮唯一写入为本检查点文件
- 判据1 路径：grep 全仓旧写法（config/<owner>、exe_dir/config/<、config/Qwen/、config/my-local、config/<模型>、config/owner、config/publisher、config/发布者、config/%s）=0 命中；新路径 config/model/ 覆盖 16 个文件；model_config.cpp:160-161 拼 exe_dir/config/model/<rel>（k_config_dir_name:32 + k_model_dir_name:34）；model_params_relative_dir(model_config.cpp:130-149) 与 ModelScopeClient::model_dir_name(model_scope_client.cpp:360-380) 逻辑逐行等值
- 判据2 键面：is_model_param_key=9 运行+2 预算（model_config.cpp:180-182、42-51）；config.json 可写 10 键=is_writable_key(k_config_keys 6+v1 4, lingshu_config.cpp:94-101)；--set 缺 model= 改道报错（command_router.cpp:154-157，E2E 退 1）；--show 读新位置（command_router.cpp:320-346）、--run（role_run.cpp:195-216）、v1 ensure_model 双来源（v1_runtime.cpp:114-164，文件存在用模型侧含 0，缺文件回落 config.json 快照）；load_config 命中运行参数键仅告警不作来源（lingshu_config.cpp:587-596）；预算双来源在 config.md §1:23/49 与 §6.2:161 明文
- 判据3 独立复跑：构建前 16:50:33 无 cmake/ninja/make 进程；首次构建被 BUILD-EXEC-GUARD 拦、改用 build 工具后又遇并行任务的 mylib_runtime_hwinfo 未进 export set 的 CMake 错，按争用协议等待重试 → exit 0（model_config.cpp 编入 ling_shu 与全部 LINGSHU_RUNTIME_PARAMS_SRC 目标）；ctest --test-dir build/tests -C Release -R test_lingshu → 23/23 Passed、EXIT=0（本会话 build/Testing 可写，未走降级直跑路径），不复用实现轮输出
- 判据4 基线甄别：predict_uses_* — git show HEAD 证明 HEAD 的 resource_gate.cpp:346/354 已用 explicit_context_tokens 而 HEAD 测试仍叫 predict_uses_effective_context（:279）→ 基线即红、与 T1 无关，改写归 CHANGELOG T0 补尾条目；cleanup_guard — test_lingshu_run.cpp 与 cleanup_guard.h 工作区干净（末次提交 12-06/12-15），T1 未触碰其任何输入，独立复跑 test_lingshu_run Passed 1.94s；14:47:06 基线日志已被 15:56/16:42 的并行 ctest 覆盖无法回读，改用 git 归属分析（判据允许）
- 判据5 越界：16 个 T1 文件 diff 逐块回读，改动与两份检查点清单一致；test_lingshu_memory_budget.cpp 中 T1 足迹=两个 round-trip 用例改写+budget_params_text 助手+头注+include，并行 T0 足迹=predict_uses_explicit_context 改名与新增断言（CHANGELOG T0 补尾明确认领）；config.md 同样混载 T0 的 §1.1 三级判定/probe_error 段（T0 条目认领「config.md 同步 probe_error/三级判定/提交上限」）；无归属 T1 的无关改动
- 判据6 STANDARDS：16 文件注释 0 反引号/0 emoji/0 真 ** 加粗（仅 Doxygen /** 起始符）；test_lingshu_model_config 为 DEBUG_TEST+add_test（tests/ling_shu/CMakeLists.txt:525）并挂聚合；config.md/commands.md/roles.md/cli.md/两份 README 同轮更新且与代码一致；发现 4 处低危文档/注释瑕疵（见问题清单）
- 判据7 C1/C4：16 文件 LINGSHU_BUILD_UI 与 ui/ 头 0 命中；全局键消费方回读确认 role_server.cpp:472-475、role_forward.cpp:51、resource_api.cpp:258、v1_api.cpp:295-296 均读 load_config 且其读取路径未被 T1 改动；旧值生效由 legacy 用例（test_lingshu_model_config.cpp:305-308/331 port=9011）与 E2E 全局键读写证实
- 判据8 端到端（临时目录 %TEMP%\t1_qual_e2e + 自起 --server --port 9917）：--set model=Qwen/Qwen2.5-7B context_length=8192 mlock=1 context_budget_tokens=4096 退 0，落盘 config\model\Qwen\Qwen2.5-7B\params.json 11 键齐全；不带 model= 退 1 且报 config/model/<模型>/params.json 改道文案；--set port=9047 退 0 只写 config.json；--show 该模型 context_length=8192、来源=params.json 退 0；/api/command 原始 show：model_runtime_params 11 键、memory_budget_config={context_budget_tokens:4096,kv_cache_budget_bytes:0}（补齐修复轮遗留的预算端到端证据）；--help 分流量两段 11 键逐个列出；--stop 退 0 无残留进程，临时目录已删、仓库树无残留

## 关键决策
（无）

## 验证方式与结果
独立构建 exit 0 + ctest --test-dir build/tests -C Release -R test_lingshu 23/23 Passed EXIT=0（含 test_lingshu_run、test_lingshu_memory_budget、test_lingshu_model_config）；E2E 六条命令行为与最终口径一致；grep 旧路径 0 命中；注释禁令 0 违规

## 未完成项
- 14:47:06 基线 LastTest.log 已被并行 ctest 覆盖，cleanup_guard 的基线红只能靠 git 归属+当前绿推定，无法直接回读日志原文
- 并行 T0/T2 在 test_lingshu_memory_budget.cpp 与 config.md 的改动与 T1 同文件未提交混载，git 无法按行拆分归属，只能凭 CHANGELOG 认领条目与 T1 检点清单交叉印证

## 遗留风险
（无）

## 下一步建议
lead 审阅问题清单（4 处低危文档/注释瑕疵 + 预算键是否补降级告警的口径裁定）；通过后 T1 可收口，后续任务照旧（README.md 内容回写归 T5）
