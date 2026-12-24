# T1-config-per-model-修复轮

生成时间：2026-12-22T08:38:37.014Z
> 会话：s-a1cb615e76

## 本轮目标
按 lead 转达的两项用户裁定追加执行：(1) 预算键 kv_cache_budget_bytes/context_budget_tokens 迁出到每模型目录并与运行参数键同待遇（读写走 params.json、--set 必须带 model=、--show 展示新来源、role_server/v1_runtime 接「模型目录优先 + config.json 全局兜底」）、改写 test_lingshu_memory_budget 两个 round-trip 用例、config.md 键归属表同步；(2) help_text.cpp --set 静态文案改分流量口径并同步手册。另执行用户临时更正：模型参数目录由 config/<owner>/<name>/ 改为多套一层 model 的 config/model/<owner>/<name>/，全部路径拼装、三链路接线、测试断言与手册文本同步修正。

## 变更文件
- 用户裁定路径更正：examples/灵枢/src/config/model_config.h/.cpp 的参数根改为 exe_dir/config/model/<相对名>（新增 k_model_dir_name 段），model_params_dir / model_params_file / model_readme_file 全部带 model 层；报错文案与注释同步
- examples/灵枢/src/config/model_config.h/.cpp：键面由 9 键扩到 11 键（+2 预算键），新增 is_model_param_key；model_param_defaults() = runtime_param_defaults() + 预算默认 0；读侧预算按 long long 解析（as_number/std::stoll，3 GiB 不截断），写侧预算存 JSON number（stoll+double）；kv_cache_type 与数值键分支重排
- examples/灵枢/src/config/lingshu_config.h/.cpp：公开 is_budget_config_key（移出匿名命名空间并加声明）；is_writable_key 剔除预算键（config.json 可写降为 10 键）；write_config_pairs 对运行参数键与预算键统一报 model= 改道错；allowed_keys_text 改 10 键 + 11 键改道提示；load_config 预算读取块保留但标注为「后端全局兜底」
- examples/灵枢/src/commands/command_router.cpp：do_set 分流改用 is_model_param_key（预算键随模型写），改道报错文案带 config/model/；do_show 的 memory_budget_config 改读该模型 params.json（缺文件 0），不再取 LingshuConfig 快照；文件头注补 T1 分流说明
- examples/灵枢/src/roles/role_run.cpp：新增 context_budget_tokens 解析（取该模型 params.json 的值，缺文件 0），build_run_launch_plan 改传该值，不再用 cfg.context_budget_tokens；注释路径补 model 层
- examples/灵枢/src/v1/v1_runtime.cpp（lead 指名）：ensure_model 内按模型名读 params.json，文件存在则用模型侧 kv/ctx 预算（含 0），缺文件回落 V1Config 全局兜底；MemoryBudget 与 build_run_launch_plan 都改用解析结果；新增 config/model_config.h 包含
- examples/灵枢/src/roles/role_server.cpp（lead 指名）：v1_cfg 预算两行上方加注释，说明这里是无模型上下文时的全局兜底、jit 拉起优先模型侧（赋值逻辑不变）
- examples/灵枢/src/cli/help_text.cpp（lead 指名，T7 冻结段解冻）：--set 表格行改分流量口径（全局键写 config.json；运行参数与预算键写 config/model/<模型>/params.json 且必须带 model=<名>）；--show 行改「该模型运行参数现值」；尾部键白名单平铺段改两段归属并逐个列出 11 个模型参数键
- tests/ling_shu/test_lingshu_model_config.cpp：路径期望值补 model 层；缺目录用例改断言 11 键（9 运行 + 预算 0）；写用例键面 9→11；新增 budget_keys_live_in_model_params（预算 round-trip、3 GiB 不截断、0/负/非数字/超 1048576 拒绝、config.json 侧改道）；legacy 用例把预算键写进旧 config.json 并断言仍作全局兜底可读、写侧报错带 model=
- tests/ling_shu/test_lingshu_memory_budget.cpp（lead 授权改写）：config_budget_keys_roundtrip → model_params_budget_keys_roundtrip（write_model_params/load_model_params + config.json 改道断言），config_large_bytes_not_truncated → model_params_large_bytes_not_truncated（落盘改 params.json），budget_keyfile_text 助手换 budget_params_text，头注与 include 同步
- docs/开发手册/examples/灵枢/config.md：§1 键归属表改两行（全局 10 键 / 模型参数 11 键含预算）、预算段补「主来源 + config.json 全局兜底」双来源语义、§3 API 表（load_config 兜底口径、write_config_pairs 10 键、is_budget_config_key、路径行补 model 层与 is_model_param_key、load/write_model_params 11 键）、§5 测试清单与易错点、§6 整节重写（路径表补 model 层、键面 11 键、预算双来源、四条链路含 v1 jit 兜底）、键白名单展示口径改分流量表述
- docs/开发手册/examples/灵枢/commands.md：set/show 行、§1.1 输出段表（model_runtime_params 11 键、memory_budget_config 来源改模型 params.json、预算段归入模型读取）
- docs/开发手册/examples/灵枢/roles.md：第 2 步路径补 model 层、第 3 步上下文预算改取该模型 params.json 并注明 v1 侧兜底
- docs/开发手册/examples/灵枢/cli.md：print_help 说明改为 T1 分流量口径（原「T7 冻结 21 键」表述作废）
- docs/开发手册/examples/灵枢/README.md 与 examples/灵枢/README.md：分册索引/键白名单 10+11 计数、键归属表预算键移入模型行、读侧口径补预算双来源

