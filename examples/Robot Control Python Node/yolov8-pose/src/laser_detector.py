"""红点（激光光点）检测：近白偏红核心 + 外围红色光晕双层判别 + 白顶帽峰值择优。

本模块只依赖 numpy + cv2，不 import torch / ultralytics，可独立测试。
检测范式与改造前一致（方案 A）：LAB a 通道阈值分割 + 形态学处理 + 8 连通域质心，
判别维度从单一 a 阈值换成「核心 + 红晕」两层，再用白顶帽隔离小亮峰，不做任何
圆环拟合或轮廓回退。


改造前为什么失效（实测，不是推测）
==================================
旧判据是 a > 150 单阈值 + 3x3 开运算 + 在合格候选里取面积最大，有两种失效：

1. 过曝真光斑被自己吃掉。激光点中心过曝后接近白色，LAB 的 a 只有 137~145，
   低于 150 的阈值，掩膜里根本没有这块像素；3x3 开运算又进一步腐蚀掉残留边缘。
   真斑压根没进候选，于是「取最大」只能从背景暗红噪声里挑一个（人脸近景那张
   就是这样彻底漏检，旧实现报 (107.1, 13.3)，画面里真斑在 (97.7, 79.9)）。
2. 面积排序不可靠。多个面积相近、填充率也达标的噪声候选并存时，「取面积最大」
   没有判别力：嘈杂大图里噪点 area=1536 压过真斑 area=364，旧实现因此报
   (1456.2, 564.8)，而真斑在 (1540, 220)。


为什么「核心 + 红晕」能分开
==========================
激光点有两个同时成立的特征：中心是近白（过曝）、紧邻一圈强红（光晕）。
其余高 a 物体缺其中之一：
* 红布、木纹、皮肤：a 高但 L 低，没有近白核心，进不了 core 掩膜；
* 饱和蓝 GUI 元素：有近白像素，但 a 被蓝通道抬高、b 很低，用 b 下限排除；
* 截图里的黄色口字靶心框（已绘制叠加层）：L 高、a 只有 106，过不了 a 下限。

判定用的分离度指标之一是 redBloom：核心连通域外扩 LASER_BLOOM_RADIUS 像素的方框内，
halo 掩膜的像素数减去核心面积，即「核心周围有多少强红像素」。


为什么还要加白顶帽（本轮的判别主维度）
====================================
只靠 redBloom 排序有一个实测无解的死角：红白包装袋那块背景域的 bloom 到 482~555，
永远压过真光斑的 212~223，无论怎么调红晕阈值都翻不了盘。原因是 bloom 是「绝对红晕
像素数」，大面积红色物体天然占优。同时绝对亮度判据（曾用 LASER_SAT_L_MIN=228）也
已被证伪：真斑 205406 的核内 L 峰值只有 213，而误检 195134 高到 242、195403 到 241，
穷举 236~250 没有任何一档能同时保住暗光真斑 195445（242）并拒掉 195134（同为 242）。

改用白顶帽（white top-hat）：top-hat = L 减去大核开运算，只剩「小而亮的孤立峰」。
激光是小而饱和的孤立峰（突出度极高），被照亮的皮肤、白墙、反光面、GUI 面板是
大面积平坦区域（突出度接近 0）。实测在背景增益 0.20~1.30 全档上，真斑的 th7
恒定不变，是各候选统计量里唯一与局部背景亮度解耦的量。

实测（本轮独立重跑，矩形 7x7 核、候选自身像素集上的峰值）：
* 真斑 th7：195445 为 68、185803 为 93、190839 为 132、190854 为 130、205406 真斑为 83；
* 真实相机画面的误检 th7：210152 被照亮皮肤 25、205406 红袋 23；
* 面积类与绝对亮度类判据在这两组上的间隔分别是负值与 0，唯有 th7 给出正间隔（约 +43）。

矩形核对 5/7/9/11/13 五档复测，真斑侧最弱者仍显著高于误检侧最亮者，五档间隔都为正
（本轮实测 k=5 为 +27、k=7 为 +43、k=9 为 +33、k=11 为 +33、k=13 为 +30），所以
不存在「只有 7 档干净」这回事；取 7 只是沿用已验收口径并保住 5 基线逐位不变。


平台度门已移除（原 th7/th31 比值不可用）
==========================================
旧版用 31x31 大核的峰值 th31 做分母，以 th7/th31 作「峰有多尖」的判据。该物理含义
已被本轮独立实验推翻：MORPH_TOPHAT 等于原图减去开运算，背景越暗，开运算越贴近黑
背景，th31 越接近光斑自身亮度，比值越小 —— 它实际度量的是局部背景有多亮，而不是
峰的尖锐程度。把真实 195445 的背景按增益 0.70/0.50/0.35/0.20 压暗而光斑一像素不改，
th7 恒为 68，th31 从 74 单调涨到 209，比值从 0.919 跌到 0.325，真斑从命中变成漏检。
这正对应用户最早报的「纯黑吸光/漫反射材料下激光变暗」工况，故整体移除该比值门。

移除后只保留 th7 绝对门：th7 在背景 0.20~1.30 全档恒为 68/93，与背景亮度解耦；而
真实误检 210152 与 205406 红袋的 th7 只有 25/23，取 LASER_TOPHAT_MIN=40 仍把两类
分开。代价是 GUI 里中等大小白块（th7 约 70）不再被平台度压掉；按用户裁定真实相机
画面才是验收对象，GUI/Stereo 截图只作压力样本，不以其误检扣分。

旧版的「该比值与绝对照度无关」是错误头注，本轮已按实测数据改正并删除该比值门。


白核候选不再走第二段
====================
上一版把「纯白过曝核」做成第二段：第一段最优候选的核内 L 峰值若低于 LASER_SAT_L_MIN
才进第二段，且第二段要求 L>=250 的裁切像素。这个设计有结构性漏检带：第一段命中的候选
若 L 峰值落在 200~227，会被转走，而第二段又要求 L>=250，于是既不走第一段也不进第二段，
合成真斑因此漏检（同帧第一段能命中 (320,240) 却返回 None）。该判据已整体移除。

现在「纯白裁切像素连通域」与 core 连通域是同等的候选来源，二者一起过染色门、尺寸门、
红晕门与白顶帽门，最后统一取 redBloom 最大者。这样 205406 的碎裂真斑由纯白团自己
作为候选胜出（质心 (193.10, 272.55)，与放大目视的亮点中心一致），不再依赖任何亮度分段。


暗光场景为什么要放宽 halo 口径并补一道染色过滤
============================================
红晕口径最初取 a>=175，前提是激光光晕足够亮。实拍复核发现该前提在现场不总成立：
激光打在纯黑吸光或漫反射材料上时，光斑整体变暗，全帧可能一个 a>=175 的像素都没有，
halo 掩膜为空，旧实现因此在建积分图之前就返回 None（195445 那张即为此例：客户区
639x480，真斑在 (563,302)，全帧 a 最大值只有 168，a>=175 的像素数为 0；这与 L 阈值
无关，把 L 降到 150 仍返回 None）。同一张图真斑的 core 连通域面积 16、跨度 6，本身
完全合格，即失败纯粹来自红晕口径过高。

单降 halo 口径不够，且靠不住：把 halo 降到 160 后 195445 的 bloom 只有 25，低于
LASER_BLOOM_MIN=40 仍被拒；halo 再往下虽然能救回 195445（145 时 bloom 196、120 时
290），但红晕像素数被灌到接近全图暗红分布，redBloom 对暗红背景就失去了分辨力。
降 LASER_BLOOM_MIN 或 LASER_CORE_L_MIN 同样会立刻在正常亮度素材上引入误检。因此
改用与亮度正交的染色维度：红晕口径下调到 LASER_HALO_A_MIN=155，同时要求 core
连通域内必须存在 a>=LASER_DYE_A_MIN 的像素，即核确实被激光染红。实测 area>=8 的
core 连通域按 a 最大值排序，真斑为 164/170/159/166/160，而暗红布面 190755 的 45 个
连通域最高只有 152；红塑料袋上压着白色广告字的那张截图（636x387）最高到 156，
两个干扰源把下界顶到 156。这道过滤是承压的那一道：把它关掉后 190755 立刻
误检到 (209.2,278.9)，而 halo 保持 155 一路降到 120、190755 仍是 None。

上界不是由阈值调参撑住的，是由真斑自己的染色峰值撑住的：最低的真斑是 190839 的
159，所以 LASER_DYE_A_MIN 落在 157 时，上下各余 1 与 2 个单位。这条余量很薄，
它反映的是「绝对 a 阈值判别被照亮皮肤与激光红晕」这一维度的固有上限，不是本值选得不好：
红塑料袋白字（a 峰 156）与被激光照亮的皮肤在 a 上与真斑同类，靠再抬阈值只会先打死真斑。
要根治需要换成与底色无关的维度，属已知遗留。

染色过滤只做一次全图统计：把 core 与 a 下限相交的掩膜当作布尔索引，直接在标签图上
取出去重后的标签集合，再据此置位一个长度等于连通域数的布尔表。开销随染色像素数增长
而非 core 连通域数乘性增长，避免逐连通域切片索引带来的线性放大。

已知遗留：LASER_CORE_L_MIN=200 是更暗情形的硬边界。把真斑按亮度保留比例 k 逐步调暗，
k<=0.90 时核像素跌破 L>=200，core 掩膜为空，本模块仍会漏检；要根治这类工况需要
相对亮度判据或双路径，本轮不做，且已实测的纯自适应（P99.5 乘 0.78）与双路径方案
在现有素材上分别表现为漏检与误检，不可直接启用。


核心过曝到纯白时，纯白团本身就是光斑中心
========================================
激光最亮处完全裁切到纯白，LAB 的 a 不是「偏高」而是回到中性 128。2026-12-05 205406
那张（442x589，木桌，画面内确有激光）就是这一档，实测该帧真斑在 (191,269) 附近，
中心 5x5 的像素是 L=255、a=128、b=128 的纯白，a 反而比 LASER_CORE_A_MIN=135 还低。

于是 core 掩膜把过曝中心整块排除，只剩外面那一圈红环。而那圈环被传感器噪声撕成碎片：
该帧 core 掩膜共 64 个连通域，真斑附近是 5 块，面积分别 3、2、2、6、1，全部低于
LASER_CORE_MIN_AREA=8 被面积门拒掉。真斑就此从候选里消失，唯一合格候选变成左上
红白包装袋那块 (127.42,172.64)（面积 55、a 峰 168），于是输出了背景上错误的位置。

把纯白像素本身当作候选来源就解决了这一档：激光过曝后那团纯白就是光斑中心，质心直接
落在它上面，比「并回红环再取质心」更准。纯白像素自带 a=128，过不了染色门，所以
「被红环包围」这条只能靠邻域里的 core 像素来证（LASER_WHITE_BRIDGE），再叠加红晕门
与白顶帽门。纯白窗框、白瓶、白字都不会自成候选。

core 掩膜刻意不做开运算：近白像素本来就少，开运算会把过曝核直接吃掉。

halo 掩膜的开运算默认关闭（LASER_HALO_OPEN）。改造前开运算之所以必要，是因为旧判据
先靠形态学把细红丝和零散红噪点从候选里剥掉、再靠面积排序，剥不干净就会选错。新判据里
挡掉细红丝的工作已由 redBloom 与白顶帽共同承担：细红丝像素分散在方框内累计不到
LASER_BLOOM_MIN，也切不出高突出度的峰。实测两版（开 / 不开）在 5 张实拍图上的命中
坐标逐个相同、被拒连通域集合也相同，redBloom 仅差 0~10；640x480 全管线配对计时上
不开运算每帧低 0.077~0.086 ms。既然等价且更快，就按实测关闭，并保留开关以便现场
需要时切回。


合理性过滤（保留防大面积高红域的老口径）
=======================================
激光点是小目标，除红晕分与白顶帽之外仍做尺寸合理性过滤，任何一条不满足即拒：
* 面积小于 LASER_CORE_MIN_AREA 视为噪点；
* 宽或高超过 LASER_CORE_MAX_SPAN_RATIO * 短边 视为细长红条/大红域；
* 面积超过 LASER_CORE_MAX_AREA_RATIO * H * W 视为背景大红域；
* core 连通域内没有 a>=LASER_DYE_A_MIN 的像素视为未被激光染红的白高光或暗红布面；
* 红晕不足（redBloom 低于下限且低于核心面积的倍数）视为无光晕的白点/高光；
* 白顶帽峰值不足视为大面积亮面而非小亮峰；平台度比值门已移除，因其与背景亮度耦合。
过滤在选最优之前：背景大红域一定比真光斑大，先取最大再过滤会把「大红域被拒」
误判成「整帧无目标」而漏掉真光斑。

白顶帽只在候选包围盒外扩核尺寸的小 ROI 上算，不扫全图：实测 ROI 版与全图版在全部
真实截图候选上峰值逐个相同（差异 0 处），单次开销从 0.340 ms 降到 0.018 ms（7x7）、
从 0.674 ms 降到 0.036 ms（31x31）。
"""

