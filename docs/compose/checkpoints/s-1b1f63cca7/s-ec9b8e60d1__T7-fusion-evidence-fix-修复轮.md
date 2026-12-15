# T7-fusion-evidence-fix-修复轮

生成时间：2026-11-29T03:44:42.770Z
> 会话：s-ec9b8e60d1

## 本轮目标
T7 修复轮：修 argmax 参数读取瑕疵 + ULP 记录级口径落档，验证 office 场景数字与质量轮一致且 cbs_silu 3 PASSED 不回归

## 变更文件
- tests/ai/neural_network/v3/test_gpu_net_fusion_parity.cpp 仅此一个文件、仅两处：① argmax 参数读取改扫描式取参（瑕疵修复）；② GPU 对拍处新增 max_ulp 记录级口径注释块（落档）。
- 事实修正一处登记：质量轮描述的瑕疵为『首个节点非 detect_head 即 break 走缺省回退』，读源码实况是 303-316 行对非 detect_head 用 continue（循环本来就会扫到 detect_head）；真实残留风险是**命中第一个 detect_head 后无条件 break**——若该节点缺参数/类型不符则拿走缺省值不再看后续节点。修复按目标语义『扫全部节点、取第一个参数完整可读的 detect_head、扫完才回退』落实，非 detect_head 节点 continue 行为不变。
- 修 1 实现：循环内先解析 nc/rm 到局部变量，仅当 nc>0 && rm>0 才赋值并 break；否则继续扫后续 detect_head；扫完全部仍无完整参数对才走 80/16 缺省回退。4×reg_max+80 切块取类别段 argmax 判据本体（boxes_structure_equal）零改动。
- 修 2 实现：在 GPU 整网 compare_outputs 调用前加注释块：max_ulp 为记录级字段不作门；近 0 分数元素（sigmoid 输出跨 0）的 ULP 距离被浮点表示密度放大（本机 DX12 实测整网 2883584 / 执行器 vs 解释器 2473984）；数值门只设在 max_abs<=1e-3；本用例不新增任何 ULP 断言/阈值（父会话裁定，与第 4 棒 CPU 整网『ULP 记录』口径一致）。零断言新增，ex_cr/gpu_cr 的 1e-3 健全性界为既有代码未动。

## 关键决策
（无）

## 验证方式与结果
① 构建：build 工具定向 target --config Release，构建前 Get-Process msbuild,cl,link,cmake 确认空，串行两次构建均成功（警告全为既有 onnx_proto.h C4244，非本轮引入）。② test_gpu_net_fusion_parity 实跑 exit 0，三门 PASS，数字与质量轮逐字一致：GPU 整网 max_abs=4.76837e-05 max_ulp=2883584、exec_vs_interp max_abs=6.10352e-05 max_ulp=2473984、boxes_structure num_classes=80 reg_max=16 positions=8400 equal=YES、fused nodes=23 fusions=7 plan_hash=87772fbffb433b0b bitmap=35fc1a0fc5b372a8 rule_set=aaf06e9a7a6677b5。③ test_gpu_dx12_cbs_silu 实跑 exit 0、3 PASSED（含世代用例 gen 7→9 misses==2 memcmp=0）不回归。④ git status：compile.h 无条目（零 diff 保持）；test_gpu_net_fusion_parity.cpp 为未跟踪新文件，本轮唯一改动文件。

## 未完成项
- 无——两项修复范围全部完成。CPU A/B 无结论、OpenGL 后端未跑等均为质量轮已挂账事项，本轮范围外不接。

## 遗留风险
- 修复语义与质量轮登记描述有一处偏差（break 位置在 detect_head 命中处而非首节点不匹配处），已按源码实况修复并在本检查点留痕；结论不受影响——原实现在 office 场景无偏，修后结果逐字一致。
- 参数完整可读的判定标准（nc>0 && rm>0 且 int64 存储）是我定的窄口径；若未来 detect_head 参数以其他 variant 类型（如 string 表达式）写入，仍会落到缺省回退——属登记级限制，不扩大修复面。
- 工作区 porcelain 共 240 行含用户并行改动（Vulkan 接线/periodic_timer 等），本轮零触碰未回滚未暂存未清理；test_gpu_net_fusion_parity.cpp 为未跟踪新文件，本轮在其上追加修改。
- ULP 口径注释中的 2883584/2473984 为本机（RTX 5060 Laptop, DX12）实测值，换设备/驱动数值会变——注释已写明量级语义而非钉死数值。

## 下一步建议
无待办：两项修复均已落地并验证。父会话可直接采信本次重跑数字（与质量轮逐字一致）关闭质量轮清单两项；CPU 证据挂账与 enable_fusion=false 裁定维持不变。
