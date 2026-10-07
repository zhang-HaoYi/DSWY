# My_lib 项目上下文

C++ 工具库，含 AI 网络、RHI 渲染、Audio 音频、CV 视觉、兼容层、UI 六大模块。

## 当前状态

| 维度 | 状态 |
|------|------|
| 最新版本 | 1.14.34 (2026-09-22)；R5/R6（CQGLW_TAA 配套）2026-09-28 合入；nn 线三修复 2026-10-05 合入；**「多图不学」定责链闭环 + denom_scope 阶段① 2026-10-06 合入（`f578f8bd`），apple A/B 实训进行中**；DAGTrainer 模型保存「两次保存」重构 + YOLOv8 demo 模型名与预设解耦 2026-10-07 |
| 活跃方向 | **「多图不学」定责与修复**：根因候选 P1=loss 归一「批内相对剥夺」（每样本私有分母 vs 官方批级共享分母）；修复 `denom_scope=sample\|batch`（缺省 sample 位级保旧，batch=两遍真实 assign 协议）已合入；**apple 短程 A/B 实训（batch vs sample）用户执行中**——B 臂 nGT≥5 IoU 抬升且单框不回退 ⇒ 根因坐实；**YOLOv8 TAA 还原 + CQGLW_TAA 分配器**（R1–R6 合入验收；分配器单次 assign 层经 15 例剂量测试排除多 GT 缺陷）；**灵枢 · AI 桌面助手示例**（1.14.33 起可运行）；GPU 常驻训练性能 R1–R6 空闲机验收达标 |
| 搁置示例 | `my-cloud`（功能未完善，待底层稳定后恢复） |
| 已知问题 | 见下文「已知问题」节（**测试退出阶段 0xC0000005 已取证定位=线程池×日志析构竞态**、日志两缺陷、GPU 多图大 batch 收敛震荡、DX12 compute shader 全零待回归验证、docker-helper 侧边栏、quickjs-ng 链接等） |

## 当前里程碑