from __future__ import annotations

import cv2
import numpy as np

__all__ = ["detect_laser"]

# ---- 核心（近白偏红）掩膜阈值：L 高 + 仍偏红 + 排除饱和蓝 ----
#: core 掩膜的 L 下限（0..255，高亮近白）。可调：现场偏暗环境光下漏检就下调（如 190）；
#: 室内白色物体（纸张、天花板反光）误检增多就上调（如 210）。
LASER_CORE_L_MIN: int = 200
#: core 掩膜的 a 下限（0..255，128 为中性）。可调：过曝核 a 实测可低至 137，
#: 上调（如 150）会重新漏掉过曝真斑；下调（如 125）会让白墙偏红像素涌入。
LASER_CORE_A_MIN: int = 135
#: core 掩膜的 b 下限（0..255，128 为中性）：排除饱和蓝 GUI 像素（其 b 很低）。
LASER_CORE_B_MIN: int = 100

# ---- 红晕（强红）掩膜阈值 ----
#: halo 掩膜的 a 下限（强红）。取 155 而非 175：激光打在纯黑吸光或漫反射材料上时光晕
#: 变暗，全帧可能没有任何 a>=175 的像素（195445 实测全帧 a 最大值 168、a>=175 的像素数 0），
#: 旧口径会让 halo 掩膜为空而直接返回 None。下调到 155 后该图被救回（bloom=83），正常
#: 亮度 5 图结果逐位不变。实测上限方向：halo 再往上到 157 仍是 bloom=57 刚好过
#: LASER_BLOOM_MIN=40，到 160 就重新漏检 195445，故 155 向上只有约 2 的余量，
#: 压误检不能靠上调本值。实测下限方向：把本值一路降到 120 并保持 LASER_DYE_A_MIN=155，
#: 六图仍然全对（190755 始终 None），也就是说挡住暗红布面的职责实际由染色过滤承担，
#: 单降本值不会立刻误检；但继续下调会把 redBloom 灌高（195445 在 halo=145 时 bloom
#: 已达 196），让红晕判据对更暗红物体失去分辨力，故不再往下留余量。
LASER_HALO_A_MIN: int = 155
#: halo 掩膜的 b 下限：与 core 同理排除蓝色系像素。
LASER_HALO_B_MIN: int = 100
#: core 连通域内必须存在的强染色 a 下限，即「核确实被激光染红」的证据。它挡的是
#: LASER_HALO_A_MIN 下调后新出现的暗红误检：把本值置 0（等价关闭）后 190755（红卫衣，
#: 画面内无激光）立刻误检到 (209.2,278.9)，195445 不受影响。
#: 上限方向由真斑自身的 a 峰值撑住：6 张实拍图 area>=8 的 core 连通域按 a 最大值排序，
#: 真斑侧为 185803:164 / 190645:170 / 190839:159 / 190854:166 / 195445:160，
#: 最低的是 190839 的 159，所以本值不能超过 159，否则正常亮度下的人脸近景真斑直接漏检
#: （实测 160 即漏 190839，165 再漏 185803 与 195445）。
#: 下限方向由暗红布面与红底白字撑住：190755 红卫衣 45 个 area>=8 连通域的 a 最大值只有
#: 152；红塑料袋压白字那张截图（636x387，画面内同样无激光）最高到 156，两者以 156 为界，
#: 所以本值必须大于 156。实测把本值降到 152 及以下，190755 误检到 (236.7,203.4)。
#: 实测全 90 帧截图样本集上的有效区间就是 157~159，取 157：它离下界（暗红布面加红底白字
#: 的 156）留 1 个单位的余量，离上界（190839 真斑的 159）留 2 个单位。之所以偏向留住上侧
#: 余量，是因为上侧失守的后果是正常亮度下真斑漏检，用户已明确裁定正常亮度下的追踪不得变差，
#: 而下侧失守只在非激光画面里多报一个点。
#: 与 LASER_CORE_MIN_AREA 存在耦合，改动前必须知道：更靠下的 153、154 两档之所以也还能让
#: 190755 保持未检出，并不是染色门在挡，而是 190755 那两个 a 最大值为 154、面积只有 5 和 3
#: 的连通域被 LASER_CORE_MIN_AREA=8 的面积门挡掉了。实测把面积下限降到 3 及以下，153 与 154
#: 立刻在 190755 误检到 (222.3,207.3)；本值取 157 后即使把面积下限降到 1，190755 仍为未检出。
#: 也就是说：下调 LASER_CORE_MIN_AREA 之前，必须先把本值抬到 155 以上，不能只动面积门。
#: 代价：完全无强染色的过曝核（合成验证：纯 a 约 138 的近白圆 + 强红外圈）本判据会拒，
#: 这是有意为之的取舍，真斑核 a 实测最低 159，仍越过本门。
LASER_DYE_A_MIN: int = 157
#: halo 掩膜是否做 3x3 开运算（erode -> dilate，用于剥离 1px 细红丝与零散红噪点）。
#: 实测 A/B（5 张实拍图 + 640x480 合成帧，同轮配对计时取每对差值）：开与不开的命中坐标
#: 逐个相同，选中的连通域与拒绝的连通域集合也相同，redBloom 只差开运算剥掉细丝的那部分
#: （实测差值 0~10）；而不开运算在 640x480 全管线上更快（配对差值中位 +0.077~0.086 ms，
#: 即开运算更慢；单独测 3x3 erode+dilate 约 0.05~0.11 ms，差额来自两次 cv2 调用的缓冲
#: 分配）。细红丝专项探针（1px 红丝框住近白小斑、2px 红丝、红色小字笔画）两版决策也都
#: 相同。未测到开运算能单独救回或单独挡掉的样本，故按「等价而更快」的裁定默认关闭；
#: 若现场出现细红丝密集、redBloom 被灌高的误检，把本开关置 True 即可回到开运算口径。
LASER_HALO_OPEN: bool = False
#: halo 开运算核边长（像素，3 或 5），仅在 LASER_HALO_OPEN 为真时生效。核越大细红丝
#: 去得越干净，真光晕也会一起被削薄（红晕分会下降）。
LASER_HALO_OPEN_KERNEL: int = 3

