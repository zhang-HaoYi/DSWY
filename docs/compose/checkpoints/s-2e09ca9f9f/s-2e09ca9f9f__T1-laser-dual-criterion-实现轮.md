# T1-laser-dual-criterion-实现轮

生成时间：2026-12-09T11:42:03.926Z
> 会话：s-2e09ca9f9f

## 本轮目标
把 py 侧红点检测从「a>150 + 开运算 + 取最大面积」改为「近白偏红核心 + 外围红色光晕」双层判别，并补 1Hz 限流红点日志；只改 laser_detector.py 与 realtime.py。

## 变更文件
- examples/Robot Control Python Node/yolov8-pose/src/laser_detector.py：全文重写。模块头注改为说明原 a>150 单阈值两种失效（过曝核 a 实测可低至 135~145、面积相近噪声并存时取最大不可靠，噪点 1536 压过真斑 364）与核心+红晕可分开的原因（激光=近白核+强红晕；红布/木纹/皮肤高 a 低 L 无近白核；饱和蓝 GUI 有近白核但 b 低，用 b>=100 排除；黄框 a≈106 过不了 a 下限）。全部阈值提为模块级常量：LASER_CORE_L_MIN=200 / LASER_CORE_A_MIN=135 / LASER_CORE_B_MIN=100 / LASER_HALO_A_MIN=175 / LASER_HALO_B_MIN=100 / LASER_HALO_OPEN=False / LASER_HALO_OPEN_KERNEL=3 / LASER_BLOOM_RADIUS=6 / LASER_BLOOM_MIN=40 / LASER_BLOOM_RATIO_MIN=3.0 / LASER_CORE_MIN_AREA=8 / LASER_CORE_MAX_SPAN_RATIO=0.06 / LASER_CORE_MAX_AREA_RATIO=0.01，每条带可调方向注释。detect_laser 流程：cvtColor 取 L/a/b -> core 掩膜（不开运算）-> halo 掩膜（按常量可选开运算）-> cv2.integral 建 halo 积分图 -> core 8 连通域 -> 逐域面积/跨度/面积比/红晕过滤 -> 取 redBloom 最大者 -> 返回 (u, v, redBloom)。删除旧常量 LASER_A_THRESH / LASER_OPEN_KERNEL / LASER_MIN_AREA / LASER_MAX_AREA_RATIO / LASER_MAX_SPAN_RATIO / LASER_MIN_FILL / LASER_MAX_ASPECT（均为旧判据专用）。无 HoughCircles / fitEllipse / 环形 findContours，仍为方案 A。
- examples/Robot Control Python Node/yolov8-pose/realtime.py：新增模块级常量 LASER_LOG_INTERVAL_S: Final[float] = 1.0（:1200）与限流状态变量 _laser_log_last_ts: float = 0.0（:1203）；新增函数 _log_laser(laser, laser_score)（:1206-1229），内部 time.monotonic 判间隔，命中打「[realtime] 红点 hit u=.. v=.. bloom=.. k=(x,y,z)m 或 k=null」，未命中打「[realtime] 红点 no-target」，两种分支都 flush=True；3D 值经既有 _proto_pt 换算为协议系米（_proto_pt 实现一字未改）。gate 阶段激光检测块（原 :1589-1607，现 :1622-1640）：注释改述双层判别，新增 laser_score = 0.0 初值、命中分支接 redBloom、异常分支同时清零 laser_score，块尾调用 _log_laser(laser, laser_score)。out_q 元组仍 8 项（:1644 未动），draw_rgb_overlay 与 build_tracks_line 未动。
- 落地副本：build/bin/Release/Robot Control/package/yolov8-pose/ 下的 realtime.py 与 src/laser_detector.py 未能覆盖——Copy-Item 被拒绝（Access denied）。原因经 icacls 确认为该目录 ACL 带「Mandatory Label\Medium Mandatory Level:(OI)(CI)(NW)」，而本会话进程处于 Low Mandatory Level，属完整性级别拒绝，按全局约束不得自行降低完整性级别或改 ACL，已在报告中上报，待父会话/用户提权后重跑 Copy-Item 并校验 SHA256。