| 阶段 | 状态 | 要点 |
|------|------|------|
| **DAGTrainer 模型保存「两次保存」重构 + YOLOv8 demo 模型名与预设解耦（2026-10-07，已编译验证）** | ✅ | **改动 1 · 模型保存重构**（`src/AI/neural_network/training/dag_trainer.cpp`）：删除训练循环内每 epoch 无条件导出（原 L1795-1806，保存次数随轮次重复），改两次保存语义（命名对齐 `src/ai_network/api/full_trainer.cpp` 既有约定）——`{model_name}_best.{ext}` 最优模型：基准 metric=该轮 val_loss（有验证结果时），否则回退训练 avg_loss（val_interval=0 或 val 评估失败/集为空时）；metric 创新低即用当前权重覆盖导出（不持有权重副本），受 `cfg.export_cfg.enabled` 门控；best 导出失败仅 `print(MES::_err)` 告警不中断训练（中断会使已完成 epoch 作废，后续更低 metric 轮次仍可覆盖出正确 best）。`{model_name}_final.{ext}` 最后模型：训练结束时导出一次（原 export_on_finish 导出点）。**改动 2 · demo 模型名与预设解耦**（`examples/yolov8_demo/train_yolov8.cpp`）：修「选网络预设顺带覆盖 `app_cfg.model_name`（用户自定义名被冲掉）+ start_training 预设匹配失败回退时改写 model_name」bug——model_name 独立决定 `res/models/<model_name>/` 目录与导出文件名，预设（MODEL_PRESETS）只决定网络结构；新增 `TrainAppConfig::selected_preset_name`，预设解析优先级 = 显式选择 > 按 model_name 匹配（旧行为兼容）> 默认预设回退，所有回退不改写 model_name |
| **「多图不学」定责链闭环 + denom_scope 批级共享分母（2026-10-05夜~10-06，提交 dd2c6699→f578f8bd 共 10 条）** | ✅（A/B 实训进行中） | **定责矩阵**（`test_yolov8_train_attrib_probe` `6e4f5982` DX12 100ep 全量跑 40 观测）：按每图 GT 数分层 nGT=1→IoU 0.764 / 2-4→0.222 / ≥5→0.048 全灭，框数有独立杀伤（大框多图也只 0.30-0.44）、小目标为混杂放大器（9+框中位 81px vs 单框 482px）⇒ **batch 出局**（batch16 单框照样 0.76+）；**分配器出局**（`test_assigner_multigt_dose` 15 例 `bd351eca`+`ea2d6a8d`：两臂 M_gt 剂量全平恒 11.05、30 轮轨迹无旋转饥饿、四类突变复审全红）；**loss 归一定罪候选 P1**（`test_yolov8_loss_multigt_dose` `6f23c9af`：每样本私有分母→同批 nGT=5 每锚弱 5×、cls_neg 图级∝1/nGT；官方源 jsDelivr 镜像核实为批级共享分母 target_scores_sum）；**阶段③**（`600f050c`）分析重标三档 D 全 FLAT+私有对照 7.0 反向金标；**阶段①**（`f578f8bd`）`denom_scope` 白名单 19 键缺省 sample 位级保旧（FNV/hex 铁证）、batch=两遍真实 assign+多槽缓存协议（硬约束：禁只读预跑）、质量门 9 项过+亲跑 11+37+4+34 绿；配套：批内 IO 警告=验证路径缺 Prologue 签名（非真凶，补 Prologue 待裁决）、`log_enable=false` 时 _war 不落盘、pos=13×nGT 为 topk=13 规格且日志仅末样本、官方 TAL 实况（topk 经 loss 传 10/CIoU align/小框候选下限 16） |
| **CQGLW_TAA + Yolov8Loss 全面针对性测试 + 三修复（2026-10-04~10-05，提交 f2f4ad29→b3ab3826）** | ✅ | **测试三件套**：`test_cqglw_taa_targeted` 49 例（六组金标，质量门 15+ 手算）+ `test_yolov8_loss_targeted` 37 例（梯度对拍/解析金标/setup 守卫/缓存生命周期/eval/异常计数/边界 + **指纹五字段灵敏度矩阵、batch>1 pred_slice 跨样本复用、真实 ndjson 双图、clamped 官方语义金标**专项，质量门 12 处手算）+ `test_yolov8_ciou_probe` 7 例（取证探针转正挂 CMake，回归基线断言）；**neg_cls_denom 三态键**（`954c691f`）修 negMax 卡门——缺省÷max(num_pos,1) 对称、0 回退÷na、>0 固定，白名单 18 键，用户实测 ÷na 训练质量不如新键；**serialize_config 配置回环 + read_float int**（`1c707f7a`）——白名单 18+3 键补齐，checkpoint 不再丢分母键；**③ clamped 前后向绑定**（`170c1e4d`）——官方 clamp-then-CE 语义，前向删 skip、反向删线性常数项，Adam m/√v 论证升 P1；**问题二 reg 梯度链四处系统性错误**（`488b745b`，质量门 8 处手算）——ltrb→cxcywh 符号、d_dec stride 乘除 256×、ciou_grad IoU 项三重缺陷、shape 项 2×系数+alpha 耦合项；「仅极端几何」被推翻（常规几何 1.49e-2 被旧容差掩盖）⇒ A 组容差逐臂重标（task_aligned 收紧至 7.5e-3）+ 探针 4 断言回归基线；**R3 全量回归**（`49a29abe`）18+4 套件 240 用例绿，修测试侧 12 项（GLEW 补链 12 目标、ensure_built_in_registered 3 处、e2e/config 对齐 n 预设、3 处基线归因更新）；**尾部间歇 AV 取证定位**（见已知问题） |
| **CV GPU 插帧质量补偿：warp 空洞标记 + 空洞填充 + 边缘感知混合 R16（2026-10-04，已提交）** | ✅ | **warp 软有效性标记**（motion_compensate_shader.h，GLSL+HLSL，恒开启）：双线性 4 邻域 clamp 前在图内计数 n，输出 alpha=n·255/4——遮挡/出界区软空洞标记（rgb 仍为 clamp 后插值，rgba8 通道语义扩展）；**空洞填充**：config 新增 `hole_filling`（默认 true）——frame_blend / frame_blend_occlusion 追加 push constant，混合权重乘采样有效性后归一化（单侧空洞自动由另一侧填充），双侧空洞（sum<1e-3）回退原样混合；顺带修复 occlusion 分支 vis 全零时 w 归一 NaN 隐患；**边缘感知软切换**：config 新增 `edge_aware_blend`（默认 true，仅遮挡 blend）——两补偿帧色差 `d=|c1−c2|/255` 经 smoothstep(0.10, 0.25) 得 conf，`color=mix(dominant, mixed, conf)`：平滑区归一混合、跨物体边缘区（色差大）偏向 vis 胜者避免混色。红线：两开关关闭时输出与改动前逐位一致（frame_blend 关闭分支不读 alpha、occlusion 关闭分支运算顺序回退旧序）；独立 blend_frames/motion_compensate API 传 false 行为不变；生效范围=合并插帧 GL/DX12。质量门 PASS（warp alpha 下游消费点全核、push constant 四方一致、红线逐 token 对照）；两测试目标 Release 编译 0 error |
| **CV GPU 光流链 FP16 化 + DX12 单算路径 GPU 内金字塔 R15（2026-10-04，已提交）** | ✅ | 减内存/带宽/同步三线：**RHI 层格式补齐**——`rhi` types/gl_utils/dx12_utils/dx12_texture_staging 新增 `r16g16_float` 映射（GL_RG16F/GL_RG/GL_HALF_FLOAT、DXGI_FORMAT_R16G16_FLOAT、format_bytes=4）；**流链路 rg32f→rg16f 全链切换**——着色器 14 处 GLSL 声明（refine 初值、upsample 2×/scale、median、consistency、blend_occlusion vis）+ gpu_backend.cpp 21 处 staging 格式；shader 内累加（SAD/中值/一致性 err）保持 FP32（半精度尾数 10bit 对 ±128px 位移误差 <0.01px）；R16G16_FLOAT UAV load 与原 rg32f 同属 TypedUAVLoadAdditionalFormats 门控，零新增回归面；**CPU 边界半精度转换**——bit 级 half↔float 工具（RNE，denormal/inf/NaN 全处理）+ 转换点配对（GL/DX12 上传 half ×5、读回 float ×2），合并插帧路径流全程 GPU 内零转换，公共 API 语义不变（CV_32FC2）；**DX12 单算路径层间 GPU 上采样**——compute_optical_flow_dx12_impl 重构四段结构（顶层 full-search → 逐层 upsample+refine 批 GPU 内流转 → L0 一次回读），消除 2×(levels−1) 次 CPU 回读+resize+上传；新槽位 44/48+l/52+l（16..63 空闲带），LRU 总键 55<64；GL 单算路径保持 CPU 上采样。质量门 1 个 P0（float→half denormal 分支移位数错，5e-6→NaN / 3e-5→-3167px 垃圾值污染 warp）→ 修复轮（shift=14−e + RNE 进位边界 + isContinuous 防御）→ 复审 PASS（独立重推公式 + round-trip 实测表）；两测试目标 Release 编译 0 error |
| **CV GPU 插帧减计算量 R14（2026-10-04，已提交）** | ✅ | DX12 合并插帧 + 全路径 shader 优化四线：①**SAD 早退**——optical_flow_shader.h 四份 shader（full-search/refine × GLSL/HLSL）`block_sad()` 增加 `sad_limit` 参数，累加中 `sad>=limit` 立即返回（返回值 ≥ 当前 min_sad，严格 `<` 比较下 argmin 逐位等价），主循环传当前 min_sad、亚像素拟合段传 1e10 不早退；②**block_size 参数化**——`interpolation_config.h` 新增 `block_size`（默认 8，clamp [4,16] 偶数），GL/DX12 单算与合并路径 6 处硬编码调用点全部下传；③**refine 静态像素跳过**——config 新增 `refine_static_skip`（默认 true），refine shader 追加 push constant（GLSL 1_9 / cbuffer 末位），\|init.x\|+\|init.y\|<0.25 时直接输出初值跳过 25 次块 SAD 与拟合；④**低分辨率反向流**——config 新增 `low_res_backward`（默认 true，仅 DX12 合并插帧 multi_level 生效），反向流只在金字塔最粗层 full-search，省掉反向链 (levels−1) 个 upsample 批 + (levels−1) 个 refine 批，新增 1 个反向整图 upsample 批（新槽位 164/165），apply_median 时反向整图流复用 median 算子，一致性/warp 反向分支输入随之切换；配套**倍率自适应 upsample 变体** `k_flow_upsample_scale_glsl/_hlsl`（采样 `s=(coord+0.5)·src/dst−0.5` 中心对齐双线性、幅值 ×(dst/src) 逐维缩放，levels≥3 时 4×/8× 正确；原 2× 算子逐位不变）+ 新 dispatcher `m_flow_upsample_scale_dispatcher`。质量门 1 个 P0（levels≥3 反向 upsample 复用 2× 算子坐标/幅值错倍）→ 修复轮（独立倍率算子）→ 复审 PASS；两测试目标 Release 编译 0 error |
| **CV GPU 插帧 levels==4 泛化 + vis 空间中值 R13（2026-10-02，未提交）** | ✅ | R12 修符号后慢动作已好，快速移动仍有边缘碎片化——两机制：①levels=3 全分辨率有效搜索 ±64px，快速位移撞上限；②遮挡带加宽时 vis 图逐像素跳变致 blend 权重碎片切换。**改动 1（levels==4 泛化）**：`generate_interpolated_frames_dx12_impl` 数组/循环/拒绝阈值泛化到 4 层——顶层 1/8 分辨率 full-search ±16 ⇒ 全分辨率有效 ±128px；单帧入口门控同步 ≤4；`make_pyramid_levels` 既有 clamp[1,4] 与小图降层保护（k_flow_min_level_dim=32）复用；demo `pyramid_levels` 3→4。**改动 2（vis 空间稳定）**：`flow_consistency_shader` 输出改单张 rg32f（x=vis_fwd/y=vis_bwd）；新增 ⑦¾ vis 中值批——复用 `flow_median` 着色器（rg32f 二维向量场语义泛化，x/y 分量独立 3×3 中值）对 vis 图做空间中值，消除遮挡边界逐像素权重碎片切换；blend occlusion 读中值后 vis（绑定 5→4）。批序列：基准 12 段（levels==4 occlusion=false）+ occlusion ⑦½⑦¾ 共 14；并存缓存键 38<64（槽位 160=vis 原始 / 161=vis 中值）。质量门 PASS（批数注释自洽、槽位无碰撞、vis 状态闭环 ✓）；编译 0 error |
| **CV GPU 插帧 warp 符号方向修复 R12（2026-10-02，未提交）** | ✅ | **P0 语义缺陷修复（根因级）**——R8~R11 各轮边缘伪影修复（中值滤波/相邻对/遮挡门控/亚像素）均为症状治疗，未触及病根：光流为前向流（GPU block_sad 与 CPU Farneback 均满足 flow(x)≈curr(x+f(x))），gather 反向重构正确采样点应为 s=x−t·F_fwd(x)；而 warp 原语（`motion_compensate_shader.h`，公共 API）实现为 `target=coord+flow·ratio`（加号），插帧调用点传正 ratio ⇒ warp(prev) 内容沿运动反向偏移 2t·d、warp(curr) 偏移 2(1−t)·d，t=0.5 时两副本相距 2d 且随 t 发散 → 面条/碎片化（静态区域 d=0 恒等不受影响，画面整体可用、仅运动内容出鬼影，长期未被发现）。修复：**调用点传负 ratio，公共原语语义不动**——GPU 侧 7 处（DX12 合并插帧 2 处 −t/−(1−t)、GL 单帧 1 处、levels==4 回退与其他后端路径 4 处）+ CPU 路径 `frame_interpolation.cpp` 2 处（DX12 单帧 API 转发合并 impl 自动修复）。质量门 PASS；CPU 流方向核实 `cv::calcOpticalFlowFarneback(prev, curr)` 为前向约定、取负正确（frame_interpolation.cpp:41-50）。教训（ADR 已登记）：前向流 + gather 重构采样点必须取负；新增/修改 warp 类调用须以「内容从哪帧的哪个坐标来」推符号，编译与静态区域均无法暴露此错误，只有运动内容可见 |
| **CV GPU 插帧 SAD 抛物线拟合亚像素光流 R11（2026-10-02，未提交）** | ✅ | 整数格点光流使双向 warp 边缘错位 ±0.5px、遮挡门控切换时运动边缘碎片化（R10b 后残余根因）→ `shaders/optical_flow_shader.h` 四个着色器（full-search/refine × GLSL/HLSL）：内联 SAD 重构为共享 `block_sad()`（语义逐位一致），argmin 后 x/y 两轴独立抛物线拟合——`denom=sad_m−2·sad0+sad_p`，`denom>k_sad_parabola_epsilon`（1e-3，着色器内部常量）时 `delta=clamp(0.5·(sad_m−sad_p)/denom,−0.5,0.5)`，否则 0；±1 邻域越界先 clamp 回搜索范围再算 SAD（边界退化为有界单侧外推，无 NaN）；输出流=(整数 argmin+delta)。配置 `interpolation_config.h` 新增 `flow_subpixel`（默认 true），经 push constant（GLSL 1_8 / HLSL cbuffer 末位 int）传入两着色器，关闭时跳过 4 次额外 SAD、行为与 R10 完全一致；调用点 6 处全部传 `config.flow_subpixel`（GL 单帧×2、DX12 单帧×2、DX12 合并×2），GL/DX12 行为一致；下游零改动（flow_upsample 双线性、flow_median 分数中值、R10 一致性软坡度对分数流天然兼容）。质量门 PASS（零问题）；`test_cv_camera_interpolation` 编译 0 error |
| **CV GPU 插帧遮挡感知混合 R10（2026-10-02，未提交；R10b 勘误同日）** | ✅ | DX12 合并多帧插帧（R7 `generate_interpolated_frames` 路径）新增遮挡感知混合，消除运动边缘拖尾伪影（面条）：新增 `shaders/flow_consistency_shader.h`（前后向流一致性检测——往返误差经软坡度线性衰减得可靠度 vis=clamp((k_vis_err_high−err)/(k_vis_err_high−k_vis_err_low),0,1)，k_vis_err_low=0.5/k_vis_err_high=2.0，单 dispatch 产出正反两张 r32_float 可见性图）+ `shaders/frame_blend_occlusion_shader.h`（5 绑定：双补偿帧 + 双 vis + 输出，不读光流场；权重 w1=(1−t)·vis1、w2=t·vis2 归一化，sum<1e-4 回退固定权重 (1−t,t)，vis 在 coord 直读）。**R10b 勘误（用户实测：边缘碎片化/果冻化）**：二值硬阈值（1.0 像素 0/1 跳变）→ 软坡度；vis 经 warp 目标点双线性间接采样 → coord 直读（间接采样边缘错位 1~2px 致门控与内容错配）；绑定 7→5。管线 ⑦½ 一致性批插在 median 批（R8）后、warp 批前（levels==3 合并路径同步 10→11 次），⑨ blend 批按 `occlusion_aware` 分支；新增 dispatcher `m_flow_consistency_dispatcher`/`m_blend_occlusion_dispatcher`。门控：`interpolation_config.h` 新增 `occlusion_aware`（默认 true）&& DX12 `m_dx12_uav_load_additional_formats`——关闭或设备不支持时与 R9 行为完全一致（零新增开销），GL 路径忽略该字段行为不变。质量门 1 P0（GLSL image 参数格式限定符，见 ADR）→ 修复轮 → 复审 PASS；`test_cv_camera_interpolation` 编译 0 error |
| **CV GPU 插帧合并提交 R5/R6 + demo 异步流水线（2026-10-02，未提交）** | ✅ | **R5 DX12 插帧合并提交**（实机测试插帧超采集间隔·果冻感）：`generate_interpolated_frame_dx12_impl` 合并提交——新增 `flow_upsample_shader.h`（GLSL+HLSL，rg32f 双线性×2 上采样初值流，层间不再回 CPU resize）→ RHI 批模式分组合并（正/反向光流无依赖合批、warp×2 合批）→ 同步 21→7 次（levels==2）；**质量门查出 P0 并修复**：批内多 pass 局部 view 同地址复用（堆 LIFO）× 描述符缓存指纹用 view 对象指针 ⇒ 反向 pass 错用正向 pass 描述符集（反向纹理永不写入、静默垃圾）→ 批内 view 创建即入 `view_keepalive` 保活至批尾（析构晚于 `end_batch_submit` 的 `submit_and_wait`，ADR 已登记）；中间纹理 8 个局部持有不走缓存（LRU 容量 8 不够）。**R6 levels==3 泛化 + demo 异步**：R5 后仍 ~10fps 主因 levels=2 顶层 320×240 全搜索 ±16 穷举 ≈540 亿次 SAD（算法量级）→ 合并实现泛化 levels==3（顶层 160×120，运算量降 30 倍；9 次同步：①上传→②full-search(L2正反)→③~⑥[upsample批+refine批]×2→⑦warp→⑧blend→⑨读回），levels≤2/1 回归不变；`test_cv_camera_interpolation` 异步显示流水线（工作线程条件变量等新帧→取最新帧对→锁外插帧→覆盖式发布不排队，主循环只显示最近完成结果不被插帧阻塞——果冻感直接解药；imshow 仅主线程，FPS 拆采集显示/插帧完成两个），demo 显式 `pyramid_levels=3`（库默认 2 不动） |
| **CV 实时相机 demo ×2 + gpu.h 死头修复（2026-10-02，未提交）** | ✅ | 新增两个交互式实时相机 demo（`tests/cv/`，需摄像头硬件）：`test_cv_camera_interpolation`（RgbCamera 采集 + `CV::gpu::interpolate_frames(prev, curr, 3)` 3x 插帧，双窗口对比原始帧/插帧，帧缓存无新帧跳过插帧，ESC 退出）与 `test_cv_camera_upscale`（`CV::gpu::upscale_by_ratio(frame, 2.0f)` 2x 超分，双窗口对比 + FPS 统计）；共同逻辑：启动时经 `tests/cv/camera_probe.h` 薄转发库内置 `CV::enumerate_cameras`（id 0~4，含读帧校验）探测可用相机，默认第一台、argv[1] 可指定，GPU 初始化失败自动 CPU 回退并提示；`tests/cv/CMakeLists.txt` 两目标补链 `GLEW::GLEW` + `OpenGL::GL`（gpu_backend.obj 符号需求，tests/ai 有先例）。**gpu.h 死头修复**（`include/CV/gpu/gpu.h`）：header-only 便捷入口此前从未被任何编译单元包含、API 迁移后陈旧失效——include 改指 `gpu_backend_decl.h`（原 header-only 死分支必 LNK2005）、`interpolate_fixed`→`interpolate`（已演化为 `result<vector<Mat>>` 重载）、`cas_sharpen` 转发恢复；两个 demo 目标编译作为可编译性验证（gpu.h inline 函数首次全部实例化）。**教训（ADR 已登记）**：公共头验证标准 = 至少一个 TU 真实 include 并编译——mylib_CV 不含 gpu.h，此前四轮质量门以其编译通过作验证形成结构性盲区 |
| **CV GPU 后端 4 轮强化（2026-10-02，未提交）** | ✅ | **R1 DX12 补全**：`compute_optical_flow`/`motion_compensate`/`blend_frames` 补齐 DX12 实现（公共脚手架 `Dx12ComputeFramework`，RAII 三段式提交：上传+UAV 过渡→dispatch→归位+读回），修两个继承缺陷（dispatch_global 非批模式自建命令缓冲立即执行、与上传混录同段则 GPU 上先 dispatch 后上传 ⇒ 读回垃圾；输入纹理 storage_image 按 UAV 绑定，上传后须保持 UAV 非 SRV）⇒ DX12 插帧链路首次可用。**R2 大图切分**：5 着色器 GLSL+HLSL 加 `tile_offset`/`tile_end`，整图常驻 + tile（保守 2048，按 `max_compute_work_group_count` 收紧）多次 dispatch，GL 补 `GL_MAX_TEXTURE_SIZE` 查询，超纹理上限（16384/GL 实测）硬拒绝回退 CPU；**修存量 P0**：GL `set_uniform_int` RHI 只写不读、命名 uniform 从未生效 ⇒ 全改 `push_constant_1_N`（float 位表示、全 int），GL/DX12 共用 `make_xxx_push_constants`。**R3 性能**：GL 四 impl 迁 RHI 纹理（`create_texture`/`upload_data`/`bind_storage_image`/`readback_pixels`，废弃手工 glGenTextures）；`gpu_texture_cache` 双 LRU（GL 纹理 + DX12 staging，各 8，键 `w\|h\|format\|slot`，GL 槽位=绑定点、DX12 槽位=绑定点<<1\|读回位）；DX12 command pool 成员复用（命令缓冲仍每次新建）；插帧 GL 批处理（warp×2 走 begin/end_batch_submit，同步 5→4；DX12 因批内 image UAV barrier 缺失保持逐级同步）；激活 `m_cas_dispatcher` ⇒ `GpuBackend::cas_sharpen`/`ComputeManager::cas_sharpen`/`gpu.h` 新入口（sharpness∈[0,2]、contrast∈[0,1] 夹取对齐 CPU，无 CPU 回退）。**R4 金字塔光流**：`interpolation::config::pyramid_levels`（默认 2，clamp[1,4]，最粗层 <32px 自动减层）+ `k_optical_flow_refine_glsl/hlsl`（初值=上层 flow CPU resize×2，±2 局部搜索 SAD 最小），顶层复用 full-search，levels==1 与旧版一致；DX12 `TypedUAVLoadAdditionalFormats` 不支持时自动回退 levels=1 并 `_war`（initialize 检测一次缓存） |
| **CV 着色器拆分 + 双目相机 StereoCamera（2026-10-01，提交 `61cdbae5`）** | ✅ | **着色器拆分**：`include/CV/gpu/compute_shaders.h`（原 470 行单文件）拆为 `gpu/shaders/` 每着色器一文件（lanczos_upscale/cas_sharpen/optical_flow/motion_compensate/frame_blend + stereo_depth，GLSL+HLSL 双变体，`k_` 前缀常量，`namespace CV::gpu::shaders`，AI 神经网络风格文档头）；原文件保留为门面（`gpu_backend_type` 枚举 + `get_xxx_shader` 转发）⇒ `gpu_backend.cpp` 零改动。**双目相机** `StereoCamera : public CV::CameraBase`（`camera/stereo_camera.h` + `src/CV/camera/stereo_camera.cpp` 已登记 CMake）：`stereo_layout{automatic,top_bottom,left_right,dual_device}`——automatic 按 2× 单目分辨率请求读回实际分辨率自动判定方向（先宽×2 后高×2），显式布局强制校验，dual_device 仅预留（`init_dual`）；采集循环拆分拼接帧为左右目（成对缓存单 mutex 无撕裂），`get_left_image`/`get_right_image`/`get_depth_image` 三取图接口；**自持深度线程**（条件变量唤醒，GL 上下文线程独占）：GPU 路径 RHI OpenGL compute（`shaders/stereo_depth_shader.h`，SAD 块匹配，tile 16×16+共享内存，block_size≤16、视差≤96，`push_constant_1_N` 全 int）→ GL 不可用/dispatch 失败自动回退 `cv::StereoSGBM`（失败日志仅首次）→ DX12 预留待实现；runtime 内存池（BufferPool+MemoryToken）承载中间缓冲，对外交付 cv::Mat 拷贝；`stereo_depth_params` 经 `set_depth_params` 动态调整（加锁快照，block_size<3 钳 3、偶数 +1）。质量：MSVC `cl /Zs /std:c++20` 通过，两轮质量门（第一轮 3 阻断已修复） |
| **CV 绘图子模块 `CV::plot` + `save_image` 落盘补全（2026-09-28）** | ✅ | `include/CV/plot/plot.h` + `src/CV/plot/plot.cpp`（已注册 `cv.h`）：纯面向过程 4 自由函数 `draw_line_chart` / `draw_confusion_matrix` / `draw_dataset_distribution` / `draw_charts`（variant 混合拼版，cols<=0 自动 `ceil(sqrt(n))` 网格）+ POD 配置；用户只传数据，自动推导轴范围（5% padding，min==max ±1）/nice 刻度 `{1,2,5}×10^n`（4~8 个）/10 色调色板/≥2 序列图例/点数≤50 画点/混淆矩阵蓝白渐变（>0.5 反白）/分布图计数 + 柱顶标数；错误走 `mylib::result<cv::Mat, cv_error>`，中文标签 `_war` + 序号降级（Hershey 无中文字体）；附带修复 `draw_text_rotated` ROI 越界（先与画布求交再平移切片）；**`CV::io::save_image` 补全**（原未实现占位）：`stb_image_write.h` v1.16，png/jpg(95)/bmp 按扩展名分发、BGR(A)→RGB(A)、自动建父目录。测试 `test_cv_plot` 19 用例全通过 |
| **TAA 还原 + CQGLW_TAA 两阶段分配器（2026-09-26，R1–R6 已合入，2026-09-28 验收）** | ✅ | R1 task_aligned 回纯官方（删 pred中心门控/min_iou/center_weight/top_boost/贪心兜底于 loss，保留 `t=soft×w` 等 w 钩子）；R2 新默认 cqglw_taa（阶段A 置信度Top-K + CIoU中心距门控 `w_geo=clamp(1−ρ²/gt_diag²)`、ρ 走 `core::ciou_center_dist2` 单源 → negMax EMA 降阈 → 阶段B align 双重依据 + q_ema 持续质量顶升）；R3 拆置信度泵（阶段A soft=iou）；R4 soft 分层 `soft_gamma=6.0`（均 t 0.879→0.328、EMA 门首开）+ 日志分割死锁修复；**R5 soft 线性下限（方案甲，`e491ed4b`）**：`soft=max(幂律, soft_floor×iou)`、`soft_floor` 默认 0.5——修 R4 分层压死可见锚致 100 轮好框消失（2026-09-28 验收 280 轮废框全灭、好框 0.91 稳）；**R6 `align_ema` 滑窗（λ=0.9，阶段B 选样键改 q_align）+ `falloff_boost` 负样本加权 `w=1+(k−1)×q_ema`（k=5.0，with_grad 梯度×w、÷na 全局分母与正样本链不动）**；**beta=2 预设定稿（B2b 归因实验转正：β 6→2 后 negMax 由停滞转持续下降 ⇒ 换人托底假说成立；B1 证伪「Σt → 负样本平衡点」模型）**。配置驱动：白名单 **13 键**、assigner_type 跨 setup 累积、优先级 assigner_params > TrainConfig optional > JSON > 默认。测试 **37/27/8**、hex 基线 `0x41B8CA1C` 不动 |
| **YOLOv8 TAA 中心距离权重 + top_boost（2026-09-24）** | ✅ | 已由 CQGLW_TAA 取代（2026-09-26 还原移除）；`center_weight_shader.h` 与 `exp_neg_clamp` 内核为**保留资产**（无生产调用者） |
| **R1–R6 · 传输同步/描述符/并窗/命令池 + 空闲机验收（1.14.34 续，2026-09-22）** | ✅ | R1 transfer_fence（`fence_wait` 3092→1276，↓58.7%）；R2 描述符池联动 keep；R3 关批窗 upload 并窗；R4 传输常驻命令池；R5 fence 分项 `sum≡总`；R8 7 段墙钟；R6 关批预下载（batch_split 仍 150）；**R7 未做**。**空闲机**（R9 9955HX / Radeon 610M / RTX 5090）：DX12 bs=1 **0.5s** / bs=16 **3.8s**（目标 1.5/4.5 达成）；GL 0.7/10s（bs=16 +0.7s 接近噪声待复测）。提交 `257fb47a`/`d0a78277`/`e5f0c258` |
| **GPU 常驻训练性能优化 P0–N3（2026-09-22）** | ✅ | C1 设备一致性 + C2 最小上下载；批内禁 IO 观测 `flush/dl/wu/up/term_mid` 全 0；`batch_split` 420→150、`fence_wait` 23732→3092、`uav_barrier` −68%、`multi_dl` 30→0；DX12 墙钟 3.1→2.1s / 6.6→5.1s（N1–N3 后未再进一步 ⇒ 剩余嫌疑转向 RHI 基层同步/命令提交模型，只读排查）。方案 `docs/compose/plans/2026-09-22-gpu-resident-training-perf-optimization.md` |
| **D5 已修：池化反向 gather 化 + DX12 门禁开闸（2026-09-22）** | ✅ | 四个反向着色器改 gather 式（每输入一线程、无原子；MaxPool first-max 与 CPU 逐位一致含 ties）；dispatch 改 `bc*in_h*in_w`、dx 改结构化视图；门禁 `pooling_gpu_backward_trusted_on_active_backend()` 改**恒真**。D5 根因（CAS 重试环 `out original` 误判 ⇒ 精确 2×）随原子路径移除。`test_gpu_pooling_backward` 24/24（DX12 重叠 MaxPool max_diff=0）；DX12 上 SPPF 反向不再被门禁拒绝 |
| **SPPF GPU 反向链序 + 设备下发 + DX12 TEMP-PROBE 清理（2026-09-22）** | ✅ | ① `backward_gpu_tensor` 子链 `{silu,bn,conv}` 倒走 ⇒ BN 收 `4*oc` 梯度报形状不匹配；改正序。② `forward_device` 补 `push_device(slice_op_/add_op_)`（漏下发则反向累加静默走 CPU）。③ 删 InfoQueue 全量 `|ERR|` 转储、调试层恢复仅 `_DEBUG`、buffer `InitialState`→`COMMON`。GPU 相关 22 项测试全绿 |
| **YOLOv8 负样本分类损失 + 梯度归一化（2026-09-22）** | ✅ | ① 撤销 plan1 P1——`cls_loss_on_negatives_` 默认恢复 `true`（官方全量 anchor 算 BCE；错误关闭 → 「雷霆大框」、真框消失）；② `num_pos` 循环前预统计（修流式计数放大靠前正样本梯度）。plan1 P2（bias_init=-4.595）保留 |
| **RHI GL 绑定镜像隐式路径脱节修复（P5，未发布）** | ✅ | `gl_texture` 构造函数与 `upload_data` 裸绑/裸解绑不经 `gl_bind_cached` ⇒ 镜像停留旧句柄 ⇒ 后继误判命中跳过 `glBindTexture`（静默错值）。修法：`gl_bind_key`/`gl_bind_state_set`/`erase_key`/`gl_current_texture_unit`；绑端 erase + 解绑端 set(0)（两端都做——之间有抛异常点）；只修单条目非全量失效（避免 UI 热路径退化）。**口径：属「潜伏」**（只证明机制可达，未找到生产链实际错值证据）；原记「8 处绕过路径」重测实为 1 处活跃 + 零生产调用者 + 结构安全，**不得写成「修了 8 处」**。探针 `test_gl_bind_state` 三态：未修 0/4 → 修后 4/4 → 反例恰好 4 红。残留：`gl_texture::bind(unit)` 自身不登记镜像（依赖调用点顺序）、镜像无 context epoch、`gl_descriptor_set.h` 反向缺口 |
| **池化反向全链路修复 + P3 修复轮（1.14.34，2026-09-18）** | ✅ | 本体（`29b00426`）：GLSL 反向核裸 `atomicAdd(float)` 编译失败改 CAS 循环；`forward_device` 补 `derive_out_hw()`（修 dispatch 0 组全零梯度 / AvgPool 除零）；GPU 前向后失效 CPU 反向缓存；新增两算子 `backward_gpu_tensor`。修复轮（`6510b342`）：MaxPool 反向补「驻留输出缓存同源」守卫（guard-only）；通用前向核零有效元素窗口对齐 CPU（NaN/`-FLT_MAX`→`0.0f`）；HLSL CAS 三参→四参；诚实性修正。残留：`gl_shader.h:369`/`dx12_shader.h:651` 编译失败抛异常、缓存失效单向、dx 分配硬编码 `LayoutKind::image`（未修） |
| **灵枢 · AI 桌面助手示例（1.14.33）** | ✅ | AI 后端服务接入（OpenAI/Anthropic/MiMo/LMStudio）+ 模型选择器 + 对话持久化（`chat_history.json` / `res/message/chat/`）+ API 配置持久化 + IME 中文输入 + Ctrl+V；后续修复：路径改 `file::get_executable_path()` 定位、**LLM 后端惰性构建**（仅发送且模型变化时重建）、发送异步化 + `send_mutex_` 串行化、下拉列表改 `scroll_list`；**流式输出**：`send_message_stream`（SSE `chat_stream`，`reasoning_budget>0` 开思考链，思考行灰字/正文正常，约 10fps 限频回投）+ 思考折叠 + 消息区滚动钉底。库级配套：`control::model` 裁剪矩形、`scene.on_wheel` 滚轮兜底、`SDL_HINT_IME_SHOW_UI`、`llm_http_client::set_default_header()`（修所有后端缺失 Authorization 头） |
| **大庚剑阵挂载手势识别（1.14.29）** | ✅ | ORB 关键点分布规则检索引擎（中位数过滤 → 粗网格聚类 → 指簇/散布/紧凑度三特征 → 规则表模糊打分 0.55 → 连续 5 帧提交 + 20 帧滞回）；手势表：握拳→SHIELD、摇滚→DAGENG、枪/剑指→DRAGON、张掌→LOTUS；手势激活优先于鼠标控制 |
| **AI Tool 模块（1.14.35）** | ✅ | `AI/tool/`：外部 Python 工具发现/环境准备/执行框架（扫描 `res/tools/` → 元信息 → 自动 venv + 依赖 → `ToolExecutor::execute()` 返回 JSON）。库级配套：`python/venv.hpp` 无状态多环境 API（旧全局单例 API 保留）、`comm::shell_w` 宽字符执行（修 PowerShell 引号嵌套 + 中文路径崩溃）、`python::uv()` 自动发现。`test_ai_tool_init` 3/3 + `test_ai_tool` 6/6 |
| **C2f GPU 前向+反向 + DAGTrainer 反向设备感知路径 + 静默回退可见化（1.14.24）** | ✅ | 新增 `_channel_slice`/`_elementwise_add` 两个配置驱动内部原语（不入 `subs_`）；`C2fOperator` 改 `CompositeOperator + gpu::GpuOperator` 多继承，GPU 驻留前向 + 反向（全链子算子委托，唯一 CPU 边界是参数梯度）；`DAGTrainer::backward_once` GPU 常驻反向路径 + **`TensorRouter` 单一权威**（`erase_cpu`：GPU 权威写回必须让 CPU 失效，否则残留旧值被 `get_as_cpu` 优先命中 ⇒ 静默丢梯度）；`gpu_path_telemetry` 按 (算子, 类别) 去重、首次 `_war` + 2 的幂次提示。**验收口径修订**：「CPU/DX12 loss 4 位小数完全相同」恰是 GPU 未有效参与的旁证，改用「dispatch 计数上升 + 端到端优于 CPU + loss 稳定下降」口径。GL dispatch 11190→20910（+87%），CPU 零回归 |
| **CV ORB 封装优化重构（1.14.23）** | ✅ | `OrbDetector` 复用实例类（cv::ORB + `gray_buf_`，逐帧零重建）；fast_threshold 20→10、score_type、uniform_grid 网格分桶；可选 CLAHE/LSD（默认关闭零开销）；`orb_match_flann`；日志去重；自由函数原签名向后兼容 |
| **WindowUI 原生控件扩充 + 事件链路修复（1.14.21）** | ✅ | 新增 `color_picker`（HSV）与 `image_popup`；修标题栏无条件吞左键 `mouse_button_up`（内容区按钮 `on_click` 失效根因）；label 默认背景改透明；canvas 默认不消费鼠标；标题栏符号线宽 2→3（GL 下 1~2px 图元半像素丢失，反模式 23）；大庚剑阵 HUD 原生控件化 + 摄像机扫描异步化 |
| **神经网络 DX12 批处理悬垂缓冲崩溃修复（1.14.20）** | ✅ | 根因：批处理录制把**裸 `buffer*`** 快照进延迟 lambda，而神经网络分支 GPU 缓冲直接创建（**不经任何缓冲池**）、由算子局部 `GpuTensor` 独占 ⇒ 算子返回后缓冲销毁，批尾 `uav_barrier` 的 `dynamic_cast` 打到悬垂内存 → `std::__non_rtti_object`（消息即 "Access violation - no RTTI data!"）。修复：`compute_shader.h` 新增 `bound_storage_buffer_owners_` 以 `shared_ptr` 保活至本批执行结束。可考量（未改）：`ensure_descriptor_set()` 在 `try` 外；NN 分支 DX12 未用 `dx12_buffer_pool`（与 GL "池化 + 延迟退役" 模型不对称——悬垂问题的结构性背景） |
| **显存监控 + GL 错误链路（1.14.19）** | ✅ | `query_vram()`（GPU 专属编译单元；GL NVX→DXGI 回退，DX12 挂起）；≥64MB 大缓冲分配 `_log` 落盘、失败 `_war` 告警水位；GL dispatch 错误转译经 `take_last_error()` 传播至 `result.error_message`；`yolo_first_layer_batch16_tile` 确认 batch=16 大图崩溃已修复 |
| **GPU 大图切分保护（1.14.18）** | ✅ | RHI `device_info` 新增 `max_compute_work_group_count[3]`/`max_storage_buffer_size`（GL 真实查询、DX12 保守默认）；`device_limits()`/`max_tile_elements()`（16M 兜底）；conv2d GEMM col 缓冲单 tile 复用 + dispatch 夹紧。目标：修 batch=16 大图 GL 0x1281 嫌疑 |
| **GPU 权重驻留缓存 + BN 零下载（1.14.17）** | ✅ | `Parameter` 版本号（`version()`/`touch()` 置脏）+ conv2d/dense `ensure_params_on_gpu()` 零重传；BN 训练态统计驻留 GPU（⚠️ 其「CPU 缓存惰性取回一次」旧口径当时实为一次性闩锁 ⇒ **1.14.31 已修**为「每轮前向失效 + 回退时惰性取回一次」）；修 Dense GPU backward 读空缓存；SPPF 整链 GPU 驻留前向（当时因 MaxPool 门禁仅认 `(2,2,0)` 实践上是死代码，**P4（`d33fa98b`）门禁放宽为恒真 + 非 2x2 走通用核后转活**） |
| **YOLOv8 GPU batch>1 训练诊断与修复（1.14.15）** | ✅ | 双层根因：① 反向 shader 录制未同步执行（梯度断链）；② DETECT head "scale 外层" vs "sample 外层" 布局冲突（样本错位）。修复 7 项：flush_batch_if_active、ReLU6→普通 ReLU（7 处）、conv2d backward 鲁棒性、NaN 防御（先 sanitize 再裁剪）、lr 缩放改用户配置、`per_sample_detect(batch_size)`。⚠️ 局限：多图大 batch 仍震荡（4 图样本方差大），与 CPU 收敛差距待全量 237 图验证；`conv2d_forward_dx.h:124/238` 与 `gl.h:248` 遗留 3 处过时 "ReLU6" 注释（时点 `86655b41` 实测仍成立） |
| **DX12 计算 buffer 原生化 + 有界暂存池（1.14.11）** | ✅ | `staging_buffer_type::device`（旧 `bidirectional` 白搭 2 倍系统内存 ⇒ 训练即 `READBACK E_OUTOFMEMORY`）；`dx12_transfer_staging_pool`（单角色、常驻映射、512 对齐分桶、软上限 256MB 驱逐）；修反向路径 3 处漏传 `backend_type_` 致 DX12 误拿 GLSL 报 X3000 |
| **RHI command_queue 抽象化 + DX12 三队列（RHI v1.4.0）** | ✅ | `command_queue` 抽象接口 + `submitter` 按 active backend 路由；DIRECT/COMPUTE/COPY 三硬件队列 + 独立 fence；传输走 COPY 队列两段式；**修 COPY 列表内 TRANSITION 屏障非法致 DEVICE_REMOVED**（test_copy_isolate 铁证） |
| **YOLOv8 GPU 路由完善（1.14.10）** | ✅ | DETECT 头权重 GPU 常驻缓存 + 特征图惰性读回 + CONCAT CPU 回退去重下载 |
| **GL 加速链优化（11 任务计划）** | ✅ | T13 真 GEMM（im2col+tile + 16M 分块调度器）；T14 Buffer 池（2 幂分桶 + 提交序号退役）；T15 Descriptor 池（绑定镜像缓存 + 指纹复用）；T16 命令批处理；P0 修批处理空批次 flush 丢 recorder 状态（SPPF dispatch 静默丢弃 → head 全零）。GL loss 22.30→7.30 |
| **AI 网络 32 字节内存对齐重构** | ✅ | `aligned_allocator`（MSVC/POSIX）+ 全面 `aligned_vector` 替换 + GEMM/im2col 运行时对齐检测回退 |
| **GL Forward GPU 常驻路径** | 🟡 | `forward_gpu_sequential`：CONV 走 GPU GEMM + CPU BN/Activation（避免 fused shader 跳过 bn→forward 导致 backward crash），非 CONV 层走 GPU dispatch；已修 6 个 crash 根因；性能问题：CPU 20.7s vs GL 33.4s（C2F 每个 conv 多一轮 download+CPU BN+upload）；GL loss 收敛差距 <3% |
| **RHI-GL AI 网络 Backward GPU 加速** | ✅ | `gpu_backward_dispatcher` 全 backward 操作 GPU 加速 + TDR 防护（16M 元素/块分块）；`gpu_backend`→`gpu_device_manager`；GL uniform 命名约束 `push_constant_1_N`（shader_registry.h 与 06 章文档记录） |
| **Runtime 内存池 + 线程池统一架构** | ✅ | 三层内存分配器 MemoryToken（预算控制/扩容/嵌套）→ MemoryAllocator → BufferPool/Arena/TypedPool；thread 接口向后兼容；20+ 测试 |
| **YOLOv8 线程架构重构 / Thread 线程池优化 / AI 模块关键 Bug 修复** | ✅ | 单调度器 + 算子内并行（forward_batch、backward_dag 三阶段）；核心线程状态位图 + 智能临时线程 + ASan 验证；bias Broadcasting 错误（`bias[i]` 非 `bias[j]`）+ col_buffer 预分配 |
| **DAG workspace 重构 + backward 全链路修复** | ✅ | prepare_fn 状态分离到 workspace；DETECT backward 计算 C2f 维度输入梯度 + workspace 重建 feature maps；bottleneck 残差梯度丢失、C2F merge 布局、route_gradient 梯度覆盖、submit_lightweight 并发竞争等修复 |
| **测试目录系统化重组** | ✅ | 117 个测试文件按模块分目录（`tests/ai`、`message`、`runtime`、`network`、`communication`、`parser`、`ui`、`rhi`、`cv`、`mycloud`、`core`、`misc`）；各模块独立 CMakeLists + `test_ai` 聚合目标 + 输出统一 `tests/release/<模块>/` |
| **统一错误处理** | ✅ | config / network/platform / ai_network / AI/client / communication 接入 `mylib::result<T, E>`，ADL 中文错误描述 |
| **其他早期里程碑** | ✅ | DX12 缓冲池落地（不照搬 GL 模型，按后端自身语义统一接口）；UI 统一控件树 + 终端 HTML 解析；ai-cli 前后端分离 + Training API；Network SSL/TLS；Docker IPC（Linux 完整、Windows 空桩）；JSON 本地化 + QuickJS-ng（71 项测试）；argparse 迁移（30 项）；debug::test 框架（51 个测试迁移）；GPU 后端全量测试（test_all_gpu 16 项双后端）；Window UI 审查修复 P0-P3 共 20+ 项；终端 UI 重构（代码量 -53%，Canvas 差异渲染）；Message Node 第三方库剥离（14 项）；RHI WebUI 后端重写（WebGL 2.0 命令翻译）；CV C++20 Concepts + 图像哈希子模块 |