# ---- 红晕分（redBloom）判据 ----
#: 统计红晕时核心连通域外扩的半径（像素）：重点取核心紧邻的一圈强红。
#: 可调：光晕较宽（离核心远）就加大（如 8~10）；周边有红色物体贴近干扰就减小（如 4）。
LASER_BLOOM_RADIUS: int = 6
#: 红晕像素绝对下限：低于它且比例也不足即视为无光晕。可调：光晕弱的环境下调（如 20）；
#: 背景红色杂物多、误检增多上调（如 60）。
LASER_BLOOM_MIN: int = 40
#: 红晕像素 / 核心面积 的比例下限（与绝对下限取「或」：满足其一即保留），
#: 让大核心配大光晕、小核心配小光晕都能过。可调：误检多上调（如 4.0），漏检增多下调（如 2.0）。
LASER_BLOOM_RATIO_MIN: float = 3.0

# ---- core 连通域尺寸合理性 ----
#: 核心最小面积（像素）：低于它视为噪点。可调：光斑极小（远距离）漏检就下调（如 5）。
LASER_CORE_MIN_AREA: int = 8
#: 核心最大跨度（宽或高）占画面短边比例：细长红带/红边不是光斑，跨分辨率自适应。
#: 可调：高分辨率下光斑显得小时可上调（如 0.1）。
LASER_CORE_MAX_SPAN_RATIO: float = 0.06
#: 核心最大面积占画面积比例：超过视为背景大红域，跨分辨率自适应。
#: 可调：近距大光斑漏检就上调（如 0.02）。
LASER_CORE_MAX_AREA_RATIO: float = 0.01

