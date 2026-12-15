# T10-t10-4-parity-质量轮

生成时间：2026-11-21T05:36:56.027Z
> 会话：s-9d0c736af4

## 本轮目标
只读复核 T10.4 第 2 部分实现轮（4 个 GPU 对拍/回退/长期回归 ctest 目标 + CMake 纯追加）：不采信自述，逐项读码 + 实跑取证；不审文档一致性（另有 doc 子代理）。

## 变更文件
- 只读轮：未改任何源码/文档/CMake；唯一副作用是定向重建 4 个 Release target 的 build/ 产物，并运行 4 个 exe 与 ctest
- 取证对象：tests/ai/neural_network/v3/test_gpu_parity_ops.cpp（1066 行）/ test_gpu_parity_fp16.cpp（755）/ test_gpu_parity_fallback.cpp（760）/ test_gpu_dense_backward_dx12.cpp（362）+ tests/ai/neural_network/CMakeLists.txt 末尾 4 块（git diff = 225 增 / 0 删）

## 关键决策
- 判定通过：四项门（覆盖率/阈值/回退位级/长期回归）均有真实执行证据，且均为可失败断言（缺键、超门、memcmp 非零、A/B 恒等、计数不符任一即 exit 2）
- 不因以下非阻断项判 FAIL：g_skipped_keys 从未被写入（ops:583 声明、:900/907/923/925 消费，实测 skipped=0 ⇒ 三分区退化为 tested+na）；probe 13 键绑定为测试内字面量转写而非读 probe 文件；fp16 计数断言与库内按键分类同源（循环论证，无法测 native 实际使用）