## 架构决策记录（ADR 摘要）

- **[2026-10-07] DAGTrainer 模型保存固定为「两次保存」语义（`_best`/`_final`），每 epoch 无条件导出已删** → 原训练循环内每 epoch 无条件导出，保存次数随轮次重复。命名对齐 `src/ai_network/api/full_trainer.cpp` 既有约定：`{model_name}_best.{ext}` / `{model_name}_final.{ext}`。best 基准 metric = 该轮 val_loss（有验证结果时），否则回退训练 avg_loss（val_interval=0 或 val 评估失败/集为空时）；metric 创新低即用当前权重覆盖导出、不持有权重副本；受 `cfg.export_cfg.enabled` 门控。best 导出失败仅 `print(MES::_err)` 告警不中断训练——中断会使已完成 epoch 作废，且后续更低 metric 轮次仍可覆盖出正确 best。
- **[2026-10-07] YOLOv8 训练 demo 的模型名与网络预设解耦：预设只决定结构，model_name 只决定输出名** → 修复选预设（MODEL_PRESETS）顺带覆盖 `app_cfg.model_name`、且 `start_training` 预设匹配失败回退时也改写 model_name 的 bug。原则：`model_name` 是独立输出名称（决定 `res/models/<model_name>/` 目录与导出文件名），预设只决定网络结构；预设解析优先级 = 显式选择（`TrainAppConfig::selected_preset_name`）> 按 model_name 匹配（旧行为兼容）> 默认预设回退；**所有回退不得改写 model_name**。
- **[2026-10-07] 质量门经验：diff 中出现非本任务的改动时，先询问用户确认来源，不得擅自回滚** → 本轮收尾曾把用户并行编写的测试文件当作意外改动误删，靠回收站恢复。规则：审查/收尾环节发现不属于本任务 diff 的内容，一律先向用户确认来源，再决定保留或回滚。
- **[2026-10-06] 禁止一切「只读预跑收集 Σ」——唯一合法=两遍真实 assign（pass1 compute 写多槽收 Σ、pass2 gradient 消费槽）** → loss 批级分母需要跨样本 Σ 时，任何浅拷贝/只读预跑（assign_readonly、set_eval_mode 预演）都会让全批样本面对批前状态，**破坏 CQGLW 状态机（ema/last_neg_max_/q_ema 随 assign 顺序推进）的魔改语义**；约束：①每样本每步恰 1 次 assign（assign_invoke_count 差分断言钉死）；②两遍样本序严格一致；③多槽缓存生命周期=一批；④eval 恒 sample 口径。违者=分配器语义被破坏，测试必红（assign_state/R2a 探针在盯）。
- **[2026-10-06] loss 归一化对齐官方=「同一分母量跨批求和」，经 denom_scope 开关落地（缺省 sample 位级保旧）** → 官方 ultralytics `v8DetectionLoss` 用批级共享分母 `target_scores_sum`（cls/box/dfl 一个分母全批共用，cls 分子含全锚含负锚）——批内图与图每锚梯度强度相同；本仓原为每样本私有分母（box/cls÷该样本 wsum/num_pos）⇒ **批内相对剥夺**（同批 nGT=5 图每锚弱 5×，与 apple 剂量曲线 0.764/0.222/0.048 吻合）。设计取舍：①`denom_scope=sample|batch` 白名单 19 键，缺省 sample（FNV/hex 基线位级保旧，三键先例同款）；②batch 口径=同一分母量跨批求和（box/dfl÷Σwsum、动态 cls÷Σnum_pos），非动态键（÷na/固定值）语义不变；③官方质量口径 Σ(soft×w) 留后续校准选项（阶段③已验证同样平坦）；④官方源码对照必须在线取 GitHub 源（jsDelivr 镜像可用，raw 直连不通），「仓内纯官方版」不作对照金标。
- **[2026-10-05] 「移植自旧分支生产验证」不作金标——金标只能是官方源码或手算** → 问题二四处 reg 梯度链错误长期潜伏的结构性原因：`yolov8_loss.cpp:261` 旧注释声称移植代码经旧分支生产验证，实为同错带入；同类先例（pos_cls_denom、falloff、taa 单测反复踩坑）同源。约束：验收任何移植/重写的数学代码，须以官方源码（在线取回逐段对照）或独立手算为金标；「旧分支跑过」只作历史线索不作正确性证据。
- **[2026-10-05] 梯度对拍容差必须「紧容差诊断逐超限归因」标定，禁止用宽容差掩盖系统错；stop-grad 结构差与 FD 噪声须分离归因** → 问题二常规几何 box-only 分歧 1.49e-2 恰落在旧 A 组正锚容差 1.5e-2 带内被掩盖 5 周（A 组「匹配 1e-3 级」口径失真）。约束：①新容差先在 abs=1e-3 级紧档跑，逐超限元素按通道/分组归因（[FDIFF-OVER] 明细），无法解释的超限=残余 bug 不许放宽；②能用官方 stop-grad 语义解释的结构差才计入包络，按分臂实测上限 ×2；③隔离臂（box/cls/dfl 单开）是区分「FD 噪声/结构差/残余 bug」的关键手段——中差分噪声底由总 loss 的 float32 ulp 决定（f≈20 时 ~1.2e-3），隔离臂全闭合即解析链无 bug 的直接证据。
- **[2026-10-04] 尺寸变换类 GPU 算子必须倍率自适应，或严格门控倍率（禁止复用固定倍率算子做任意缩放）** → R14 低分辨率反向流上采样初版复用 flow_upsample 2× 专用算子：坐标 `(coord+0.5)·0.5−0.5` 与幅值 `×0.5` 均按 2× 硬编码，而 levels≥3 时反向整图批需要 4×/8× 上采样 ⇒ 坐标错采样（只取到源图左上角 1/4、1/8 区域）+ 幅值错倍（流矢量差 4/8 倍）——坐标错在图边缘才可见、幅值错破坏光流物理量纲，静态对拍不易暴露（质量门查获 P0，修复轮新增独立算子）。约束：新增任何「尺寸变换」算子（上采样/下采样/resize）时，采样坐标与幅值缩放要么按 `src/dst` 比例自适应，要么在调用点静态断言/运行时拒绝非设计倍率。
- **[2026-10-04] GLSL image 格式限定符与 RHI 绑定纹理格式必须全链一致；格式切换须四处同步（shader 声明 / RHI 格式映射 / DX12 staging / CPU 边界转换）** → R15 光流链 rg32f→rg16f 全链切换的完整清单：①着色器 14 处 GLSL `layout(rg16f)` 声明（refine 初值、upsample 2×/scale、median、consistency、blend_occlusion vis）；②RHI 层 4 文件格式映射（`include/rhi/types.h`、`opengl/gl_utils.h` GL 枚举、`directx12/dx12_utils.h` DXGI 枚举、`dx12_texture_staging.h` format_bytes）；③gpu_backend.cpp 21 处 staging 创建格式；④CPU 边界 half↔float 转换点配对（上传 ×5 / 读回 ×2，公共 API 保持 CV_32FC2）——任一处遗漏即「声明格式 ≠ 实际绑定格式」（GL 静默错值或 DX12 debug layer 报错）；shader 内累加（SAD/中值/一致性 err）须人工保持 FP32，半精度累加会放大量化误差。约束：后续格式切换以四处清单逐项核对，并在 GL/DX12 两后端各跑回归。
- **[2026-10-02] 前向流 + gather（读取式）重构 = 采样点必须取负（s=x−t·f(x)）；「加号 warp 原语 + 正 ratio」只适用于反向流** → R12 P0 根因修复：光流为前向流（GPU block_sad 与 CPU Farneback 均满足 flow(x)≈curr(x+f(x))），插帧的 gather 反向重构正确采样点为 s=x−t·F_fwd(x)，而公共 warp 原语（`motion_compensate_shader.h`）为加号（target=coord+flow·ratio），调用点传正 ratio ⇒ 内容沿运动反向偏移 2t·d / 2(1−t)·d（面条/碎片化）。修复取「调用点传负 ratio、公共原语语义不动」——原语另有非插帧调用者，改原语符号会破坏其语义契约。约束：**新增/修改 warp 类调用时必须以「内容从哪帧的哪个坐标来」推一遍符号**；编译与画面静态区域均无法暴露此错误（d=0 恒等），只有运动内容可见。
- **[2026-10-02] 遮挡混合的可靠度门控必须与 warp 实际所用流在同一像素坐标（coord）对齐，且可靠度须软坡度而非二值** → R10b 勘误（用户实测：运动边缘碎片化/果冻化）：①blend 权重若经 warp 目标点（s = coord ± flow·t）间接采样 vis，运动边缘处会错位 1~2px ⇒ 门控（可靠度）与混合内容错配 → 碎片化——warp 用的就是 coord 处的流，可靠度同样定义在 coord 处像素上，必须 coord 直读；②二值硬阈值（err<1.0 ? 1 : 0）的 vis 在边缘逐帧 0/1 跳变 → 权重抖动 → 果冻感——改为软坡度线性衰减 `vis=clamp((k_vis_err_high−err)/(k_vis_err_high−k_vis_err_low),0,1)`（low=0.5、high=2.0），<0.5 全可靠、>2.0 全不可靠、中间线性过渡。
- **[2026-10-02] GLSL image 函数参数不能带格式限定符（格式限定符仅合法于 layout() 内）；GL 后端急切编译全部着色器 ⇒ 新增着色器须同时验证 HLSL 编译与 GLSL 语法合法性** → R10 质量门查获 P0：着色器工具函数以「image 带格式限定符」风格书写形参，GLSL 语法非法；且 GL 后端 `create_pipelines` 急切编译全部着色器，单处 GLSL 语法错误会使 OpenGL 后端 `initialize` 整体失败（而非仅该着色器不可用）——DX12 路径正常会掩盖该问题。约束：新增 CV 着色器时 HLSL 侧编译验证与 GLSL 语法合法性检查缺一不可。
- **[2026-10-02] DX12 typed UAV load 仅保证 R32_*（单通道）与 R32G32B32A32_*；R10 可见性图选 r32_float 而非 rg8/rg32f** → 遮挡 vis 图是逐像素 [0,1] 可靠度（R10b 起为软坡度连续值而非二值），单通道 r32_float 足够——rg8/rg32f 依赖 `TypedUAVLoadAdditionalFormats` 非保证行为（老设备静默返 0）；门控复用 R4 引入的 `m_dx12_uav_load_additional_formats` 检测与 `occlusion_aware` 配置取与，不支持或关闭时一致性批/遮挡 blend 整体跳过，行为与 R9 完全一致。
- **[2026-10-02] `gpu_texture_cache` 槽位：`make_layer_slot` 的 kind 位段（4 位段 × 2 位）已满，新增独立可见性段 `make_vis_slot(dir)` = 160/161** → R10 可见性图入缓存若复用逐层段 kind 位（kind=4）会与 direction 位碰撞（4=100b 溢出 2 位段）⇒ kind 位段设计容量已满，新增独立段（正向 160 / 反向 161），levels==3 + N 帧最大并存键 32 < LRU 容量 64。后续新增缓存用途应先检查位段余量，不足则开辟新段而非挤占既有位。
- **[2026-10-02] DX12 插帧合并提交的批间同步依赖设计：批内无 image 依赖、批间 `end_batch_submit` 全同步** → RHI 批模式尚无批内 image 级 UAV barrier，合并提交（`generate_interpolated_frame_dx12_impl`）不硬开批内同纹理跨 dispatch 读写：只将**无 image 依赖**的 dispatch 分组合批（正/反向光流合批、warp×2 合批），有依赖的组间以批全同步为界 ⇒ levels==2 同步 21→7 次；R6 泛化 levels==3 后 9 次（上传→full-search(L2正反)→[upsample批+refine批]×2→warp→blend→读回）。
- **[2026-10-02] 批模式 view 保活约束（关键维护陷阱）** → 批内多 pass 的 texture view 若为局部对象，pass1 析构后 pass2 新建恰好同地址（`make_unique` 堆 LIFO），而 RHI 描述符缓存指纹用 view 对象指针 ⇒ pass2 错误复用 pass1 描述符集（反向纹理永不写入、静默垃圾）。约束：**批内多 pass view 创建即入 `view_keepalive` 容器保活至批尾**（`run_batch` 内，析构晚于 `end_batch_submit` 的 `submit_and_wait`）；同理插帧中间纹理 8 个局部持有不走 `gpu_texture_cache`（LRU 容量 8 不够，避免驱逐悬垂）。
- **[2026-10-02] 公共头变更的验证标准 = 「至少一个 TU 真实 include 并编译」** → gpu.h（header-only 便捷入口）在 API 迁移后陈旧失效却长期未暴露：宿主库目标（mylib_CV）的任何编译单元都不含 gpu.h，此前四轮质量门均以 mylib_CV 编译通过作为验证，形成结构性盲区（死头状态：include 陈旧路径、函数名过时、转发缺失均无人发现）。本轮修复（include 改指 gpu_backend_decl.h 防 header-only 分支 LNK2005、`interpolate_fixed`→`interpolate`、`cas_sharpen` 转发恢复）后，以两个实时相机 demo 目标作为首个真实 include gpu.h 的 TU 完成编译验证（gpu.h inline 函数首次全部实例化）——今后涉及公共头 API 变更，须保证至少一个测试/宿主目标真实 include 该头并纳入编译验证。
- **[2026-10-02] DX12 CV compute 采用三段式提交（上传+UAV 过渡 → dispatch → 归位+读回，段间提交等待）** → RHI `dispatch_global` 非批模式内部自建命令缓冲立即执行，若与上传/读回混录在同一外层 begin/end 内，GPU 上 dispatch 将先于上传执行（读回垃圾）⇒ 段间隔离时序窗口；附带修正输入纹理状态契约（storage_image 在 DX12 按 UAV 语义绑定，上传后保持 UAV 而非 SRV，否则 debug layer 状态不匹配）→ CV 侧收敛进公共脚手架 `Dx12ComputeFramework`，五个 impl 不再各写一遍提交时序。
- **[2026-10-02] CV GPU 参数传递统一 `push_constant_1_N` 约定（全 int，float 按 uint32 位表示）** → 旧 GL 路径 `set_uniform_int` 在 RHI 中只写不读、GLSL 命名 uniform 从未生效（参数实际全为默认值）⇒ 与 AI 模块既有约定对齐；GL/DX12 共用同一套 `make_xxx_push_constants` 构造（字段序与 HLSL cbuffer b0 严格一致），消除双份维护漂移。
- **[2026-10-02] 插帧批处理仅 GL 启用、DX12 保持逐级同步**（⚠️ R5 已部分取代：DX12 插帧链路经合并提交改走 RHI 批模式，批间全同步设计见本日新增首条 ADR） → GL 批处理（warp×2 录入 begin_batch/end_batch_submit）同步 5→4 次；DX12 批内 image 级 UAV barrier 缺失（同一纹理跨 dispatch 读写需屏障保序），强开有写竞争风险 ⇒ 待 RHI 补 image barrier 后再对齐。
- **[2026-10-02] 新增 `gpu_texture_cache`（GL 纹理 + DX12 staging 双 LRU，容量 8）** → 逐帧算子此前每次调用创建/销毁纹理与 staging，开销显著；键 `w|h|format|slot` 64 位编码，槽位区分同一次调用内并存的资源（GL=绑定点，光流 refine 另用 2/3；DX12=绑定点<<1|读回位），跨调用/跨算子同槽位复用安全（输出已读回、输入重新上传覆盖）；单线程使用不加锁（多线程须调用侧串行化）。
- **[2026-09-24] YOLOv8 中心距离权重设计为「损失侧调制」而非改 TAA 对齐度** → 保持官方 Task-Aligned 分配语义、可独立 A/B 开关 → 分配结果与官方对齐，权重经 `AssignerResult.target_weights` 传递（空 = 按 1.0），box/DFL 分母条件性变 `Σw`。
- **[2026-09-24] top_boost 最佳锚点开顶 + EMA 惯性门控** → soft×w 天花板使最佳正样本 target<1，negMax≈0 后 `÷na` BCE 成唯一剩余梯度把完美框拉向 t<1；边缘正样本低 target 与 `÷na` 均为有意设计不动 → 门开后仅每 GT 最佳 anchor 正类 target=1.0；EMA（α=0.9、阈值 0.5）防反弹振荡与「诈0」误开门。
- **[2026-09-26] CQGLW_TAA 两阶段设计** → 旧魔改 top_boost 顶废框/顶框飘逸，且「预测框中心∈GT」门控单独拦不住高置信负样本（87% 废框为 negMax≈0.87 曾正样本）→ 阶段A 置信度 Top-K + CIoU 中心距门控（ρ 单一事实源），negMax EMA 降阈后进阶段B align 选样 + q_ema 质量顶升 → 成为新默认分配器（三处切换）、白名单 13 键、task_aligned 恒 w≡1 但 loss 侧 w 消费钩子复用不删。
- **[2026-09-26] 阶段A soft 定为质量分层 `pow(iou/best, soft_gamma)×best`** → R3 的 `soft=iou` 总质量过高（塌陷需 300+ 轮）；R4 纯分层后 EMA 门首开，**但**把 conf 最佳锚的 t 压到 ≈0.304、100 轮好框消失 → R5 方案甲加线性下限 `soft=max(幂律, soft_floor×iou)`（默认 0.5），可见锚不破线而废锚仍被压住 → 塌陷速度与可见框保留需按轮次共同验收。