# ---- 白顶帽（小亮峰）判据 ----
#: 白顶帽核边长（像素，奇数，矩形核）。本轮独立复测 k=5/7/9/11/13 五档，真斑侧
#: 核自身峰值都显著高于误检侧，间隔依次为 +27/+43/+33/+33/+30，没有「只有 k=7
#: 干净」这回事；取 7 是沿用已验收口径并保住 5 基线逐位不变。
LASER_TOPHAT_KERNEL: int = 7
#: 白顶帽绝对峰值下限（0..255 的 L 单位），按候选自身像素集取值。低于它说明候选
#: 不是「小而亮的孤立峰」，而是缓变的大面积亮面。本轮实测真斑 th7 为 68~132，
#: 真实误检为 23/25；更关键的是背景增益 0.20~1.30 全档真斑 th7 恒定不变，是唯一
#: 与背景亮度解耦的量。取 40 留出足够余量，同时压住真实误检。
LASER_TOPHAT_MIN: int = 40
#: 白顶帽门之后参与过门的候选上限。按 redBloom 降序扫描，一旦命中就返回，所以
#: 截断只影响「红晕更低且更不可能胜出」的尾部候选。实测真实帧 pending 最多 7，
#: 当前每候选仅一次顶帽，实测单次约 0.008 ms，取 100 则最坏约 0.8 ms，远低于 640x480 的 5.8 ms 开销上限，
#: 同时远高于真实帧峰值 7，不会截断真实候选。
LASER_CANDIDATE_CAP: int = 100