## 关键决策
（无）

## 验证方式与结果
路径更正全量核对：grep 仓库内 config/<模型>、exe_dir/config/<、config/Qwen/、config/my-local 等旧写法 = 0 命中；新写法 config/model/<模型> 已覆盖代码注释、报错文案与 5 份文档,构建：cmake --build build --config Release --target ling_shu test_ling_shu 通过（exit 0、无 error）；期间两次因并行任务（runtime-device-hwinfo-enhance 正在改 src/runtime/device）与共享 lib 的 LNK1104 / C3646 冲突失败，按争用协议轮询等待后重建成功,测试：沙箱仍拒绝写 build/Testing（ctest 落不了日志），直接运行 build/tests/Release/ling_shu 下全部 23 个 test_lingshu_*.exe：22 个 exit=0，唯一失败 test_lingshu_run.cleanup_guard_runs_on_unknown_exception 为基线既有（14:47:06 的 LastTest.log 在本任务改动前即同样失败）；test_lingshu_memory_budget 与 test_lingshu_model_config 本轮均全绿,端到端（临时目录复制 ling_shu.exe + 自起 --server --port 9913）：--set model=Qwen/Qwen2.5-7B context_length=8192 context_budget_tokens=4096 退 0，落盘 config/model/Qwen/Qwen2.5-7B/params.json 且 11 键齐全（kv_cache_budget_bytes=0、context_budget_tokens=4096）；不带 model= 退 1 且文案为 config/model/<模型>/params.json；--show 该模型显示 来源=params.json、context_length=8192；--stop 正常，临时目录已清理、无残留进程,grep 自检：13 个新增/改动代码文件 LINGSHU_BUILD_UI 与 UI/Terminal 头匹配 0；注释反引号与 Markdown 加粗命中 0（仅 Doxygen 的 /** 起始与 char** 形参）,文档一致性：仓库内「可写 11 键（指 config.json）」「9 个运行参数键可写」「global_runtime_params」「共 21 键」等旧口径 grep = 0 命中

## 未完成项
- ctest 仍无法在本会话执行：pwsh 沙箱对 build/ 全目录写拒绝（probe 写入 Access denied），ctest 因无法写 build/Testing/Temporary/LastTest.log 退出；已用直接运行全部测试二进制等价验证，正式 ctest 复跑留给质量轮
- --show 的 memory_budget_config 改读模型侧预算后，无直接端到端输出证据（人读排版不打印该字段），仅由 load_model_params 单测与代码路径覆盖；如需强证据可在质量轮加一条 --set 预算后经 /api/resource/query 触发闸门的用例
- params.json 同目录 README.md 内容回写仍归后续任务（本任务只给路径与建目录能力）
- 与并行任务共享 build 目录：本轮 3 次构建争用（mylib_network / mylib_debug / mylib_rhi 被并发重链，runtime_device 出现对方在改的 C3646 编译错），需质量轮复跑时再确认窗口

## 遗留风险
（无）

## 下一步建议
质量轮在可写 build/Testing 的环境复跑 ctest -R test_lingshu，并复核路径更正、11 键键面、预算双来源语义与 --help 分流量文案,后续任务：params.json 同目录 README.md 内容回写,若 lead 认可，可把 --show 的 memory_budget_config 端到端证据补进质量轮

---

# T1-config-per-model-修复轮

生成时间：2026-12-22T11:51:39.844Z
> 会话：s-a1cb615e76

## 本轮目标
质量轮问题修复（T1 二批，只做 lead 指定的 5 处，不做顺手优化）：write_config_pairs 头注过时表述、roles.md 第 3 步签名 token、config.md 半程写边界据实修正、两处注释计数、load_config 存量预算键降级告警（含 DEBUG_TEST 断言）；另记录新文件 k_ 常量命名与 §1.1 的偏差留待 T8 裁定。

## 变更文件
- examples/灵枢/src/config/lingshu_config.h：write_config_pairs 头注删去「预算两键可写」「数值型预算键存 JSON number」的过时表述，改写为 10 键白名单 + 运行参数键与预算键命中即报错改道 config/model/<模型>/params.json（预算 stoll+double 口径随键迁到 model_config）
- docs/开发手册/examples/灵枢/roles.md 第 3 步：调用签名 token 由 cfg.context_budget_tokens 改为 context_budget_tokens，并注明末参取自该模型 params.json（缺文件 0 = 不限，由 role_run.cpp 从 params 解析，不再读 cfg），与紧随文字一致
- docs/开发手册/examples/灵枢/config.md §6.3：「用户输入错误不会造成半程写」改为据实边界——键值类错误写前即拒；model= 名本身畸形（空名 / a/b/c / 点点段）要到 write_model_params 才判出，command_router.cpp 先写 config.json（:185）后校验模型名（:188-190），存在跨文件边缘半程写，模型键侧未创建任何目录或文件、修正 model= 重试即可无需回滚
- examples/灵枢/src/config/lingshu_config.cpp：allowed_keys_text 注释由「含全部运行参数键与预算键」改为「只列 config.json 的 10 个可写键，模型参数 11 键由后缀 model= 改道提示表达」
- tests/ling_shu/test_lingshu_model_config.cpp：落盘键面注释「9 个运行参数键齐全」改「11 个模型参数键齐全（先按运行参数键面逐个核对）」
- lead 裁定（原质量轮问题 6）：load_config 命中 config.json 存量预算键 kv_cache_budget_bytes / context_budget_tokens 时各补一条告警，文案「config.json 预算键 <key> 已降级为全局兜底，按模型写入 config/model/<模型>/params.json」，实现方式与既有运行参数键告警一致（emplace_back 于键命中处）；只告警不改数据流——预算值仍读入 LingshuConfig 作 v1 全局兜底
- tests/ling_shu/test_lingshu_model_config.cpp：legacy_config_json_runtime_keys_ignored 内补 DEBUG_TEST 断言（遍历 cfg.warnings 找同时含 kv_cache_budget_bytes、全局兜底、config/model/ 的告警），钉住 lead 裁定的告警口径
- docs/开发手册/examples/灵枢/config.md：§6.2 预算双来源语义与 §3 load_config 行补「命中存量预算键记一条降级告警（只告警、不改数据流）」
- 命名偏差记录（lead 指示不强制整改）：examples/灵枢/src/config/model_config.cpp 的 k_config_dir_name / k_model_dir_name / k_params_file_name / k_readme_file_name 用 k+蛇形，与 STANDARDS §1.1 的 k+大驼峰不一致（同仓 k_config_keys、k_v1_config_keys 亦为 k+蛇形存量）——留待 T8 裁定，本轮不改

## 关键决策
（无）

## 验证方式与结果
构建：分 4 批（ling_shu、8+7+7 个测试目标）全部通过 exit 0、无 error；期间 ling_shu.exe 两次 LNK1104（无法打开输出文件，无进程占用、属性正常），第三次重链成功——判定为瞬时占用；两次 600s 超时是 LTCG 链接 23 个目标过慢所致，改分批后均在时限内完成,ling_shu.exe 内容核验：读二进制字符串命中「已降级为全局兜底」与「config/model/<」，证明质量轮告警与新路径文案已进产物,测试：直接运行 build/tests/Release/ling_shu 下全部 23 个 test_lingshu_*.exe —— **23 个全部 exit=0、FAILED=0**（含基线此前一直失败的 test_lingshu_run.cleanup_guard_runs_on_unknown_exception，本轮连跑 3 次均绿，判定已被并行改动修复或属偶发，非本任务引入）,新增/改动代码自检：lingshu_config.h/.cpp 与 test_lingshu_model_config.cpp 中 LINGSHU_BUILD_UI、UI/Terminal 匹配 0；注释反引号 0；Markdown 加粗 0（仅 Doxygen 的 /** 起始与 char** 形参）,ctest 仍不可用：pwsh 沙箱对 build/ 全目录写拒绝（Access denied），无法写 build/Testing/Temporary/LastTest.log；按约束不绕过、不换构建目录，继续用直接运行测试二进制等价验证

## 未完成项
- ctest 无法在本会话执行（沙箱拒绝写 build/Testing 日志），正式 ctest 复跑留给质量轮或 lead
- k_ 常量命名偏差（k+蛇形 vs §1.1 k+大驼峰）按 lead 指示本轮不整改，留待 T8 裁定
- test_lingshu_run.cleanup_guard_runs_on_unknown_exception 在基线（14:47 LastTest.log）曾失败、本轮 4 次运行均绿：成因未由本任务查明（疑为并行改动或偶发），若质量轮复现需单独排查

## 遗留风险
（无）

## 下一步建议
质量轮在可写 build/Testing 的环境复跑 ctest -R test_ling_shu，并复核 5 处收尾与预算降级告警断言,T8 裁定 model_config.cpp 等新文件 k_ 常量命名整改口径,后续任务：params.json 同目录 README.md 内容回写

---

# T1-config-per-model-修复轮

生成时间：2026-12-22T13:57:51.933Z
> 会话：s-a1cb615e76

## 本轮目标
按 lead 裁定整改 T1 新文件 model_config.* 内 k+蛇形常量为 STANDARDS §1.1 的 k+大驼峰，构建并复跑 test_lingshu_model_config 与全量 test_ling_shu

## 变更文件
- examples/灵枢/src/config/model_config.cpp：k_config_dir_name→kConfigDirName、k_model_dir_name→kModelDirName、k_params_file_name→kParamsFileName、k_readme_file_name→kReadmeFileName（4 处声明 + 4 处引用，共 8 处，replace_all 改名）
- 排查确认：model_config.h 无任何 k_ 常量（grep k_[a-zA-Z0-9_] 为 0）；model_config.* 内无其他 k+蛇形常量残留
- 引用面 grep（全仓）：四个旧名仅出现在 model_config.cpp 自身，测试与开发手册无逐字引用，无需同步他处
- 存量不动：lingshu_config.cpp 的 k_config_keys/k_v1_config_keys 等 k+蛇形按 lead 裁定保留，不扩大历史违规面

## 关键决策
（无）

## 验证方式与结果
争用协议：构建前轮询活跃 cmake/ninja/MSBuild/cl/link；首轮构建因并发 ALL_BUILD 占用 .lib 报 LNK1104，等待其结束后重建成功（cmake --build build --config Release --target test_lingshu_model_config test_ling_shu，exit=0）,test_lingshu_model_config.exe：8 tests ran，PASSED 8，exit=0,全量 test_ling_shu 目录 25 个测试可执行全部 exit=0 且 PASSED（fake_llama_fixture 为不注册 CTest 的桩，按 CMake 注释排除）

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
等待 lead 质量轮独立复验
