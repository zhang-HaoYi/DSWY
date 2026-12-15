# T7-fusion-evidence-qa-质量轮

生成时间：2026-11-29T03:37:39.980Z
> 会话：s-ec9b8e60d1

## 本轮目标
T7-fusion-evidence 质量轮：12 项硬门逐项独立复核 + 三阻塞解除判断

## 变更文件
- 只读复核：git diff 禁区核对（compile.h/builtin_rules/registry/infer_rev/thread_pool 零 diff；v3/run 4 文件改动属 T2/T6 历史棒；顶层 CMakeLists=用户 Vulkan/adb 改动；src/runtime 2 行=用户 periodic_timer；t7 实际改动面 5 既有文件+1 新文件）
- 独立复跑 test_gpu_net_fusion_parity：构建 OK、exit 0、三门 PASS、nodes=23 fusions=7 plan_hash=87772fbffb433b0b bitmap=35fc1a0fc5b372a8 rule_set=aaf06e9a7a6677b5 与第4棒事实逐字一致
- 独立复跑 test_gpu_dx12_cbs_silu：exit 0、3 PASSED，用例(d) gen 7→9 增量=2、misses==2、④ memcmp=0 为 DEBUG_EXPECT_TRUE 真断言
- CPU A/B 独立重算：12 run exit 0 status_same 全 True；6 对比值从原始 console.log 复算=1.044/1.182/1.041/1.179/1.019/0.829 中位 1.042，与实现轮表一致；归一确为 bench 自带 v3onnx_lat_over_v1；臂真实性 f1 nodes=23/f0 nodes=37 落原日志
- 抽查 test_op_parity_fusion：exit 0、7 PASSED、office max_abs=3.8147e-05 未回归
- QA 日志全部落 %TEMP%/t7qa_s_ec9b8e60d1/，仓库零写入

## 关键决策
（无）

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- argmax 判据的 num_classes/reg_max 参数读取循环逻辑瑕疵：首个节点非 detect_head 即 break 走缺省回退（office 场景回退值正确，结果无偏，但换图有读错风险）
- A/B 口径降级：对=窗内相邻两进程非同进程双臂，较第4棒口径证据强度下降（自白如实、处置正当：同进程双臂需改 bench 涉 C10 禁区）
- GPU 对拍 ULP 记录级：max_ulp 2883584 来自近 0 分数元素，未设 ULP 硬门（需用户裁定是否补口径）
- bench 544 行 diff 无法用 git 区分本轮/历史轮（未提交基线漂移），t7 零触碰依据=检查点申报+T6 载体事实交叉验证
- hits_/misses_ 非原子、conv2d/dense invalidate_gpu_param_cache 世代影响未评估（任务边界外，已登记）

## 下一步建议
父会话裁定：①融合缺省保持 false（阻塞3 CPU 仍无结论，且 t7 A/B 口径较第4棒有降级）；②阻塞1/2 可判定证据补齐；③若要收敛 CPU 结论需空载窗重采或 bench 进程内双臂档（后者涉 bench 改动需用户解除 C10 禁区）；④argmax 参数读取 break 瑕疵可留修复轮顺手修（非阻塞）
