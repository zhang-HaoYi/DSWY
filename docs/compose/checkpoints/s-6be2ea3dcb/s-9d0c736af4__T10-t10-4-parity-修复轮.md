# T10-t10-4-parity-修复轮

生成时间：2026-11-21T05:46:50.029Z
> 会话：s-9d0c736af4

## 本轮目标
只修质量轮「重要问题」① ② ⑦（含 ④ 回退行 g_fail 双计）：双向集合断言退化（g_skipped_keys 死变量/硬编码 12）、13 键清单未与探针绑定、dense 长期回归确定性未设门+前向抽样；不改阈值口径、不削弱既有断言、不改 src/include/docs/rhi/runtime。

## 变更文件
- tests/ai/neural_network/v3/t10_parity_keys.h（新增）：纯头文件 13 键清单 kGpuParityKeys/kGpuParityKeyCount + probe_key_set()/probe_key_vector()/probe_has_key()/probe_key_list_ok()/probe_key_duplicates()
- tests/ai/neural_network/v3/test_gpu_parity_ops.cpp：kExpected 改由共享头文件取键；新增 check_key_binding() 打印 [KEYS] bind=header / bind=registry；覆盖断言改纯集合代数（union/互斥/sum，去掉硬编码 12/1）；mark_key_skipped() 作为整键 SKIP 唯一写入口；run_coverage_selftest() 打印 [COV-SELFTEST]（full-set PASS / missing-one FAIL / overlap FAIL / skip-move PASS / skipped-store PUSH）；两处轨道级 SKIP 注释明确不写 skipped；回退行 g_fail 双计修正（仅在 verdict!=FAIL 且附加判据不成立时补计）
- tests/ai/neural_network/v3/probe/t10_gpu_probe.cpp：kKeys 改为由 ../t10_parity_keys.h 驱动（kKeyMeta 只保留 tiers/note），父进程模式新增 [KEYS] bind=header 核对（dup / meta_not_in_header / header_without_meta，任一不符硬失败）
- tests/ai/neural_network/v3/test_gpu_dense_backward_dx12.cpp：bit_same_as_first 升级为门（64/64 逐字节相同），前向每轮下载核对并逐轮打印 fwd_max_abs（门覆盖 64/64），删除被 drift_ok 完全覆盖的 mono_drift 冗余判据（increasing_steps 只作诊断），SUM/banner 文本同步

## 关键决策
- 问题② 选「probe 也 include 共享头文件」方案（非退回方案）：定向构建 t10_gpu_probe 0 error 通过
- skipped 分区仍可能为 0（本套件无整键 SKIP 分支）：不伪造跳过，改为 mark_key_skipped() 唯一写入口 + 自检真实调用写入口（skipped-store=PUSH）证明通路可用
- dense 前向不采用「每 4 轮抽样」，直接每轮核对（2048 float/轮，代价可忽略，门覆盖 64/64）

## 验证方式与结果
定向构建 5 个 target（test_gpu_parity_ops / _fp16 / _fallback / test_gpu_dense_backward_dx12 / t10_gpu_probe）0 error C/LNK；ctest -C Release -R "^test_gpu_parity|^test_gpu_dense_backward_dx12" = 4/4 Passed 13.71 s（复跑）；ops exe exit 0 输出 [KEYS] bind=header kExpected=13 probe_key_set=13 dup=0 missing=0 extra=0 => SAME、[KEYS] bind=registry 13/13 SAME、[COV-SELFTEST] 五项全 PASS、[COV] tested=12 skipped=0 na=1 union=13 sum=13 => PASS；dense exe exit 0 输出 前向核对次数=64/64 worst_max_abs=9.53674e-07 PASS、bit_same_as_first=64/64 STABLE（门）、iters=64/64；git status 仅 tests/ai/neural_network/v3/{t10_parity_keys.h,test_gpu_parity_ops.cpp,test_gpu_dense_backward_dx12.cpp,probe/t10_gpu_probe.cpp} 有改动（均属既有 untracked 组），src/include/docs 零写入。

## 未完成项
- probe 父进程模式的 [KEYS] 绑定核对仅做了编译验证（定向构建 t10_gpu_probe 通过），未实跑整个探针（全量 13 键×多档子进程，非本任务要求）
- 质量轮 ③④⑤⑥ 按指示只登记未改
- 文档侧（parity.md / gpu_backend.md 中 12 键/抽样式描述）由 doc 子代理同步，本子代理未动 docs/

## 遗留风险
- dense 逐位门依赖机器 GPU 确定性：本机 64/64 通过；其他 GPU/驱动若引入非确定性会判 FAIL（符合任务要求，但跨机器需留意）
- probe 父进程 [KEYS] 核对行未实跑取证（仅编译验证）
- test_gpu_parity_ops.cpp 每行 upload_tensor 未释放 GPU 张量（质量轮既有风险，未在本次 3 项范围内，保持不动）

## 下一步建议
父会话：review 4 个文件 diff 与证据行后可判本轮修复通过；提醒 doc 子代理把 gpu_backend.md §4.4/§6 的「13 键集合断言」「dense 逐位门/前向全覆盖」措辞与测试对齐。