## 关键决策
- halo 掩膜开运算 A/B 实测后裁定关闭（LASER_HALO_OPEN=False）。A 版（开运算）5 图结果：(158.5,129.8,bloom 273) / (1539.9,220.2,241) / None / (97.7,79.9,190) / (54.7,52.6,187)；B 版（不开运算）：(158.5,129.8,273) / (1539.9,220.2,250) / None / (97.7,79.9,192) / (54.7,52.6,197)。两版命中坐标逐个相同、被拒连通域集合相同，redBloom 仅差 0~10。耗时：640x480 三帧 x100 轮随机交错各 300 样本，new(default 不开运算) med=2.694ms，new(halo_open=True) med=2.764ms，开运算贵 +0.070ms；单测 3x3 erode+dilate 0.1064ms。等价而更慢 -> 按规格选不开运算，并在模块头注与常量注释里用实测数字说明（挡掉细红丝的工作实际由 LASER_BLOOM_MIN 承担：1px 红丝框住近白小斑、2px 红丝、红色小字笔画三个专项探针两版决策相同）。保留开关以便现场切回。
- 红晕分取 redBloom 像素数（boxSum - coreArea），候选排序按 redBloom 最大，不再用面积排序——与已取证结论一致（面积类评分在同样素材上无法分开）。
- 过滤顺序按规格：先面积<8 拒、再 max(w,h)>0.06*短边 拒、再 area>0.01*H*W 拒，最后红晕判「bloom<40 且 bloom/max(1,area)<3.0」双条件同时不满足才拒（绝对下限与比例下限取或），在剩余候选里取 redBloom 最大。
- core 掩膜不做开运算（近白像素本就少，开运算会腐蚀掉过曝核），开运算环节按用户裁定保留在 halo 掩膜上并由常量控制，默认关闭。
- 1Hz 日志放在 gate 线程内 detect_laser 之后（而非主线程），与用户「加一句打印」的现场观察诉求一致；限流状态用模块级蛇形小写 _laser_log_last_ts + global 声明，避免占用裸全局可变名。

## 验证方式与结果
5 张实拍图（cv2.imdecode(np.fromfile(...), IMREAD_COLOR) 读中文路径）全部符合目标：185803 255x255 -> (158.5, 129.8) bloom=273；190645 1755x848 -> (1539.9, 220.2) bloom=250；190755 543x310 -> None；190839 172x309 -> (97.7, 79.9) bloom=192；190854 126x122 -> (54.7, 52.6) bloom=197，偏差均 <=0.5px。C5 核验：185803 上 L>=230 且 100<=a<=115 的黄色叠加层像素共 364 个，全部被 core 的 a>=135 下限挡在掩膜外（core 连通域内不存在 a<130 的像素），黄框未进候选。6 项合成图全部通过：1 纯色无红点 -> None；2 单红点 -> (160.0,120.0,99)；3 双红点取红晕大者 -> (250.0,120.0,303)（左点红晕更薄被弃）；4 仅黄口字框 -> None（core 像素 0）；5 纯蓝 (255,0,0) -> None，蓝底+白心 -> None（b 下限排除）；6 过曝近白核 a=135（旧 a>150 阈值会拒）-> (160.0,120.0,91) 命中，即本轮要救回的情形。耗时（640x480，真实光斑补丁贴真实背景，3 帧 x100 轮随机交错，各 300 样本）：旧实现 med=1.927ms / mean=1.944；新实现（默认）med=2.694ms / mean=2.718 / p95=3.196；新实现（halo 开运算）med=2.764ms。增量 +0.767ms，上限 5.8ms 内且低于方案预估的 +1.7ms。分项（交错 400 样本，中位）：cvtColor 0.344ms、core 掩膜 0.671ms、halo 掩膜 0.490ms、halo 开运算 0.106ms、积分图 0.285ms、core CCA 0.793ms。日志：真实 realtime.py 的 _log_laser 直跑，5 秒按 27fps 调用 134 次只产生 5 行（<=6 行达标）；字段齐全，实测三行样本见报告；命中且有深度打 k=(0.850,0.012,-0.030)m，无深度打 k=null，未命中打「红点 no-target」。py_compile 两个文件 exit=0。git status 在该目录下只有这两个文件为 M，无新增 untracked、无 __pycache__ 残留。