## 验证方式与结果
【10 项结论：全部 PASS】①13 键：ops kExpected 与 probe kKeys 逐键同集（13=13，0 差异）；[COV] probe_key_set=13 tested=12 skipped=0 na=1 union=13、registry_vs_probe13 missing=0 extra=0；缺一真 FAIL（missing 非空 ⇒ ok=false ⇒ exit 2；tested.size()==12 亦硬卡）。②阈值逐字合 G2：kFp32MaxAbs=1e-4、kFp32UlpGood=256、kGoodAbs=5e-2、kFp16MaxAbs=5e-3；朴素 max_ulp 只打印；fp16 双参考判定用 CPU fp32（ref_cpu=m.max_abs）。G2 grep: git grep "1e-4|5e-3" -- src/ include/ = 11 命中（全部基线命中：async_inference_engine.h:85、include/CV/** 8 条、synthetic.cpp:117、detect_head.cpp:1453），无新增。③回退档：ExecPlan 副本钉 nodes[].backend="cpu" 后跑 GpuExecSession，与同一 plan 的 Interpreter 输出 byte_compare；12 行全 PASS memcmp=0（bytes 512~819200 真值），并额外要求 cpu_nodes≥1、no_gpu_entry≥1、rows_bit_equal=1。④fp16 钉轨：A=Fp16PinScope(fp16,legacy=true,-1) 且回读断言 fp16_legacy_fp32==true；B=(fp16,legacy=false,1) 断言 legacy==false 且 override==1；A/B 不恒等为真实两跑输出比较（mab=metrics_vs(a.data,b.data)），conv2d×2+dense×2 全 bit_equal=0 ⇒ PINNED_OK；计数来自 GpuFrameStats::fp16_native_nodes/fp16_unsupported_nodes（12 键实测）⇒ native_keys={conv2d,dense}、unsupported={conv_bn_silu}。⑤三条遗留：A1 混合计划 node[2] upsample backend=cpu reason=plan_backend=cpu、gpu_nodes=2/cpu_nodes=1/memcmp=0；A2 concat reason=operator_internal_cpu 在输出链上、gpu_nodes=2/internal_cpu=1/memcmp=0 bytes=65536；B office 37 节点两轨 fail_fb=1、detect_head 实测 index=36、reason="gpu_failure: DetectHead GPU: cls_heads[0]…"；C override=0 两键 native_query=0 且 L_vs_A bit_equal=1、L_vs_NAT bit_equal=0。⑥dense 64 轮：真实跑满 64/64（非抽样），每轮断言 max_abs≤1e-4 且 ulp@5e-2≤256；|last-first|=0、span=0、increasing_steps=0/63、bit_same_as_first=64/64（后者只打印）；前向 worst 9.53674e-7（5 次抽样核对）。⑦ctest -N = 4 条（#187-190）；ctest -C Release -R "^test_gpu_parity|^test_gpu_dense_backward_dx12" = 4/4 Passed 15.14 s（重建后复跑 15.30 s 仍 4/4）；CTestTestfile 四条均 SKIP_RETURN_CODE "77"。⑧4 源文件无 DISABLED/#if 0/注释断言；跳过分支仅 return 77 与 fp16 显式 SKIP（另有 fallback-B 缺资产 SKIP，本机资产在、未触发）；CMake 0 删除、配方与邻近 test_op_parity_operators 同构。⑨范围：4 个测试源为 untracked 新增，CMakeLists 纯追加；12:12 后 src/include/runtime 零写入 ⇒ 未改生产码/rhi/并行会话文件。⑩A2 自述与代码一致（concat 有 CPU 输入 ⇒ operator_internal_cpu 在输出链上 + upsample 纯复制 GPU 节点），整帧非全 CPU（gpu_nodes=2 实测），不构成平凡比较。

## 未完成项
- 未审文档一致性（parity.md / gpu_backend.md §9.1/§11.5 / plan §6 T10.4 由 doc 子代理同步；本轮按任务约束跳过）
- 无 DX12 机器上的 skip(77) 分支仍未真机验证（SKIP_RETURN_CODE 已注册）
- 测试源文件自身存在 7 条非阻断弱点（见 risks），建议最终质量轮统一登记，不单独返工

## 遗留风险
- ops:583 g_skipped_keys 从未 push（实测 [COV] skipped=0）⇒ 自述『tested∪skipped∪na 且两两互斥』中的 skipped 维度是死代码；覆盖门实际靠 tested=12+na=1，当前 13 键仍全覆盖，不影响结论
- ops:893-897 的 13 键期望值是测试内字面量转写，未 include/读取 probe 的 kKeys ⇒ probe 单侧漂移不会被本测试发现（本轮人工逐键核对=同集）
- src/…/gpu_executor.cpp:312-321 的 fp16_native_nodes/unsupported_nodes 在 GPU 派发前按 op_key 硬判 ⇒ fp16 计数断言与库同源、无法检测 native 路径退化；实测 concat/detect_head 为 gpu_nodes=0 internal_cpu=1 但 fp16_nodes=1（分类与执行不一致）
- A1/A2 的位级相等由 max_pool2d（纯取值）/upsample（纯复制）构造保证 ⇒ 只验证路由与 CPU 镜像管线字节无损，不验证混合计划中计算算子的数值回退
- ops 回退档与全 CPU 参考两侧都走同一 op->forward（gpu_executor.cpp:391-400 vs run_cpu_pass:457-479）⇒ 属同内核重算的确定性/管线检查，不是独立实现对照
- fallback-B 的 detect_head=#36 断言在 plan.nodes!=37 时静默放宽（expect_dh=false ⇒ dh_ok=true，fallback.cpp:426-428）；另 detect_head 回退行 bit_equal=0 只作注记
- dense 回归的确定性未设门：bit_same_as_first 仅打印（实测 64/64 STABLE），门只有 |last-first|≤1e-5 与 span≤1e-5；前向数值仅 sampled 5/64 核对（反向 64/64 全核）
- ops:821-823 回退行 FAIL 时 g_fail 双计（push_row + 显式 ++）⇒ 仅影响 hard_failures 计数，不影响退出码
- upload_tensor 每行不释放 GPU 张量（45 行 × 最大 3.2 MB）⇒ VRAM 随行数增长，本轮耗时 1.2 s 无碍，长跑/扩档需注意

## 下一步建议
父会话：第 2 部分可验收；把下列假设交给第 3 部分（bench）作输入——FP16 计数不反映 native 实际使用、A1/A2 位级相等由纯复制/纯取值算子构造、ops 回退档与解释器共用同一 CPU forward 路径。