# ---- 纯白过曝核（与 core 同等的候选来源）阈值 ----
#: 「裁切纯白」的 L 下限：激光最亮处过曝后整块贴到 255，实测真斑中心 5x5 全是 255。
#: 可调：曝光稍欠的现场白核可能落在 240~250，漏检就下调（如 245）。
LASER_CLIP_L_MIN: int = 250
#: 「裁切纯白」的 a 容差：过曝到纯白的像素 a 回到中性 128，实测真斑中心 a 恰为 128。
#: 取正负 8 覆盖 126~134（实测该块 a 只有 128 一个值），再宽会把偏红的近白也算成纯白。
LASER_CLIP_A_TOL: int = 8
#: 「裁切纯白」的 b 下限：与 core 同理排除蓝色系纯白像素。
LASER_CLIP_B_MIN: int = 110
#: 纯白连通域成为候选所需的最小面积（像素），即确实是「白核加红环」的组合而不是噪点。
#: 它挡的是纯白窗框、白瓶、白字这类「一整块白」自成候选。实测真斑该团为 31 px，
#: 而同帧红白包装袋那块误检域为 0；红塑料袋压白字那张（193213）因此仍不产生候选。
#: 注意本门与 LASER_DYE_A_MIN 是串联的：纯白像素自带 a=128，够不到染色门，
#: 必须靠同一连通域内环带的强染色像素过门，两道门缺一不可。
#: 可调：远距小光斑白核只有几个像素就下调（如 2），纯白物体误检就上调（如 8）。
LASER_WHITE_CORE_MIN_COUNT: int = 4
#: 纯白连通域离 core 碎片多远仍算「被红环贴着」的桥接半径（像素）。实测 205406 的纯白
#: 核心与最近一块环带碎片相距 1~2 像素，取 2 即可覆盖。它不是形态学填洞，只用来给
#: 局部窗口划界：白核附近若有 core 碎片，才说明这是「白核加环」而非孤立的纯白物体。
#: 可调：环带被噪声撕得更散、白核离碎片更远时上调（如 3~4），代价是窗口变大、更慢。
LASER_WHITE_BRIDGE: int = 2