## 未完成项
- 落地副本未完成：build/bin/Release/Robot Control/package/yolov8-pose/realtime.py 与 src/laser_detector.py 未能覆盖（Copy-Item 报 Access denied）。icacls 显示该目录带 Mandatory Label\Medium Mandatory Level:(OI)(CI)(NW)，本会话进程为 Low Mandatory Level；按全局约束不得自行降完整性级别或改 ACL，需父会话或用户提权后重跑复制并校验 SHA256。源侧 SHA256：realtime.py FF210BE795890616D7948A6B57154414885A97803E3E5D8A4B2A6789E14CB4E9，laser_detector.py C7E6ACBD1973925B687E4CD79DF8E8AF02A1C9226D5D64C00271477A2874DD9E。

## 遗留风险
- 落地副本未同步，用户现在直接跑 rocore.exe 仍是旧检测逻辑；需提权后复制才生效。
- LASER_CORE_MIN_AREA=8 与 LASER_CORE_MAX_SPAN_RATIO=0.06 是按现有截图尺度定的，报告已证实 0.5 倍缩放后真斑核心缩到 8~10px 会漏检；真实 640x480 实机帧尚未由用户回传复核。
- redBloom 依赖 a>=175 强红晕：若现场环境光把红晕冲淡到 a<175 会漏检，需下调 LASER_HALO_A_MIN 或 LASER_BLOOM_MIN。
- b>=100 排除饱和蓝：若出现白核+蓝晕或紫红 UI 元素可能误检。
- 新增约 +0.77ms/帧（实测），27fps 下多占约 2% 单核；若与 yolo 推理、depth 构建同核竞争仍可能影响节拍。
- 日志在 gate 线程内打印，与主线程 27fps 的 f# 行可能偶发交错；1Hz 下影响极小。

## 下一步建议
1) 提权重跑 Copy-Item 把两个文件复制到 build/bin/Release/Robot Control/package/yolov8-pose/ 并用 Get-FileHash 校验 SHA256 一致；2) 用户在 640x480 实机画面上跑一次确认命中与日志可读；3) T2 质量轮独立复跑 5 图 + 6 合成 + 640x480 计时，并证伪 C1（无环形拟合）、C4（日志 <=1Hz 且字段齐）、C5（黄框未进候选）、halo 开运算 A/B 结论。

---

# T1-laser-dual-criterion-实现轮

生成时间：2026-12-09T11:47:10.335Z
> 会话：s-2e09ca9f9f

## 本轮目标
把 py 侧红点检测从「a>150 + 开运算 + 取最大面积」改为「近白偏红核心 + 外围红色光晕」双层判别，并补 1Hz 限流红点日志；只改 laser_detector.py 与 realtime.py。

