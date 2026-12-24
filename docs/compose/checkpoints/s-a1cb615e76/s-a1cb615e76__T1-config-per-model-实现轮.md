# T1-config-per-model-实现轮

生成时间：2026-12-22T07:58:25.365Z
> 会话：s-a1cb615e76

## 本轮目标
把灵枢模型运行参数从 exe 旁 config.json 拆到 程序所在位置/config/<owner>/<name>/params.json（LM Studio 两级目录同构），接通 --set/--show/--run 三条链路，落地 C4 兼容裁定（旧 config.json 运行参数键不迁移不读取、全局键照常生效），新增 DEBUG_TEST 测试并注册 CTest，手册与 README 同轮更新。

## 变更文件
- examples/灵枢/src/config/model_config.h（新增）：路径拼装 model_params_relative_dir / model_params_dir / model_params_file / model_readme_file，读侧 load_model_params，写侧 write_model_params 的声明与口径头注
- examples/灵枢/src/config/model_config.cpp（新增）：两级/单级目录拼装（与 model_dir_name 同规则）、params.json 解析合并（缺目录缺文件回内置默认且不写盘、损坏回默认记告警）、写侧建目录 + 内置默认打底 + 合并 k=v + 原子写
- examples/灵枢/src/config/lingshu_config.h：公开 read_text_file / validate_config_value / atomic_write_text_file 三个共用能力，头注改为 T1 键面（运行参数键迁出 config.json）
- examples/灵枢/src/config/lingshu_config.cpp：三函数移出匿名命名空间并公开；is_writable_key 剔除运行参数键；write_config_pairs 命中运行参数键报错并提示带 model=；allowed_keys_text 改为 11 键 + 改道提示；load_config 命中运行参数键记迁移告警（不作为参数来源，C4）
- examples/灵枢/src/commands/runtime_params.h/.cpp：load_runtime_params 增加 model_name 参数并改为委托 load_model_params；删除失效的 parse_json_or_null；新增 config/model_config.h 包含
- examples/灵枢/src/commands/command_router.cpp：do_set 按键面分流（运行参数键必须带 model= 写 params.json，全局键照旧写 config.json，先校验模型侧再落盘避免半程写），响应增 params_file；do_show 改读新位置并输出 model_runtime_params / model_params_file / model_params_source / model_runtime_warnings
- examples/灵枢/src/roles/role_run.cpp：--run 第 2 步传 model_name 读 params.json，未命中回默认
- examples/灵枢/src/roles/reply_format.cpp：show 段改读 model_runtime_params、标题改「模型运行参数」并补「来源」行；set 段增「参数文件」行
- examples/灵枢/CMakeLists.txt：LINGSHU_SOURCES 登记 model_config.h/.cpp
- tests/CMakeLists.txt：LINGSHU_RUNTIME_PARAMS_SRC 追加 model_config.cpp（覆盖所有引用该变量的测试目标）
- tests/ling_shu/CMakeLists.txt：新增 test_lingshu_model_config 目标并注册 CTest，追加挂入 test_ling_shu 聚合
- tests/ling_shu/test_lingshu_model_config.cpp（新增，7 用例）：两级/一级路径与 README 路径、畸形名空路径、缺目录读默认不写盘、写侧建目录默认打底合并与二次写不丢键、键面外键与非法值拒绝、旧 config.json 运行参数键不生效且全局键照常、损坏 params.json 回默认记告警
- tests/ling_shu/test_lingshu_runtime_params.cpp：runtime_keys_roundtrip / corrupted_json_falls_back_to_defaults / invalid_value_rejected 三用例改走 params.json 口径
- tests/ling_shu/test_lingshu_reply_format.cpp：show 断言字段名与标题改为 model_runtime_params / 模型运行参数
- docs/开发手册/examples/灵枢/config.md：页首与目录、§1 键归属表与运行参数键归属改写、白名单展示口径改为两段、文件位置、§3 API 表补 7 行、§5 测试清单、新增 §6 每模型参数目录（路径拼装/读侧/写侧/三链路）
- docs/开发手册/examples/灵枢/commands.md：set/show 行与 §1.1 输出段表（global_runtime_params 换 model_runtime_params 与三个新字段）
- docs/开发手册/examples/灵枢/roles.md：第 2 步 load_runtime_params 签名与读取位置
- docs/开发手册/examples/灵枢/README.md：分册索引与总览句补 T1 分目录读写
- examples/灵枢/README.md：§6 位置句、键白名单改 11+9 两段、新增键归属表与读侧 C4 口径