# ---- 交给 cv2.inRange 的通道区间（由上面各通道阈值拼成，勿单独手改）----
#: core 掩膜的 (L, a, b) 下界与上界。上界一律取通道最大值，等价于只判下限。
_CORE_LO = np.array([LASER_CORE_L_MIN, LASER_CORE_A_MIN, LASER_CORE_B_MIN], np.uint8)
_CORE_HI = np.array([255, 255, 255], np.uint8)
#: halo 掩膜的 (L, a, b) 区间：L 不设下限，只判 a 与 b 的下限。
_HALO_LO = np.array([0, LASER_HALO_A_MIN, LASER_HALO_B_MIN], np.uint8)
_HALO_HI = np.array([255, 255, 255], np.uint8)
#: 裁切纯白掩膜的 (L, a, b) 区间：L 有下限，a 是围绕中性 128 的闭区间，b 有下限。
_CLIP_LO = np.array([LASER_CLIP_L_MIN, 128 - LASER_CLIP_A_TOL, LASER_CLIP_B_MIN], np.uint8)
_CLIP_HI = np.array([255, 128 + LASER_CLIP_A_TOL, 255], np.uint8)


def detect_laser(bgr: np.ndarray) -> tuple[float, float, float] | None:
    """检测彩色图中唯一的红色激光点，返回 (u, v, redBloom)；无目标返回 None。

    Parameters
    ----------
    bgr:
        uint8 BGR 三通道 ndarray（HWC，OpenCV 原生顺序）。非 uint8 / 通道数不对 /
        空图返回 None（调用方按「未检测到」处理，不抛异常打断帧循环）。

    Returns
    -------
    tuple[float, float, float] | None
        (u, v, redBloom)：u/v 为核心连通域质心（原图像素坐标，float），
        redBloom 为核心外扩方框内的红晕像素数（float，供下游置信度或现场观察）；
        未检测到返回 None。

    流程：BGR -> cv2.COLOR_BGR2LAB 取 L/a/b 三通道 -> core 掩膜（近白且偏红且非蓝）
    -> halo 掩膜（强红，按 LASER_HALO_OPEN 可选开运算） -> 纯白裁切掩膜
    -> core 掩膜 8 连通域 + 纯白掩膜 8 连通域，两者一起作为候选来源
    -> 逐候选做尺寸、染色、红晕与白顶帽过滤 -> 取 redBloom 最大者 -> 质心定位。
    红晕统计在候选外扩方框内直接计数，染色过滤走一次全图标签取样而非逐域切片，
    白顶帽只在候选包围盒外扩核尺寸的小 ROI 上算，全分辨率不降采样。
    """
    img = np.asarray(bgr)
    if img.ndim != 3 or img.shape[2] != 3 or img.dtype != np.uint8:
        return None
    img_h, img_w = img.shape[:2]
    if img_h == 0 or img_w == 0:
        return None

    lab = cv2.cvtColor(img, cv2.COLOR_BGR2LAB)

    # 核心掩膜：近白且仍偏红且非蓝。刻意不做开运算，否则过曝核会被腐蚀掉。
    # 三个通道的区间比较交给 cv2.inRange 一次做完，实测比 numpy 链式比较快 3~4 倍
    # （640x480 上 min 0.706 -> 0.162 ms），且两版掩膜的像素集合逐个相同。
    core = cv2.inRange(lab, _CORE_LO, _CORE_HI)
    if not core.any():
        return None

    # 红晕掩膜：强红（b 下限排除蓝色系，避免饱和蓝 GUI 元素伪装成红晕）。
    halo = cv2.inRange(lab, _HALO_LO, _HALO_HI)
    if LASER_HALO_OPEN:
        kernel = np.ones((LASER_HALO_OPEN_KERNEL, LASER_HALO_OPEN_KERNEL), dtype=np.uint8)
        halo = cv2.dilate(cv2.erode(halo, kernel), kernel)
    if not halo.any():
        return None

    max_span = LASER_CORE_MAX_SPAN_RATIO * min(img_h, img_w)
    max_area = LASER_CORE_MAX_AREA_RATIO * img_h * img_w

    # 纯白掩膜只在确实存在近白像素的帧上才构造：绝大多数帧一次 L 比较即可短路，
    # 省掉全图 a/b 比较与一次 CCA。
    clipped = _clipped_white_mask(lab, l_channel_of(lab))

    return _pick_best(core, clipped, halo, lab, img_w, img_h, max_span, max_area)