## 变更文件
- 激光检测本体：examples/Robot Control Python Node/yolov8-pose/src/laser_detector.py 全文重写（206 行）。模块头注四段：旧 a>150 单阈值两种失效（过曝核 a 实测 135~145 被 3x3 开运算腐蚀掉真斑；面积相近噪声并存时噪点 1536 压过真斑 364，旧实现报 (107.1,13.3) 与 (1456.2,564.8)）；核心+红晕为何能分开（激光=近白核+强红晕；红布/木纹/皮肤高 a 低 L 无近白核；饱和蓝 GUI b 低用 b>=100 排除；黄叠加框 a≈106 过不了 a 下限）；halo 开运算的 A/B 实测结论与关闭理由；尺寸合理性过滤口径。常量全部模块级并注明可调方向：LASER_CORE_L_MIN=200(:66) / LASER_CORE_A_MIN=135(:69) / LASER_CORE_B_MIN=100(:71) / LASER_HALO_A_MIN=175(:76) / LASER_HALO_B_MIN=100(:78) / LASER_HALO_OPEN=False(:88) / LASER_HALO_OPEN_KERNEL=3(:91) / LASER_BLOOM_RADIUS=6(:96) / LASER_BLOOM_MIN=40(:99) / LASER_BLOOM_RATIO_MIN=3.0(:102) / LASER_CORE_MIN_AREA=8(:106) / LASER_CORE_MAX_SPAN_RATIO=0.06(:109) / LASER_CORE_MAX_AREA_RATIO=0.01(:112)。detect_laser(:115-206)：cvtColor 取 L/a/b -> core 掩膜（不做开运算）-> halo 掩膜（按 LASER_HALO_OPEN 可选开运算）-> cv2.integral 积分图 -> core 8 连通域 -> 逐域按 面积<8 / max(w,h)>0.06*短边 / area>0.01*H*W / redBloom<40 且 bloom/max(1,area)<3.0 过滤 -> 取 redBloom 最大者 -> 返回 (u, v, redBloom)。旧常量 LASER_A_THRESH、LASER_OPEN_KERNEL、LASER_MIN_AREA、LASER_MAX_AREA_RATIO、LASER_MAX_SPAN_RATIO、LASER_MIN_FILL、LASER_MAX_ASPECT 已删除。无 HoughCircles / fitEllipse / 环形 findContours，仍为方案 A。
- 日志：examples/Robot Control Python Node/yolov8-pose/realtime.py 新增 LASER_LOG_INTERVAL_S: Final[float] = 1.0(:1200)、_laser_log_last_ts: float = 0.0(:1203)、_log_laser(laser, laser_score)(:1206-1229)。命中打 [realtime] 红点 hit u=.. v=.. bloom=.. k=(x.xxx,y.yyy,z.zzz)m 或 k=null，未命中打 [realtime] 红点 no-target，两分支均 flush=True；3D 经既有 _proto_pt 换算为协议系米（_proto_pt 未改一行）。gate 阶段激光块（:1622-1640）：注释改述双层判别，新增 laser_score=0.0、命中接 redBloom、异常分支清零，块尾调用 _log_laser。out_q 元组仍 8 项（:1644 未动）、draw_rgb_overlay 与 build_tracks_line 未动（git diff 无相关 hunk）。
- 落地副本未完成：build/bin/Release/Robot Control/package/yolov8-pose/{realtime.py, src/laser_detector.py} 覆盖被拒（Copy-Item 与 [System.IO.File]::Copy 都 Access denied，同目录写 .probe 也拒），读正常。icacls 显示目录带 Mandatory Label\Medium Mandatory Level:(OI)(CI)(NW)，本进程 whoami /groups 为 Low Mandatory Level → 完整性级别拒绝。按全局约束不改 ACL、不降完整性级别、不换目录，已上报待提权。源侧 SHA256：realtime.py FF210BE795890616D7948A6B57154414885A97803E3E5D8A4B2A6789E14CB4E9；laser_detector.py 24DD4F3C3BA9B4A042B05681D86EEF322E6B11F15E342544C824EEA44FA764B3。

## 关键决策
- halo 掩膜开运算 A/B 裁定关闭（LASER_HALO_OPEN=False）。结果等价：开运算版 5 图 (158.5,129.8,bloom 273) / (1539.9,220.2,241) / None / (97.7,79.9,190) / (54.7,52.6,187)；不开运算版 (158.5,129.8,273) / (1539.9,220.2,250) / None / (97.7,79.9,192) / (54.7,52.6,197)。坐标逐个相同、被拒连通域集合相同、redBloom 仅差 0~10。耗时按配对差值中位：开运算版更慢 +0.077 ms 与 +0.086 ms（两轮 250 对 x 3 帧；p25/p75 分别 -0.193/+0.384 与 -0.206/+0.394），单测 3x3 erode+dilate 约 0.05~0.11 ms。等价且更慢 → 选不开运算，理由基于实测写入模块头注与常量注释，并保留开关可切回。
- 耗时对比统一用配对差值中位（同轮内 A/B 背靠背、每对取差），因为本机同时跑 DeepSeek Harness 等进程，独立取中位的差被负载漂移放大 2~4 倍。该口径下 new(default)-old = +1.132 / +1.354 ms（两轮 250 对 x 3 帧）；另两种口径记录为参考：随机交错 300 样本各取中位得 +0.767 ms（负载轻）与 +1.123 / +2.49 ms（负载重）。三种口径下新实现中位均低于 5.8ms 上限。
- 排序维度用 redBloom 最大（不再用面积），与已取证结论一致：面积、面积乘填充率、面积乘亮度在同样素材上都无法分开。
- 红晕判据用「绝对下限 40 或 比例下限 3.0」取或（双条件同时不满足才拒），让大核心配大光晕、小核心配小光晕都能过。
- core 掩膜不做开运算（会腐蚀掉过曝近白核）；开运算环节按用户裁定保留在 halo 掩膜上并由 LASER_HALO_OPEN 控制。
- 1Hz 日志落在 gate 线程内 detect_laser 之后，贴合用户「我看不到打印、组播没消费者、加一句打印」的现场观察诉求；限流状态用模块级蛇形 _laser_log_last_ts + global 声明，不动 out_q 结构。
- realtime.py 里 3 处历史存量 🔒（:1775/:1792/:1848）不在本轮 diff 内，按 STANDARDS §3.3「变更该处注释时整改」不动，避免扩大改动面。