## 进行中

- **bitmap_manager 负载感知全线接入**：已完成——dag_scheduler 集成 bitmap、decide_subtask_count 全线启用（forward/backward/权重更新）；从"死代码"变为核心切片决策函数；滑动窗口平滑（`pending_intra_avg()` 5 次采样均值削减决策，恢复用瞬时值）；7 项测试通过
- **DAG workspace 重构 + backward 全链路修复**：已完成（见里程碑表）

## 待完成

### 高优先
- **混合架构完善（P1）**：补齐 Transformer 标准组件（LayerNorm / FFN / PE / Dropout），实现 Attention GPU 路径，提供混合管线配置示例与测试
- **R5 未完附带**：dag_trainer 每 100 epoch `_log` 副本缺失根因仍待查（README「测试基线·已知遗留」有登记）

### 中优先
- **多任务学习（P2）**：`NetworkConfig` 多 loss + 多 head + 任务权重，`DAGTrainer` 多梯度回传 + 辅助监督点。依赖 P1
- **MoE 架构（P3）**：Expert / Gating / Top-K 选择 / Load Balancing Loss。依赖 P2
- 剩余 GLSL 着色器 uniform 命名迁移（concat/dfl_decode/sort/batchnorm/layernorm forward shaders）（⚠️ 与 1.14.27 已修的 concat 静默错值缺陷是两回事）
- **建议补充 docs/灵枢-流式对话开发手册**：灵枢流式相关内容仅记录于 `examples/灵枢/README.md` 与 CHANGELOG，`docs/开发手册/` 下暂无灵枢专属手册