def _clipped_white_mask(lab: np.ndarray, l_channel: np.ndarray) -> np.ndarray | None:
    """构造「裁切纯白」掩膜，返回 uint8 掩膜；纯白像素数不足时返回 None。

    先用一次 L 比较挡住绝大多数帧：L>=LASER_CLIP_L_MIN 的像素在没有过曝核的画面里
    本来就不存在，先判空再算 a/b，可以省掉一次全图 inRange。
    """
    if not (l_channel >= LASER_CLIP_L_MIN).any():
        return None
    clipped = cv2.inRange(lab, _CLIP_LO, _CLIP_HI)
    if cv2.countNonZero(clipped) < LASER_WHITE_CORE_MIN_COUNT:
        return None
    return clipped


def l_channel_of(lab: np.ndarray) -> np.ndarray:
    """取 LAB 的 L 通道视图（不复制）。单独成函数只为让调用处读起来清楚。"""
    return lab[:, :, 0]


def _tophat_peak(l_channel: np.ndarray, sel: np.ndarray,
                 bbox: tuple[int, int, int, int], kernel_size: int) -> int:
    """在候选包围盒外扩 kernel_size 的小 ROI 上算白顶帽，返回候选像素集内的峰值。

    sel 是包围盒内的局部布尔块（尺寸 height x width），本函数把它换算到 ROI 坐标后
    直接索引，不构造整幅尺寸的掩膜：实测 ROI 版与全图版在全部真实截图候选上峰值逐个
    相同（差异 0 处），单次开销从 0.340 ms 降到 0.018 ms（7x7）、从 0.674 ms 降到
    0.036 ms（31x31）。外扩量取核边长，保证 ROI 内任意候选像素的核窗口都被完整覆盖，
    不会因为裁剪边界而算出偏高的顶帽。
    """
    if not sel.any():
        return 0
    img_h, img_w = l_channel.shape
    left, top, width, height = bbox
    x0 = max(0, left - kernel_size)
    y0 = max(0, top - kernel_size)
    x1 = min(img_w, left + width + kernel_size)
    y1 = min(img_h, top + height + kernel_size)
    roi = l_channel[y0:y1, x0:x1]
    # 局部块在 ROI 内的偏移：包围盒原点相对 ROI 原点，裁剪到 0 以下时按 0 起算。
    sx0 = left - x0
    sy0 = top - y0
    sub = np.zeros(roi.shape, dtype=bool)
    sub[sy0:sy0 + height, sx0:sx0 + width] = sel
    if not sub.any():
        return 0
    kernel = cv2.getStructuringElement(cv2.MORPH_RECT, (kernel_size, kernel_size))
    tophat = cv2.morphologyEx(roi, cv2.MORPH_TOPHAT, kernel)
    return int(tophat[sub].max())