## 验证方式与结果
5 张实拍图（cv2.imdecode(np.fromfile(...), IMREAD_COLOR) 读中文路径）全 PASS，偏差 <=0.5px：185803 255x255 -> (158.5,129.8) bloom=273；190645 1755x848 -> (1539.9,220.2) bloom=250；190755 543x310 -> None；190839 172x309 -> (97.7,79.9) bloom=192；190854 126x122 -> (54.7,52.6) bloom=197。C5 核验：185803 上 L>=230 且 100<=a<=115 的黄色叠加层像素 364 个全部被 core 的 a>=135 挡在掩膜外，保留的 core 连通域最大 a 分别为 185/200/183/194，黄框未进候选。6 项合成图全 PASS：1 纯色无红点 -> None；2 单红点 -> (160.0,120.0,99.0)；3 双红点取红晕大者 -> (250.0,120.0,303.0)（左点红晕薄被弃）；4 仅黄口字框 -> None（core 像素 0）；5 纯蓝 (255,0,0) -> None、蓝底+白心 -> None；6 过曝近白核 LAB a=135（旧 a>150 会拒）-> (160.0,120.0,91.0) 命中，即本轮要救回的情形。耗时（640x480，真实光斑补丁贴真实背景，3 帧）：配对差值中位 new-old +1.132/+1.354 ms；halo 开运算 - 不开 +0.077/+0.086 ms；分项（交错 400 样本中位）cvtColor 0.344ms、core 掩膜 0.671ms、halo 掩膜 0.490ms、halo 开运算 0.106ms、积分图 0.285ms、core CCA 0.793ms，合计约 2.7ms 与整管线中位一致；上限 5.8ms 满足。日志：直跑真实 realtime.py 的 _log_laser，5 秒按 27fps 调用 134 次只产出 5 行；三行实测样本 [[realtime] 红点 hit u=158.5 v=129.8 bloom=273 k=(0.850,0.012,-0.030)m / [realtime] 红点 no-target / [realtime] 红点 hit u=97.7 v=79.9 bloom=192 k=null]，四要素齐全。flush=True 已用子进程存活期间读重定向文件证明（子进程 print 后 sleep 22s，父进程读到 73 字节完整一行）。py_compile 两文件 exit=0；注释禁令扫描 backtick=0、双星号=0、无新增 emoji；git status 该目录仅两文件为 M，无 untracked、无 __pycache__。

## 未完成项
（无）

## 遗留风险
- 落地副本未同步：build 下仍是旧 realtime.py（99332 字节）与旧 laser_detector.py（6682 字节），用户现在跑 rocore.exe 行为不变。需提权后重跑复制并校验 SHA256。
- LASER_CORE_MIN_AREA=8 与 LASER_CORE_MAX_SPAN_RATIO=0.06 依据现有截图尺度定；方案文件已证实 0.5 倍缩放后真斑核心缩到 8~10px 会漏检，真实 640x480 实机帧尚待用户回传复核。
- redBloom 依赖 a>=175 强红晕：现场环境光把光晕冲淡到 a<175 会漏检，需下调 LASER_HALO_A_MIN 或 LASER_BLOOM_MIN。
- b>=100 排除饱和蓝：出现白核+蓝晕或紫红 UI 元素时可能误检。
- 新增约 +1.1~1.4 ms/帧（配对口径），27fps 下约多占 3% 单核；若与 yolo 推理、depth 构建同核竞争可能影响节拍。
- 日志在 gate 线程打印，与主线程 27fps 的 f# 行可能偶发交错；1Hz 下影响极小。
- 本机负载波动大（旧实现中位在 1.78~5.95ms 间浮动），质量轮独立计时与实现轮数字差异可能超 20%，需按配对或最小值口径归因。

## 下一步建议
1) 提权后 Copy-Item 两文件到 build/bin/Release/Robot Control/package/yolov8-pose/ 并用 Get-FileHash 校验（源侧 SHA256 见变更清单）；2) 用户在 640x480 实机画面上跑一次确认命中与日志可读，回传截图复核阈值；3) T2 质量轮独立复跑 5 图 + 6 合成 + 计时，并证伪 C1（无环形拟合）、C4（日志 <=1Hz 且字段齐）、C5（黄框未进候选）与 halo 开运算 A/B 结论。