### 长期
- popup 多实例支持 / split_panel 完善

## 已知问题

### 未修
- **空 target 样本在 denom_scope=batch 两遍协议下的口径偏差（2026-10-06，中风险待补测）**：compute 侧空 target 早退（yolov8_loss.cpp:1447）不写槽不入 Σ、assign 落在 pass2——「每样本每步 1 次 assign」次数不变式仍成立，但该样本状态机推进时机与 Σ 口径有偏（max(0,1)=1 不入 Σ）；需补显式用例定义期望口径
- **验证路径批内 IO（forward_impl_ 缺 Prologue，待裁决未动代码）**：dag_trainer.cpp:1868 裸 `begin_batch`——输入图批内上传（4915200B）+ epoch 尾 optimizer.step 置版本致验证首访 ensure_params_on_gpu 批内重传（conv_1 448B）；**与 batch 大小无关的确定性签名（首次验证必现），非「多图不学」区分信号，不碰训练梯度**；修复方案（forward_impl_ 补 Prologue，~20 行）已给用户待裁决；另有 5 处批内 early-return 不关批（靠训练侧 Prologue 残留批防御吸收）
- **`log_enable=false` 时 `_war/_err/_inf` 只上控制台不落盘（2026-10-06 取证）**：print.cpp:805 `type==_log || get_log_enable()` 门——日志目录全部文件仅含 `|LOG|` 佐证；取证时警告类必须从控制台截获，控制台不落盘则丢失
- **测试退出阶段 0xC0000005 间歇 AV（2026-10-05 取证定位，修不修待裁决）**：e2e/inference/new_test 等多套件在**内容全绿之后**退出阶段间歇崩溃（干净跑低频、高负载 3/3 必现）。VEH 抓帧 + llvm-symbolizer 符号化 PDB 铁证：`thread_pool::worker_loop → print → LogFileManager::add_log → initialize → archive_all_logs_on_startup → archive_log_by_type → AV`——**程序尾部线程池 worker 未先于日志模块停止，主线程静态析构进行中 worker 仍调用 print，访问已析构的 LogFileManager**。取证 VEH 留存 `test_yolov8_e2e.cpp`（零运行时开销，AV 时打印异常码+帧地址）；候选修法：线程池析构先 join worker / LogFileManager 析构置 alive 标志丢弃晚到日志（属 runtime + message 库侧）
- **日志系统两缺陷（2026-09-28 登记）**：① `print.cpp add_log` 队列满 `pop()` 丢最旧行（万行/秒吞吐下一次性日志会丢；R4 修了「写失败不丢」但未修**溢出丢弃**）；② `LogFileManager::clean_old_archives` 把分段 `log_*.log` 当归档按 `max_archive_count` 删除（与归档名形态撞车）
- **DX12 compute shader 输出全零（待回归验证统一口径）**：CHANGELOG 2026-07-15 记录已修复（`dx12_device.h:466` 已改用 `readback_data()`），但 CONTEXT 原诊断（07-13）仍描述全零——三方文档状态冲突，需 `test_rhi_dx12` + `test_gpu_backward` 在 DX12 后端全量回归后统一口径
- **quickjs-ng 静态库链接**：vcpkg 包名是 `qjs`（非 `quickjs-ng`），Debug 库 `debug/lib/qjs.lib`；CMake 需显式 `target_link_libraries` + `target_link_directories` 且必须 PUBLIC 传递；`JS_NewClassID` 参数序 `(JSRuntime*, JSClassID*)`；`JS_NewCFunction` 回调 `this_val` 是全局对象，需 `JSClassDef.call` handler
- **JS 动画桥接待完善**：on_click 绑定未生效；QuickJS-ng 无内置 setTimeout/setInterval；container 坐标转换致 hit_test 偏移；set_style 动画未完全验证
- **docker-helper 侧边栏导航无响应**：事件监听正常注册但点击后页面切换失效；待查 CSS 层叠上下文 / flex 对 `display` 切换的干扰 / DOM 树异常；不影响后端 14 个 API 端点
- **YOLOv8 batch=16 训练 GL error 0x1281（GL_INVALID_VALUE）**：batch=1 正常，疑似大图/buffer 尺寸相关，排查点 `gl_command.h` 的 `dispatch()`
- **GPU 多图大 batch 收敛震荡（1.14.15 起）**：梯度断链已修，但多图大 batch loss 仍明显震荡，与 CPU 的绝对收敛差距需用全量 237 图验证（4 图样本方差大，任何方案都会震荡）。⚠️ 关联提示：梯度裁剪/权重衰减作用域在 1.14.26 同一窗口发生变化，勿把窗口前后数值差异全部归因于 GPU 链路
- **测试退出阶段 0xC0000409**：线程池/日志析构顺序问题（既有），确认无害

