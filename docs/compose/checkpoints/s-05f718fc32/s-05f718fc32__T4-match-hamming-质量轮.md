# T4-match-hamming-质量轮

生成时间：2026-12-10T11:49:05.728Z
> 会话：s-05f718fc32

## 本轮目标
补完 T4 质量轮此前未完成的 7 组项，逐条独立取证，给出完整 11/11 最终裁定与放行结论；只读，不改生产代码/测试源码/手册/方案，只写 run7_t4q_* 证据日志与质量轮检查点。

## 变更文件
- 无（只读轮：未改生产代码、未改测试源码、未改手册/方案）
- examples/Robot Control/logs/run7_t4q_01_full_verdict.log — 新建：逐项 1-8 + 3 特别裁定完整证据与裁定
- examples/Robot Control/logs/run7_t4q_release_run.log — 新建：Release exe 实跑原始输出
- examples/Robot Control/logs/run7_t4q_ctest_debug_cv.log — 新建：Debug 全量 ctest 原始输出
- examples/Robot Control/logs/run7_t4q_manual_diff.log — 新建：手册 git diff 全文
- examples/Robot Control/logs/run7_t4q_status_current.log — 新建：当前 git status --porcelain 全文

## 关键决策
- T4 质量门最终结论：有条件放行（C2 未闭环挂 T5，条件项均属后续任务，不阻塞 T4 着色器与测试产物）
- 第1项 Release：构建成功并实跑 8/8 PASSED、真空跑 0/3，指纹/读数与 Debug 逐项一致
- 第2项 Debug 全量 ctest ^test_cv_：15 项 12 Passed / 3 Disabled / 0 failed
- 第3项 mylib_CV Debug+Release 双构建零编译错误
- 第4项 手册 §6.3 全文逐节读完，与源码五段着色器一致、符合 engine 样式、源码注释无 §3.2 禁止 token；实测 diff +169/-24 与提示词 +193/-31 口径不同，以工作树为准
- 第5项 方案九项规范判据逐条核对通过（§1.1 类名蛇形按全仓 fixture 先例与 §1.4 容忍认定可接受）
- 第6项 基线 430→当前 535 条，新增脏改均为用户并行任务产物，T4 白名单文件本轮未改变，无 R12 禁区新触碰
- 第7项 C2 输出级不通过——stereo_camera.cpp:1171 仍只设 k_stereo_depth_glsl、无 census_enabled 分支；正式裁定 T4 未闭环挂 T5，T5 必须补 census_enabled=false vs HEAD 逐像素容差 0 的实跑用例
- 第8项 make_stripes(:357) 零调用，重复纹理/歧义场景未覆盖，登记为条件项/遗留风险
- 特别裁定(a)：3×3 块累加设计成立但方案 §7 未登记、bad=242/800→0 证据未落盘（待办）；20768 B 高估纠正成立，LDS 实为 21536 B
- 特别裁定(b)：C2 只做源码级验证不够，同第7项挂 T5
- 特别裁定(c)：反向全无效率 0% 在合成场无判别力、invalid_ratio<0.9 恒真；有判别力的是 matches_true>total/2（1166/1166），建议 T8 前改判据或补遮挡场

## 验证方式与结果
证据全部落 examples/Robot Control/logs/run7_t4q_*.log（新文件，未覆盖既有）。构建均经 harness build 工具执行；构建前确认无活跃 cmake/ninja/msbuild 进程。Release exe 构建前不存在，构建后实测存在并 exit=0。ctest 12 Passed/3 Disabled/0 failed，Disabled 为 interactive 标签既有 demo（STANDARDS §4.2/§4.8 不算失败），无资产缺失 SKIP。C2：grep stereo_camera.cpp/h 零 census_enabled 命中，源码核实 line 1171。make_stripes：全文件仅 :357 定义一处。源码 §3.2 注释禁用 token grep 零命中（测试 :965 char** argv 为代码签名非注释）。基线比对脚本对比 430 vs 535 条逐条 diff。

