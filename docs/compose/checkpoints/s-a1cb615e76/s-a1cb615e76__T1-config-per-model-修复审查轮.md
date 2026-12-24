# T1-config-per-model-修复审查轮

生成时间：2026-12-22T11:56:19.976Z
> 会话：s-a1cb615e76

## 本轮目标
复核修复轮二批的 5 项闭环（只读回读 + 独立复跑测试，不重跑全量质量轮）

## 变更文件
- 只读复核，未改任何源码/手册；本轮唯一写入为本检查点文件
- 项1 通过：lingshu_config.h:167-171 已改为「共 10 键：port、models_dir、外部四键与 v1 四键可写…运行参数键与资源预算键一律不写入本文件：命中即报错并提示带 model=」，原「预算两键可写」与「数值型预算键存 JSON number」表述已删除
- 项2 通过：roles.md:74 签名改为 build_run_launch_plan(model_name, cfg.models_dir, params, 0, …, context_budget_tokens)，并注明末参取自该模型 params.json（缺文件 0）、由 role_run.cpp 从 params 解析不再读 cfg，与 role_run.cpp:195-225 实现一致
- 项3 通过：config.md:168 §6.3 据实修正——键值类错误写入前拒绝；model= 名畸形要到 write_model_params 才判出（command_router.cpp:185 先写 config.json、:189 后校验模型名），属跨文件边缘半程写，模型键侧未建目录/文件、修正后重试即可
- 项4 通过：lingshu_config.cpp:110-111 注释改为「只列 config.json 的 10 个可写键；模型参数 11 键不在本列表」；test_lingshu_model_config.cpp:162 注释改为「落盘键面 = 11 个模型参数键齐全（默认打底 + 本次 k=v），先按运行参数键面逐个核对」
- 项5 通过：load_config 预算降级告警已实现（lingshu_config.cpp:490-492 与 :506-508，文案含「已降级为全局兜底」与「config/model/<模型>/params.json」），告警在解析赋值之前 emplace、解析分支不变（:496/:512 照常读入兜底快照），只告警不改数据流；legacy 用例新增断言（test_lingshu_model_config.cpp:320-329 检查警告含 kv_cache_budget_bytes+全局兜底+config/model/，:317-318 断言兜底值 536870912/16384 仍读入）；config.md §3:109（load_config 行「命中存量预算键时记一条降级告警」）与 §6.2:161（完整文案与只告警不改数据流）均已记述

## 关键决策
（无）

## 验证方式与结果
构建前 19:53:53 无活跃 cmake/ninja/make/ctest 进程；cmake --build build --config Release --target ling_shu test_ling_shu → exit 0（一次成功，无争用）；ctest --test-dir build/tests -C Release -R test_lingshu → 23/23 Passed、EXIT=0、17.95s，其中 test_lingshu_model_config 0.17s Passed（含新增降级告警断言）、test_lingshu_config 与 test_lingshu_memory_budget 均 Passed

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
5 项已闭环，T1 可交 lead 收口；后续任务照旧（params.json 同目录 README.md 内容回写归 T5）

---

# T1-config-per-model-修复审查轮

生成时间：2026-12-22T14:03:41.148Z
> 会话：s-a1cb615e76

## 本轮目标
复核 fix-t1 的 k 常量命名整改是否闭环（只读复核 + 复跑 test_lingshu_model_config）

## 变更文件
- 第1条通过：model_config.cpp 内四个常量已为 kConfigDirName/kModelDirName/kParamsFileName/kReadmeFileName（L32/34/36/38），全仓 grep k_config_dir_name|k_model_dir_name|k_params_file_name|k_readme_file_name 零命中，model_config.cpp 内 k_ 蛇形残留为 0，model_config.h 无 k_ 残留
- 第2条通过（附口径说明）：model_config.cpp/.h 在 git status 中为未跟踪新文件（??），git diff 对其输出为空，故无『顺手改动』可呈现；改名范围用交叉 grep 证明——新常量名全仓仅出现在 model_config.cpp，旧名全仓零命中；存量 lingshu_config.cpp 仍保留 24 处 k_ 蛇形常量（k_config_keys/k_llama_backend_values 等）确认未被动
- 第3条通过：构建前两次探测均 NO_ACTIVE_BUILD_PROCESSES（cmake/ninja/make/cl/link/msbuild 无活跃进程，无争用），cmake --build build --target test_lingshu_model_config exit 0（model_config.cpp 参与编译），复跑测试 8/8 PASSED、EXITCODE=0
- 第4条通过：全仓 grep 四个旧常量名（含 docs/开发手册 与 tests/）零命中，手册与测试无逐字引用旧名残留

## 关键决策
（无）

## 验证方式与结果
grep 旧名全仓=0；grep 新名全仓仅 model_config.cpp 8 处；lingshu_config.cpp k_ 蛇形=24 处（存量未动）；构建前进程探测 NO_ACTIVE_BUILD_PROCESSES；cmake --build exit 0；test_lingshu_model_config.exe 输出 [==========] 8 tests ran / [ PASSED ] 8 / EXITCODE=0

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
无——T1 k 常量命名整改闭环，可进入后续任务