### 已修（保留结论与教训）
- ✅ **`Optimizer::add_parameters` 清空语义（1.14.24 发现 → 1.14.26 修，`3d451ede`）**：每次调用 `params_.clear()` 而 DAGTrainer 循环调用 ⇒ 只有拓扑序末位算子参数被更新（训练本身是坏的）。修为累加注册；未加 `reset_parameters()`（无调用方依赖 ⇒ YAGNI）。**验收教训**：原判据「loss 必须变化」零区分力（拓扑末位恰是带参 dense2），改用算子级断言 + 无参末端图旁证。**基线移动**：`test_gpu_training_e2e` `0.00450787 → 0.00451149`；三后端 benchmark 末轮 CPU 14.4215 / GL 13.8194 / DX12 15.1286（原三后端同值 14.2169）⇒ 旧数值与「三后端同值」旁证一并失效。副作用：`max_grad_norm`（全网范数裁剪）、`weight_decay`、Adam `st.t/m/v` 作用域扩到全部参数；⚠️「此前几乎不触发」属未验证推断
- ✅ **Concat 全 GPU 输入前向静默错值（1.14.24 发现 → 1.14.27 修，`382782b9` + 修复轮）**：写侧枚举错（布局 `[i][p][c_i][s]` vs CPU `[p][c][s]`，`prefix>1` 时后段从未写入）+ 读侧 `row*prefix+col`。**教训**：历史记的「应为 `row*suffix+col`」只在 `prefix==1` 时成立，照改只修一半；可复现证据只用 `first_mismatch` 与 `prefix==1` 的 `max_diff=105`（`prefix>1` 的 max_diff 是未初始化缓冲残留、不可复现）。**基线移动**：GL 13.8194→14.7069、DX12 15.1286→15.2509 ⇒ **GL 改前「更低」是静默错值下的假象，不是更优**
- ✅ **BatchNorm 训练态 GPU 前向不清 CPU 反向缓存（1.14.31 修，`64e79ad0`）**：「`cached_xhat_` 非空」早退判据退化为一次性闩锁 ⇒ 第 2 个 batch 起沿用上一 batch 统计量对本轮 dy 求导（静默陈旧梯度）。修法：两次 dispatch 都成功后清空四缓存（失败路径不清；只失效 CPU 缓存不动 GPU 驻留缓冲）。残留：`gpu_bwd_buffers_valid_` 只置真从无复位（镜像缺陷，可达性为推断）；无 DX12 机器上新用例真空跑 PASS 高估覆盖；窄场景由「静默错值」变为「形状校验失败 + 下游 `_war`+`continue` 静默丢整个反向」（行为迁移，日志判读须区分两者）
- ✅ **Concat 两扇「一致性」门（1.14.32 修，`4e4d0edd`）**：非拼接维度不一致 / 形状×元素数不一致 ⇒ 越界读且静默 success（GPU 比 CPU 宽松）。修法：`dim_sizes` 收集循环内守卫，一律 `cpu_fallback()`（与「非全 GPU」共用唯一出口）。⚠️ 属 **guard-only**（35 处 `set_shape()` 调用点自洽，未找到生产者，不得写成已证缺陷）。残留：**R-1 `cpu_fallback` 本体对 shape↔count 不一致是盲的**（补 0 返回零填充 success；修法建议校验 `host_data().size() == prod(shape)`，与 P1-R 同源宜合并评估）
- ✅ **SPPF GPU 覆盖口径演变（1.14.17 记录 → 1.14.24 更正为死代码 → P4（`d33fa98b`）推翻 ⇒ 转活 → 2026-09-22 链序修正 + D5 已修）**：最终口径——`backward_gpu_tensor` 已有实现且正序；门禁恒真；DX12 池化反向已可走 GPU