## 未完成项
- C2 输出级验证（T4 做不到）——挂 T5：必须补 census_enabled=false 与 HEAD 逐像素容差 0 的实跑用例
- 方案 §7 偏差台账未登记 3×3 块累加；Python 复刻 bad=242/800→3×3 后 bad=0 证据未落盘——待补
- 反向护栏 invalid_ratio<0.9 在合成场恒真，真正有判别力的是 matches_true>total/2——建议 T8 前改判据或补遮挡合成场
- make_stripes 零调用，重复纹理/歧义场景未覆盖——登记为遗留风险，本轮不改代码
- 提示词给的手册 diff +193/-31 与本轮工作树实测 +169/-24 不符，口径差异待父会话核实（本轮以工作树为准）

## 遗留风险
- LDS 21536 B 超 GL 4.3 规范下限 16384 B，只满足下限的实现上会分配失败（C5041）；真机 RTX 5060 Laptop 实测 49152 B 可分配、AMD 610M 65536 B，换机器需复核。
- 合成裁剪场无遮挡、无重复纹理（make_stripes 零调用），反向 0% 无效与 1166/1166 命中真值只对随机噪声场成立，真实双目图像的歧义/遮挡未覆盖。
- 锚点护栏 anchor_formula_uses_signed_max_disparity 是纯 grep 文本断言，防不住 ±1 偏移、+d 写成 -d 等语义错误。
- 实现轮自述 C2 哈希口径 SHA256 2f1c930c…（231 行）不可复现（前次质量轮穷举 40+ 口径均未命中，实测 229 行）；后续勿以该哈希为复核基准。
- ⑤ 与 ① 的 uniqueness_ratio 量纲不同（百分比 vs 绝对余量×10），T5 接开关时若默认值不分开，唯一性检验严格程度差一个数量级。
- ⑤ 尚未接入 CPU 管线，端到端 ≤25ms（C4）、真机 A/B（T7）全部未验证。

## 下一步建议
1. 父会话裁定有条件放行后进入 T5：CPU 侧接线——stereo_camera.cpp 接 census_enabled 开关，true 时先调 ④ 两次产出描述子图再以四 binding 上传 ⑤；false 路径以「逐像素容差 0」实跑用例钉死（C2 闭环）。
2. T8 前：方案 §7 补 3×3 块累加偏差台账；把 Python 复刻 bad=242/800→3×3 后 bad=0 的脚本与输出落盘；反向护栏改「命中真值比例」判据或补带遮挡合成场；重复纹理场景补 make_stripes 调用。
3. 交接前父会话跑 git status 核对工作区未被本质量轮改动（本轮除 run7_t4q_* 日志与本检查点外零写入）。

## 交接摘要（四字段）
| 字段 | 内容 |
|---|---|
| 完成项 | 补完 T4 质量轮剩余 7 组项并独立取证：Release 构建+实跑 8/8、Debug 全量 ctest 12 Passed/3 Disabled/0 failed、mylib_CV 双配置构建零错误、手册 §6.3 全文逐节比对与源码一致、方案九项规范判据逐条通过、基线 430→535 脏改比对无白名单外触碰、C2 输出级与 make_stripes 代表性完成评估；累计 11/11 项全部裁定；三项特别裁定 (a)(b)(c) 全部确认登记；最终结论「有条件放行」。证据：examples/Robot Control/logs/run7_t4q_01_full_verdict.log 等 5 个新日志。 |
| 未完成项 | C2 输出级验证（T4 做不到，挂 T5：必须补 census_enabled=false vs HEAD 逐像素容差 0 实跑用例）；方案 §7 未登记 3×3 块累加、bad=242/800→0 证据未落盘；反向护栏 invalid_ratio<0.9 恒真待改判据；make_stripes 零调用致重复纹理/歧义场景未覆盖（质量轮不改代码，登记为条件项）；手册 diff +193/-31（提示词）vs +169/-24（工作树）口径差异待父会话核实。 |
| 遗留风险 | LDS 21536 B 超 GL 4.3 下限 16384 B 换机器需复核；合成场无遮挡/无歧义致护栏判别力不足；锚点护栏为纯文本断言防不住语义错误；实现轮 C2 哈希口径不可复现；⑤/① uniqueness_ratio 量纲不同，T5 默认值须分开；端到端耗时与真机 A/B 未验证。 |
| 下一步建议 | 有条件放行后进入 T5 完成 CPU 接线与 C2 实跑闭环；T8 前补偏差台账、证据落盘、护栏判据/遮挡场、make_stripes 调用；交接前核对 git status 确认本轮零越界写入。 |
