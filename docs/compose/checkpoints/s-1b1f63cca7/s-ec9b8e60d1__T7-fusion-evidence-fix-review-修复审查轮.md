# T7-fusion-evidence-fix-review-修复审查轮

生成时间：2026-11-29T03:54:32.631Z
> 会话：s-ec9b8e60d1

## 本轮目标
T7 修复审查轮：只读复核修复轮两项闭环真实性、独立重跑、改动面与越界核对

## 变更文件
- 只读复核零仓库写入：日志落 %TEMP%/t7fixrev_a3f2/（net_fusion_fixrev.log/.err、cbs_silu_fixrev.log/.err）
- 构建前 Get-Process msbuild,cl,link,cmake 确认空，两次定向 Release 构建（cbs_silu 首次 LNK1104 瞬时占用、原命令重试成功）
- test_gpu_net_fusion_parity exit 0，数字与质量轮逐字一致
- test_gpu_dx12_cbs_silu exit 0、3 PASSED 不回归

## 关键决策
- 对 (c) 的裁定采旁证链（文件 untracked 无法 git diff）：修复轮登记属实且正确——质量轮描述『首个节点非 detect_head 即 break』为措辞失实，真实风险是命中第一个 detect_head 后无条件 break（修复轮描述与现源码结构自洽：非 detect_head continue 保留、break 移到完整参数对命中处）
- (c) 裁定附带诚实声明：改动前源码无副本佐证，判断依据=现源码结构+修复注释自洽+两种读法下 office 场景结果不变（80/16 数值 coincides 缺省，判据行为无差）
- verdict pass=true 的含义：质量轮 4 条问题清单中本轮应修的 #1/#3 已真实闭环且 #2/#4 未越界，CPU 挂账事项按父会话裁定继续挂账

## 验证方式与结果
① 复核清单1(a)：现源码 L307-335 为扫描式（L316 非 detect_head continue、L328-331 仅 nc>0&&rm>0 才赋值 break、L334-335 扫完无完整对才回退 80/16）✓；(b) 判据本体 boxes_structure_equal（L99-143，4*reg_max+num_classes 切块、类别段尾 80 通道 argmax）与质量轮描述一致未改 ✓；(c) 裁定见 decisions。② 修2：L275-283 注释块只述记录级口径（max_ulp 不作门、近0分数元素放大、门只设 max_abs<=1e-3、明写不新增 ULP 断言）；grep 全文 EXPECT/DEBUG_EXPECT 形式 ULP 断言零新增（L301/L355 仅既有 1e-3 门）✓。③ 独立重跑：net_fusion exit 0，nodes=23 fusions=7 plan_hash=87772fbffb433b0b bitmap=35fc1a0fc5b372a8、max_abs=4.76837e-05、exec_vs_interp 6.10352e-05、positions=8400 equal=YES、cbs_silu exit 0 3 PASSED（gen 7→9 misses==2 memcmp=0）——与质量轮/修复轮申报逐字一致 ✓。exe 时间戳 11:42:50 晚于源码 11:41:53，数字不可能来自修复前二进制。④ 改动面：compile.h/builtin_rules.cpp/registry.cpp porcelain 零条目+diff 空；fix 窗口（QA 检查点 11:37:39 之后）T7 相关文件中仅 test_gpu_net_fusion_parity.cpp（11:41:53）晚于切点，其余 mtime 均早于质量轮 ✓；enable_fusion 由 compile.h:66 缺省 false 控制、compile.h 零 diff ✓。⑤ 越界核对：#2 挂账（bench mtime 11/22 未动、old/t7_cpu_ab 11:23:47 未动）、#4 流程建议未触碰 ✓。

## 未完成项
- 无——本轮审查范围内全部项核实完毕

## 遗留风险
- 修复轮窄口径（int64 存储 + nc>0&&rm>0）由实现者自定，已验证与 lower.cpp 声明一致，但未来 detect_head 参数若引入非 int64 variant（如 string 表达式）仍落缺省回退——登记级限制，不扩大修复面
- 修复语义与质量轮描述偏差已裁定为措辞更正非实质推翻，质量轮 12/12 PASS 结论不受影响

## 下一步建议
父会话可关闭质量轮清单两项（#1 argmax、#3 ULP 落档）；挂账不变：CPU A/B 无结论（空载窗重采或 bench 进程内双臂档需解除 C10 禁区）、enable_fusion 缺省 false 裁定维持、A/B 口径降级与 bench 未提交基线漂移继续挂账