## 神经网络分支架构审查（2026-09-15）

> 审查范围：仅 `AI/neural_network/` 分支（旧 `AI/network/` 已停止维护）。结论：当前定位为**单任务 CNN DAG 训练框架**，MoE、多任务学习、完整混合架构均未开始建设。

### 当前架构状态

| 维度 | 完善度 | 说明 |
|------|--------|------|
| DAG 算子图构建 | 完善 | `DAGBuilder` + Kahn 拓扑排序 + 自动 `conv_bn_silu` 融合 pass |
| 算子注册表 + 工厂 | 完善 | 5 个注册表（Operator/Loss/Optimizer/Assigner/Dataset），插件化架构 |
| CompositeOperator 复合算子 | 完善 | 子链管理 + 递归参数收集，C2f/SPPF/ConvBnSiLU/DetectHead 均基于此 |
| GPU/CPU 混合数据流 | 完善 | `TensorRouter` 单一权威原则 + `ComputeOutput` 双通道 |
| GPU 常驻前向/反向 | 完善 | Conv2d/BN/SiLU/C2f/SPPF/Concat/ElementwiseAdd/ChannelSlice 均有 `backward_gpu_tensor`（SPPF 链序 2026-09-22 修为 silu→bn→conv；DX12 池化反向 D5 已修 ⇒ DX12 上 SPPF 反向可走 GPU） |
| 训练流水线 | 完善 | `DAGTrainer` build→run→evaluate 全链路 |
| 静默回退可见化 | 完善 | `gpu_path_telemetry` 按 (算子, 类别) 去重、对数级日志 |
| 布局抽象 + 适配器 | 骨架就位 | `LayoutKind::image`/`sequence` + `LayoutAdaptorOperator`（含 GPU shader） |
| Attention 算子 | CPU only | `AttentionOperator` 多头自注意力，无 GPU 实现 |