def _pick_best(core: np.ndarray, clipped: np.ndarray | None, halo: np.ndarray,
               lab: np.ndarray, img_w: int, img_h: int,
               max_span: float, max_area: float) -> tuple[float, float, float] | None:
    """在 core 与纯白两路候选上跑同一套过滤，返回 (u, v, redBloom) 或 None。

    两路候选地位相等，一起过：染色门 -> 面积门 -> 跨度门 -> 面积比门 -> 红晕门 ->
    白顶帽绝对峰值门，最后取 redBloom 最大者。纯白路额外要求
    纯白团外扩 LASER_WHITE_BRIDGE 内存在被激光染红的 core 像素，用来证它被红环贴着。
    过滤全部在选最优之前完成，避免「大红域被拒」被误判成整帧无目标。
    """
    l_channel = l_channel_of(lab)
    dyed_core = (lab[:, :, 1] >= LASER_DYE_A_MIN) & (core != 0)
    if not dyed_core.any():
        return None

    pending: list[dict] = []

    # 两路候选先只过「便宜的门」（面积、跨度、面积比、红晕），把合格者收集起来，
    # 再按 redBloom 降序逐个过白顶帽门。白顶帽是唯一按候选数线性增长的环节
    # （当前每候选仅一次 _tophat_peak，实测单次约 0.008 ms），而最终结果取 redBloom 最大者，
    # 所以从大到小扫、一旦命中就立刻返回；反过来先跑白顶帽再排序，会把 100 多个
    # 白噪团全部算一遍（实测 640x480 上 190645 有 106 个纯白连通域，这一项就是 5 ms 级）。
    n_labels, labels, stats, centroids = cv2.connectedComponentsWithStats(
        core, connectivity=8)
    if n_labels > 1:
        is_dyed = np.zeros(n_labels, dtype=bool)
        is_dyed[labels[dyed_core]] = True
        for label in range(1, n_labels):
            if not is_dyed[label]:
                continue
            cheap = _eval_cheap(stats, label, halo, img_w, img_h,
                                max_span, max_area, LASER_CORE_MIN_AREA)
            if cheap is not None:
                cheap["labels"] = labels
                cheap["label"] = label
                cheap["centroid"] = centroids[label]
                pending.append(cheap)

    # 纯白路：纯白像素自带 a=128 过不了染色门，故「被红环贴着」靠邻域里的 core 像素证。
    if clipped is not None:
        bridge = LASER_WHITE_BRIDGE
        n_white, w_labels, w_stats, w_centroids = cv2.connectedComponentsWithStats(
            clipped, connectivity=8)
        for label in range(1, n_white):
            area = int(w_stats[label, cv2.CC_STAT_AREA])
            if area < LASER_WHITE_CORE_MIN_COUNT:
                continue
            left = int(w_stats[label, cv2.CC_STAT_LEFT])
            top = int(w_stats[label, cv2.CC_STAT_TOP])
            width = int(w_stats[label, cv2.CC_STAT_WIDTH])
            height = int(w_stats[label, cv2.CC_STAT_HEIGHT])
            if max(width, height) > max_span or area > max_area:
                continue
            bx0 = max(0, left - bridge)
            by0 = max(0, top - bridge)
            bx1 = min(img_w, left + width + bridge)
            by1 = min(img_h, top + height + bridge)
            if not dyed_core[by0:by1, bx0:bx1].any():
                continue
            cheap = _eval_cheap(w_stats, label, halo, img_w, img_h,
                                max_span, max_area, LASER_WHITE_CORE_MIN_COUNT)
            if cheap is not None:
                cheap["labels"] = w_labels
                cheap["label"] = label
                cheap["centroid"] = w_centroids[label]
                pending.append(cheap)

    # 按 redBloom 降序过白顶帽门；红晕更大的候选先被确认，后面的可以提前退出。
    # 候选数无界时白顶帽成本线性放大，故只扫前 LASER_CANDIDATE_CAP 个候选；
    # 真实帧最多 7 个候选，上限 100 不会碰到任何实拍样本。
    pending.sort(key=lambda c: -c["bloom"])
    for cand in pending[:LASER_CANDIDATE_CAP]:
        left, top, width, height = cand["bbox"]
        sel = cand["labels"][top:top + height, left:left + width] == cand["label"]
        peak = _tophat_peak(l_channel, sel, cand["bbox"], LASER_TOPHAT_KERNEL)
        if peak < LASER_TOPHAT_MIN:
            continue
        return (float(cand["centroid"][0]), float(cand["centroid"][1]),
                float(cand["bloom"]))
    return None


def _eval_cheap(stats: np.ndarray, label: int, halo: np.ndarray,
                img_w: int, img_h: int, max_span: float, max_area: float,
                min_area: int) -> dict | None:
    """对单个连通域跑尺寸与红晕这些不涉及形态学的门，合格则返回候选描述字典。

    红晕像素数直接在候选外扩方框内 countNonZero，不建全图积分图：实测 640x480 上
    全图 integral 的 min 为 0.400 ms，而单个方框 countNonZero 只要 0.001 ms 量级，
    且两者在 200 组随机方框上的结果完全一致（不一致 0 组）。
    """
    area = int(stats[label, cv2.CC_STAT_AREA])
    if area < min_area:
        return None
    width = int(stats[label, cv2.CC_STAT_WIDTH])
    height = int(stats[label, cv2.CC_STAT_HEIGHT])
    if max(width, height) > max_span:
        return None
    if area > max_area:
        return None
    left = int(stats[label, cv2.CC_STAT_LEFT])
    top = int(stats[label, cv2.CC_STAT_TOP])
    x0 = max(0, left - LASER_BLOOM_RADIUS)
    y0 = max(0, top - LASER_BLOOM_RADIUS)
    x1 = min(img_w, left + width + LASER_BLOOM_RADIUS)
    y1 = min(img_h, top + height + LASER_BLOOM_RADIUS)
    box_sum = cv2.countNonZero(halo[y0:y1, x0:x1])
    red_bloom = box_sum - area
    if red_bloom < LASER_BLOOM_MIN and red_bloom / max(1, area) < LASER_BLOOM_RATIO_MIN:
        return None
    return {"bbox": (left, top, width, height), "bloom": red_bloom}