## 关键决策
（无）

## 验证方式与结果
构建：cmake --build build --config Release --target ling_shu test_ling_shu 通过（exit 0，model_config.cpp 进入 ling_shu 与全部引用 LINGSHU_RUNTIME_PARAMS_SRC 的测试目标）,测试：沙箱拒绝写 build/Testing/Temporary（ctest 无法落日志，LastTest.log 打不开），改为直接运行 build/tests/Release/ling_shu 下全部 23 个 test_lingshu_*.exe：21 个 exit=0；2 个失败为 test_lingshu_run.cleanup_guard_runs_on_unknown_exception 与 test_lingshu_memory_budget.predict_uses_effective_context，二者在改动前 14:47:06 的基线 LastTest.log 中已同样失败（非本任务引入，且后者文件正被并行任务改写）,新增测试 test_lingshu_model_config：7 用例全过（exit 0）；test_lingshu_runtime_params 9 用例全过；test_lingshu_config 11 用例全过；test_lingshu_reply_format 7 用例全过,端到端（临时目录复制 ling_shu.exe + 自起 --server --port 9911）：--set model=Qwen/Qwen2.5-7B context_length=8192 mlock=1 退 0 并写出完整 9 键 params.json；--set context_length=4096 无 model 退 1 且提示带 model=；--set port=9047 退 0 只写 config.json；--set n_gpu_layers 退 1 且报错列出新白名单；--show Qwen/Qwen2.5-7B 显示 context_length=8192、来源 params.json；--show 无 params.json 的模型显示来源「内置默认（未写入）」；--stop 正常，临时目录已清理,grep 自检：model_config.h/.cpp 与 test_lingshu_model_config.cpp 中 LINGSHU_BUILD_UI 与 ui/ 头匹配数为 0（C1）；新增与改动的 .h/.cpp 注释无反引号、无 Markdown 加粗、无 emoji（仅 Doxygen 的 /** 起始符与 char** 形参）

## 未完成项
- ctest 本会话无法直接执行：pwsh 沙箱对 build/ 全目录写拒绝（build/probe_write.txt 与 build/Testing/Temporary 均 Access denied），ctest 因无法写 LastTest.log 报错退出；已用直接运行全部测试二进制等价验证，正式 ctest 复跑留给质量轮或 lead
- --help 静态键白名单（help_text.cpp 第 45-47、113 行）仍写「key=value 对写入 config.json」且未提示运行参数键要带 model=；该段属 T7 冻结且不在本任务给定路径内，仅在 config.md §1 记录了口径分歧，未改代码
- params.json 同目录 README.md 内容回写按任务裁定归后续任务，本任务只提供 model_readme_file 路径与建目录能力
- 预算键 kv_cache_budget_bytes / context_budget_tokens 未迁出 config.json，见遗留风险，待 lead 裁定

## 遗留风险
（无）

## 下一步建议
lead 裁定预算键归属（迁出则需同步改 role_server/v1_runtime 的全局预算来源并改写 test_lingshu_memory_budget 两个 round-trip 用例）,质量轮在可写 build/Testing 的环境下复跑 ctest -R test_lingshu，并复核 grep 自检与手册同轮,后续任务：params.json 同目录 README.md 内容回写；视裁定改写 help_text.cpp 的 --set 静态文案