### 缺失项

| 架构类型 | 完善度 | 关键缺失 |
|----------|--------|----------|
| **MoE** | 0% | 无 Expert/Gating/Router/LoadBalancingLoss |
| **多任务学习** | 0% | `NetworkConfig` 只支持单 loss，无多梯度回传 |
| **混合架构（CNN+Transformer）** | ~25% | 缺 LayerNorm/FFN/PE/Dropout/Residual/TransformerBlock，Attention 无 GPU |

### 下一步路线图

优先级：混合架构(P1) > 多任务学习(P2) > MoE(P3)。P1 补齐 Transformer 组件 + Attention GPU；P2 多 loss/多 head/辅助监督（依赖 P1）；P3 专家路由 + 稀疏激活（依赖 P2）。

## AI 模块算力优化路线图

| 阶段 | 目标 | 关键技术 | 依赖 | 状态 |
|------|------|----------|------|------|
| 1. Im2Col + GEMM | 标准卷积计算流程 | im2col 矩阵展开 + GEMM | 无 | ✅ |
| 2. Data Packing + 线程池 | 矩阵分块 + 多核并行 | packing 缓存友好布局 + 工作窃取线程池 | 阶段 1 | 待启动 |
| 3. AVX2 微内核 | SIMD 加速 GEMM 核心 | AVX2 向量指令 + 寄存器分块 | 阶段 2 | 待启动 |
| 4. 算子融合 + 内存池 | 减少 launch 与分配开销 | Conv+BN+ReLU 融合 + arena allocator | 阶段 3 | 待启动 |
| 5. GPU Shader 优化 | DX12/OpenGL 计算着色器 | Tile-Based 卷积 / Winograd / Texture 采样 | 阶段 4 | 待启动 |

## 技术架构

```
音频: audio_manager → audio_factory → audio_backend_registry → audio_system
GPU:  compatible_gpu_manager → gpu_dispatch_helper → compute_shader_dispatcher → GPU后端
RHI WebUI: webui_context → webui_device → command_bridge → network::tcp_server
Window UI: 窗口适配器 → 核心抽象 → 控件体系 → 主题系统 → 动画引擎
终端 UI: terminal_ui_manager → canvas → primitives → control
Parser: text_stream → html_parser → dom_node → serializer
Parser JS: js_bridge → quickjs_ng_context → js_animation_bridge → animation_manager
ai-cli Training: HTTP请求 → training_task_manager → unified_trainer → AI::network::trainer → 模型训练
```

## 关键文件

| 模块 | 文件 |
|------|------|
| AI 客户端 | `include/AI/client/client.h`, `include/AI/client/llm_http_client.h` |
| AI 调度器 | `include/AI/network/core/scheduler.h`, `include/AI/network/core/bitmap_manager.h`, `include/AI/network/core/dag_scheduler.h` |
| GPU 兼容层 | `include/AI/network/Compatible/gpu_dispatch.h`, `compatible_gpu_backend.h` |
| GPU backward | `include/AI/network/gpu/compute_shaders.h` |
| CQGLW 分配器 | `include/AI/neural_network/training/cqglw_taa_assigner.h`, `src/AI/neural_network/training/cqglw_taa_assigner.cpp`；共享 ρ² `include/AI/neural_network/core/ciou_geometry.h` |
| YOLOv8 Loss | `include/AI/neural_network/loss/yolov8_loss.h`（头注释=算法规格）, `src/AI/neural_network/loss/yolov8_loss.cpp`（白名单 18 键 / serialize_config 回环 / clamped clamp-then-CE / reg 梯度链四处已修） |
| nn 针对性测试 | `tests/ai/neural_network/test_cqglw_taa_targeted.cpp`（49）, `test_yolov8_loss_targeted.cpp`（37，白名单 19 键计数已同步）, `test_yolov8_ciou_probe.cpp`（7，含退出 AV 取证 VEH）, **`test_assigner_multigt_dose.cpp`（15，分配器多 GT 剂量+四突变）**, **`test_yolov8_loss_multigt_dose.cpp`（11，loss 剂量+批臂真臂）**, **`test_yolov8_train_attrib_probe.cpp`（定责探针 DX12 100ep）**, `test_batch4_operator_targeted.cpp`（9）, `test_gpu_bn_batch_crosssample`（DX12 BN 定案）；回归清单见 R3 报告（18+4 套件 240 用例）+ 2026-10-06 亲跑 11+37+4+34 |
| RHI | `include/rhi/compute_shader.h`, `include/UI/Window/backend/glyph_atlas.h`, `include/UI/Window/core/text_metrics.h` |
| RHI 缓冲池 | `include/rhi/buffer_pool.h`（接口）、`include/rhi/opengl/gl_buffer_pool.h`（GL）、`include/rhi/directx12/dx12_staging_buffer.h`（DX12） |
| RHI WebUI | `include/rhi/webui/core/webui_context.h`, `webui_device.h`, `bridge/command_bridge.h`, `protocol/http_server.h` |
| 音频 | `include/audio/audio_factory.h`, `include/audio/sdl2/sdl2_audio.h` |
| Window UI | `include/UI/Window/core/animation.h`, `control/base.h`, `control/mixin/*.h`, `scene.h`, `control/model/console_output.h`, `control/model/tree_view.h` |
| 终端 UI | `include/UI/Terminal/terminal_ui.h`, `canvas.h`, `control/text_input.h` |
| CV 哈希 | `include/CV/hash/hash_types.h`, `hash_database.h` |
| CV ORB | `include/CV/algo/orb.h`, `src/CV/algo/orb.cpp` |
| CV 双目相机 | `include/CV/camera/stereo_camera.h`, `src/CV/camera/stereo_camera.cpp`；深度着色器 `include/CV/gpu/shaders/stereo_depth_shader.h`（其余 CV 着色器同目录按文件拆分，`compute_shaders.h` 为门面） |
| CV GPU 后端 | `include/CV/gpu/gpu_backend_decl.h`（编译库模式 API 面）、`include/CV/gpu/gpu.h`（便捷入口）、`src/CV/gpu/gpu_backend.cpp`（实现：`Dx12ComputeFramework` 三段式提交 / tile 切分 / `gpu_texture_cache` 双 LRU / 金字塔光流，均在实现单元内） |
| CV Concepts | `include/CV/concepts/image_concepts.h`, `cv_mat_adapter.h`, `gpu_image.h` |
| Message Node | `include/message/node/http_transport.h`, `src/message/node/http_transport.cpp`, `include/network/core/multicast_discovery.hpp` |
| Parser | `include/parser/parser_error.hpp`, `include/parser/core/text_stream.h`, `include/parser/html/dom_node.h`, `html_parser.h`, `js_bridge.h`, `serializer.h` |
| Parser JS | `include/parser/html/js_bridge.h`, `include/parser/html/quickjs_ng_context.h`, `include/UI/Window/html/js_animation_bridge.h` |
| 测试 | `tests/`（按模块分目录，156 处 `mylib_add_executable` 目标 2026-10-06 口径、含聚合目标，含 2 个交互式实时相机 demo）、`include/debug/test.hpp`, `include/debug/test/test_assertions.h` |
| Docker IPC | `include/communication/docker/docker_ipc.hpp`, `docker_error.hpp`, `detail/docker_transport.hpp`, `src/communication/docker/docker_ipc.cpp` |

## 开发环境

- **编译器**: MSVC 14.44 / GCC (MinGW64)
- **包管理**: vcpkg (`E:\Environment\c++\vcpkg`)
- **构建**: CMake 3.20+, C++20
- **规范**: 全中文注释、任务完成即提交、README/CHANGELOG 同步更新

## 相关文档

- [CHANGELOG](./CHANGELOG.md)
- [Window UI 审查报告](./docs/window_ui_code_review_2026-06-16.md)
- [Window UI 开发日志](./docs/window_ui_dev_log.md)
- [Sidebar 设计文档](./docs/sidebar_dock_design.md)
- [AI network](./include/AI/network/README.md) | [RHI](./include/rhi/README.md) | [Audio](./include/audio/README.md) | [Window UI](./include/UI/Window/README.md) | [Terminal UI](./include/UI/Terminal/README.md) | [Debug 测试框架](./docs/debug_dev_log.md)
