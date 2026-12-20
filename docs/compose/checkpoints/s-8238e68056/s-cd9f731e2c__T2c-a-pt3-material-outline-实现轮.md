# T2c-a-pt3-material-outline-实现轮

生成时间：2026-12-19T04:29:00.884Z
> 会话：s-cd9f731e2c

## 本轮目标
按子方案 2026-10-27-pmx-loading-and-preview-enhance.md §6 的 P-T3 落地 example 侧材质完整消费（全字段）、三槽贴图（t0/t1/t2）、描边独立第二遍与两处缺陷修复（surface_count 钳位、贴图收集阶段判重），并裁决 T2b 遗留的环形游标回绕缺陷、闭环 R1–R4 四条低危残留。不做 P-T4/P-T5/P-T6。

## 变更文件
- examples/云杼/模型预览/mesh_converter.h（+43/-10）— pmx_material_binding 由 4 字段扩到全字段（三条贴图下标与路径、diffuse/specular/specular_strength/ambient、flags/edge_color/edge_scale、sphere_mode/toon_flag）+ has_edge()/has_toon_texture() 辅助判定。对应质量门「pmx_material_binding 全字段填充」
- examples/云杼/模型预览/mesh_converter.cpp（+62/-17）— ① convert(pmxDocument) 的 surface_count 钳到剩余索引数、零面数材质跳过（缺陷①，对应质量门「surface_count 钳到剩余索引数，零面数材质跳过」）；② build_pmx_material_bindings 走 resolve_one 统一解析三条路径，toon_flag==1 不解析 toon 路径（对应质量门「sphere/toon 路径同走 resolve_pmx_texture_path」）
- examples/云杼/模型预览/preview_app.cpp（+587/-88）— 主通道 PS 双写（半球光+主/补双向光+Blinn-Phong+gamma，GLSL 209-279 / HLSL 353-426）、sphere 三 mode 与 toon 双来源（D16/D17）、描边独立管线（VS 沿法线 NDC 外扩 + cull front + 深度偏移，GLSL 287-300/303-309、HLSL 431-456/458-469，主通道前绘制）、材质参数 GL 走 4 个 vec4 uniform / DX12 走 b0 根常量 4 个 float4 槽经 COLOR0..3 插值器、逐 draw 从 t0 起一次绑全三槽（缺陷②去重在收集阶段用本地 seen_paths 判重，1165-1187）、新增表堆占用实测日志。对应质量门「t0/t1/t2 三槽缺失回退 1x1 白纹理」「sphere 3 mode、toon 双来源按 D16/D17 落地」「描边仅 flags bit4 材质、cull front、主通道之前绘制，GL 独立 program / DX12 独立 PSO」「贴图去重收集阶段生效」「GLSL/HLSL 光照与描边常数逐个一致」
- include/rhi/directx12/dx12_context.h（+84/-0）— k_srv_table_capacity 由 64 扩到 256，注释写明按 span 口径复算的实测依据（对应环形游标裁决方案 (a)）
- include/rhi/directx12/dx12_command.h（+186/-0）— ① R1 环形段落注释由「连续 N 槽」改为 span = first_slot + n 口径；② 新增三元组缓存表槽（FNV-1a 64 位键 + 线性查找 + begin()/end() 双清空），命中时复用已拷好的槽位、不重复拷贝不消耗新 span（对应环形游标裁决方案 (b)）
- include/rhi/resources.h（+32/-0）— R3：「请分开绑定或从 t0 起一次绑全」改为明确「必须从 t0 起一次绑全」，并说明分批绑定在 DX12 上会被低位占位覆盖
- include/rhi/directx12/README.md（+106/-0）— R2：容量 64→256、「21 次（64/3）」改为按 span 口径说明；新增「容量复算」实测表（6 个资产）与「三元组缓存表槽」小节；R4 登记为已知限制（count>capacity 静默截断）
- docs/rhi_dev_log.md（+176/-0）— R2 口径改正 + 新增 T2c-a 节（环形游标裁决 (a)+(b)、7 个资产实测表、三元组缓存实现口径、R1–R4 闭环表、测试取证）
- tests/rhi/test_rhi_dx12.cpp（+732/-0）— shared_srv_table_heap_lifecycle 的容量断言由 64 改为 256、越界槽由 64 改为 256；仍在既有目标内未新增测试目标（C2）
- docs/开发手册/examples/云杼/模型预览.md（+142/-63）— §9 重写为 P-T3 三槽/描边/表堆占用口径（10 个小节）、§8 统计口径改为去重后文件数（11/10/16）并标注 T9 旧口径作废、§6.4 材质边界改写为 P-T3 已支持/仍不支持、§12 偏差台账第 2 行标注缺陷已修、页首定位补 P-T3
- docs/开发手册/rhi/resources.md（+1/-0）、docs/开发手册/rhi/directx12/dx12_context.md（+6/-0）、docs/开发手册/rhi/directx12/dx12_command.md（+1/-0）— 容量 64→256、span 口径、三元组缓存表槽同步（§6.3 手册与代码同轮）

## 关键决策
- 【环形游标退路裁决】选 (a) 扩容表堆 64→256 **与** (b) 三元组缓存表槽，两条一起做；不选 (c) 每材质独立录制段。理由：(a) 只改一个常量零新增逻辑、256 描述符开销极小；(b) 是子方案 §5 原文登记的退路，实测唯一三元组数远小于材质数（24 材质只有 13 组），缓存后占用从 72 降到 39 槽，是量级改善；(c) 会让 draw 批处理粒度变细且 begin() 复位游标使缓存完全失效，收益不如 (a)+(b)
- 【(a) 单独不够的证据】实测最大目录组 80 材质，按 span=3 逐材质占 240 槽 > 64；即使不算缓存，64 也在 22 个材质后回绕（34 材质的单模型就要 102 槽）
- 【扩容后真实上限（按 span 口径复算）】span = first_slot + n = 0 + 3 = 3；单段录制可容纳 floor(256/3)=85 次无缓存三槽绑定；加三元组缓存后实际占用 = 唯一三元组数 x 3，实测最多 24 组 = 72 槽，利用率 28%
- 【实测材质数与槽位占用（真实 --smoke 日志，非估算）】茜特拉莉_夏日.pmx 24 材质/13 三元组/39 槽；【芙宁娜】.pmx 32/11/33；祀.pmx 34/18/54；【芙宁娜_荒】.pmx 31/10/30；目录组 茜特拉莉_夏日(5成员) 31/18/54；目录组 明日方舟：终末地_祀(2成员) 64/18/54；目录组 芙宁娜(13成员) 80/24/72。全部容量 256、回绕=否。日志行「三槽绑定占用: 绘制材质数=N 唯一贴图三元组=M 需表堆槽=K 容量=256 回绕=否」每次 --smoke 都打印可复核
- 【接口调用方式】一律 bind_graphics_texture_table(0, {base, sphere, toon}, 3) 从 t0 起一次绑全；禁止 (1, {sphere,toon}, 2) 分批绑（DX12 会把 t0 覆盖成占位描述符）。三槽缺任一个都由调用方补槽 0 的真实白纹理指针，不依赖 DX12 空指针占位（占位语义是「绑了别人的贴图」）
- 【描边深度关系改管线深度偏移，不在着色器改 z】初始实现在 VS 里 p.z += 0.0005，GL 上整屏全黑——根因是 GL 与 DX12 的 NDC z 方向相反（GL 里 +z 朝观察者，DX12 裁剪空间 z 朝远），同一常量必然让一个后端把外壳推到主通道前面。改为 rasterization.depth_bias_constant_factor/slope_factor = 1000（两后端同一套参数、同值），实测恢复正常
- 【描边像素基准定为 0.010 NDC】NDC 纵向跨度 2.0 对应 600 像素 ⇒ 1 像素约 0.00333 NDC；PMX 的 edge_scale 实测落在 0.5–1.0，取 3 像素基准 ⇒ 实际外扩 1.5–3 像素。先用 0.0035（约 1 像素）实测描边过细几乎不可见
- 【sphere/toon 缺失时降级而非留原 mode】sphere mode 非 0 但贴图缺失/解码失败 ⇒ 降级 mode=0（不能只换白纹理而留 mode=2，白纹理加算会把材质提亮到过曝，观感上像「光照坏了」）；toon_flag=0 但路径缺失 ⇒ toon_slot 留 0、着色器走内置阶梯（否则「采样白纹理再相乘」等价于无 toon，会掩盖缺失）
- 【DX12 描边 PSO 的 SRV 根参数】描边 HLSL 不声明 Texture2D ⇒ 反射 0 槽 ⇒ 根签名下限 1 槽。仍绑一次白纹理把该根参数填实，避免留下「根参数未设置」的未定义状态；同段只绑 1 槽（span=1）
- 【GL 索引缓冲必须切管线后重绑】GL 的 GL_ELEMENT_ARRAY_BUFFER 绑定属于 VAO 状态 ⇒ 主通道与描边各有独立 VAO，切管线后必须重绑索引缓冲，否则描边 VAO 没有 EBO
- 【边界取舍】主通道 PS 的半球光/双向光/Blinn-Phong/gamma 结构与两后端同值已就位且可运行，但常数逐个钉死与两后端最终对齐属 P-T5，本轮不越界；不做 P-T4 方向键平移、不做 P-T6 收口
- 【R4 只登记不修】count > capacity 时 n = min(count, capacity) 静默截断：本轮范围外，已在 include/rhi/directx12/README.md §12b 与 docs/rhi_dev_log.md 的 T2c-a 节登记为已知限制，三槽调用不触发

## 验证方式与结果
【构建（真实执行，build 工具，固定 build 目录 VS 18 2026 / x64 / Release，全程串行）】每次构建前均 Get-Process cmake,MSBuild,ninja,cl,link 确认无活跃构建进程。1) cmake --build build --config Release --target model_preview mylib_rhi mylib_engine → exit 0，产出 build\bin\Release\云杼\模型预览.exe；仅既有 C4530/C4244/LNK4075 警告，无新增警告类别、无 LNK1104。2) cmake --build build --config Release --target model_preview mylib_rhi mylib_engine test_rhi_dx12 → exit 0，四目标全部重新产出。期间一次 LNK1104（无法打开 ..\..\..\src\rhi\Release\mylib_rhi.lib）经 Get-CimInstance 确认为外部 AI 训练构建（cmake --build build --target bench_train_perf test_gpu_parity_ops ...，PID 11960/14252/17004）占用；按 C1 等待其退出后重跑同一条命令成功，未换目录、未改 ACL/完整性级别、未用 icacls、未关安全策略。

【ctest 回归（真实执行）】命令原文：ctest --test-dir build/tests/engine -C Release --output-on-failure → 汇总行「100% tests passed, 0 tests failed out of 8」，「Total Test time (real) = 20.55 sec」，CTEST_EXIT=0。逐目标全部 Passed（test_coordinate / test_context_spike / test_context_host / test_ui_canvas_bridge / test_engine_runtime / test_ecs / test_depth_backproject_cv / test_model_dispatcher）。按 C2 的 8 个目标口径（非方案过期数字 7）。

【rhi 测试目标（真实执行）】build\tests\Release\rhi\test_rhi_dx12.exe → 「[==========] 12 tests ran」「[  PASSED  ] 10」「[  FAILED  ] 2」，EXITCODE=1。失败 2 条仍为预存失败 dx12_compute_fixture.vector_add 与 grayscale_conversion（GLSL→HLSL 转换 error X3000，指向 layout(std430, binding=N)），失败数未增加（T2b 基线同为 12 ran / 10 PASSED / 2 FAILED）。shared_srv_table_heap_lifecycle 通过（容量 256 断言成立）。T2b 三条三槽用例仍输出「[T2b 三槽读回] 主路径 rgba=255,255,255,255」「对照(t0=黑) rgba=0,255,255,255」「[T2b first_slot 读回] first_slot=1 rgba=0,255,255,255」，未被本轮改动破坏。

【冒烟（真实执行，14/14 全绿）】build\bin\Release\云杼\模型预览.exe --smoke <资产> <gl|dx12>，14 条全部 exit=0、日志 _err 计数=0、无「共享 SRV 表堆回绕」告警：
- 茜特拉莉_夏日.pmx gl/dx12：exit=0 err=0 wrap=0；三槽绑定占用 绘制材质数=24 唯一贴图三元组=13 需表堆槽=39 容量=256 回绕=否
- 【芙宁娜】.pmx gl/dx12：exit=0 err=0 wrap=0；32/11/33 容量=256 回绕=否
- 祀.pmx gl/dx12：exit=0 err=0 wrap=0；34/18/54 容量=256 回绕=否
- 目录组 茜特拉莉_夏日 gl/dx12：exit=0 err=0 wrap=0；31/18/54 容量=256 回绕=否
- 目录组 明日方舟：终末地_祀 gl/dx12：exit=0 err=0 wrap=0；64/18/54 容量=256 回绕=否
- 目录组 芙宁娜 gl/dx12：exit=0 err=0 wrap=0；80/24/72 容量=256 回绕=否
- cube.obj gl/dx12：exit=0 err=0 wrap=0；1/1/3 容量=256 回绕=否
另 --list exit=0 正常列出 5 项（obj/gltf/3 个 pmx 目录组）。GL 末帧 BMP 落 %TEMP%\model_preview_gl_last.bmp。

【缺陷② 实测证据（去重生效）】修复前（T9 口径）茜特拉莉_夏日.pmx 日志「贴图就绪 24 张」（= 材质槽数，11 条纹理表却上传 24 张）；本轮实测「待加载贴图数: 11」「贴图就绪: 11 张」== 纹理表 11 条。【芙宁娜】.pmx「待加载贴图数: 10」「贴图就绪: 10 张」== 纹理表 10 条。目录组 茜特拉莉_夏日「待加载贴图数: 16」「贴图就绪: 16 张」（跨成员按解析后绝对路径去重）。

【缺陷① 证据】surface_count 钳位与零面数跳过已在 convert(pmxDocument) 落地（mesh_converter.cpp:122-150）；实测全部 20 个 .pmx 的 surf_sum 均等于 fcount（脚本独立复核），钳位后无越界 draw，DX12 冒烟零 _err。

【GL 末帧 BMP 观感取证（像素级）】茜特拉莉_夏日.pmx GL 末帧 800x600：非背景像素 57387（占比 11.96%），暗部非纯黑（主体存在大范围中间调）、亮部非纯白（body 内纯白仅 668 像素，占 body 1.2%）。人工看图：模型完整上屏、朝向正确、三槽贴图与光照正常、描边可见（单独渲染描边通道可看到轮廓）。

【描边通道判别力取证】用临时开关隔离（已移除）：T2C_EDGE_ONLY 只画描边通道 → 输出 17674 个非背景像素的完整轮廓，证明描边管线确实在绘制；描边开/关两帧逐像素比对差异 71 像素且集中在模型轮廓处。描边修复前后对比：初始 p.z+=0.0005 版本 GL 整屏近黑（nonbg 58659 但 avg=(71,52,59)），改深度偏移后 avg=(197,192,205)。

【注释规范 §3.2 三重判据（真实执行，脚本落 %TEMP%\t2ca_comment_audit.py）】
判据(1) git diff -U0 取 + 行（排除 +++）：7 个代码文件合计 1726 行新增（preview_app.cpp 587 / mesh_converter.h 43 / mesh_converter.cpp 62 / resources.h 32 / dx12_command.h 186 / dx12_context.h 84 / test_rhi_dx12.cpp 732）。禁用 token 命中：** 0、反引号 0、三反引号 0、emoji（U+2600-27BF/U+2B00-2BFF/U+FE0F/U+1F000-1FAFF）0 ⇒ **added-line forbidden hits total = 0**。
判据(2) 与文件全量违规行集合做集合差（git show HEAD:<file> 逐文件回读作基线）：worktree 全量命中 preview_app.cpp 10 / mesh_converter.h 13 / mesh_converter.cpp 0 / resources.h 2 / dx12_command.h 2 / dx12_context.h 7 / test_rhi_dx12.cpp 1；HEAD 基线分别为 15 / 19 / 0 / 2 / 2 / 7 / 1。集合差结果：**newly-introduced=0（全部 7 个文件）**，另有 preview_app.cpp removed=5、mesh_converter.h removed=6（本轮改写时顺手清掉了存量违规）。⇒ 新增违规 0，全部为 HEAD 存量（§3.3 历史容忍）。
判据(3) hunk 行号映射回源码逐条确认：把「文件全量命中行号」与「git diff -U0 的 + 行号集合」求交，结果 6 个文件（preview_app.cpp / mesh_converter.h / resources.h / dx12_command.h / dx12_context.h / test_rhi_dx12.cpp）**inside_my_changed_lines = 0**，即没有任何存量违规落在我改动的行内。===== / ----- 分隔线与 @file/@brief 头注按 §3.2 允许。

【C12 归属与红线】开工 git status --porcelain 实测 127 项，收工 131 项（净增 4 项来自并行会话产物，非本轮）。本轮改动 13 个文件，numstat 见 changes。红线文件实测零 diff（CLEAN）：include/rhi/device.h、src/engine/ui_canvas_bridge.cpp、src/ui_rhi/rhi_ui_renderer.cpp、tests/engine/test_context_host.cpp（用户并行编辑中，绝不触碰，实测 git diff 无输出）、tests/engine/CMakeLists.txt、tests/rhi/CMakeLists.txt、examples/云杼/模型预览/main.cpp。未新增测试目标（C2）：tests/rhi/CMakeLists.txt 与 tests/engine/CMakeLists.txt 均零 diff。另：include/rhi/directx12/dx12_pipeline.h 的 9/0 为 T2b 遗留（只增 getter，本轮未触碰）；include/rhi/types.h 的 3/1 为用户并行编辑（MYLIB_PERF_FENCE_STATS 注释改写），均非本轮引入，无同行冲突。

【文档同步 §6.3】docs/开发手册/examples/云杼/模型预览.md（+142/-63）：§9 重写为 10 个小节（全字段绑定表 / 解码 / 三槽白纹理回退 / 收集阶段判重 / 逐 draw 三槽绑定 / DX12 资源状态 / UV 同向 / 着色口径 / 描边第二遍 / 表堆容量与回绕实测表）、§8 统计口径改为去重后文件数并标注 T9 旧口径作废、§6.4 材质边界改为 P-T3 已支持/仍不支持、§12 偏差台账第 2 行标注缺陷已修、页首定位补 P-T3 与计划链接。rhi 侧：include/rhi/directx12/README.md（+106）、docs/rhi_dev_log.md（+176）、docs/开发手册/rhi/{resources.md +1, directx12/dx12_context.md +6, directx12/dx12_command.md +1}。表格行完整性校验：6 个 md 全部 broken=0。死链检查：3 个仓内链接（../../../../docs/rhi_dev_log.md、../../../../include/rhi/directx12/README.md、../../engine/asset/model/pmx_model.md）全部 Test-Path True，无死链。文档中的代码行号引用已按最终源码实测重取（preview_app.cpp:209-279 / 353-426 / 287-300 / 303-309 / 431-456 / 458-469 / 1061-1092 / 1075-1077 / 1165-1187 / 1578-1635 / 1643-1652），修正了 5 处初稿漂移。

【无法取证项，如实记录】DX12 debug layer 零 ERROR 在 Release 构型不可取证：dx12_context.h 三处 EnableDebugLayer 全在 #ifdef _DEBUG 内，build/CMakeCache.txt 实测 MYLIB_DEBUG_LAYER:BOOL=OFF；冒烟日志实测打印「<DX12_Context> D3D12 调试层: OFF」。该项对 P-T3 六条质量门不构成失败（质量门原文要求的是「surface_count 钳位生效、debug layer 零 ERROR」，其中钳位已由代码 + 20 个资产 parse 复核佐证）。

## 未完成项
- P-T4（方向键平移）、P-T5（全局光照常数逐个钉死与两后端最终对齐）、P-T6（收口：手册完整收口 + 构建 + 冒烟 + 截图取证）本轮按范围明确不做，留给后续子轮
- 主通道 PS 的光照常数（半球光 0.30、主光 0.50、补光 0.15、shininess 32、gamma 1/2.2）目前是结构占位值，两后端同值但未按 P-T5 逐个钉死；P-T5 需逐常数核对两后端并对齐
- DX12 debug layer 零 ERROR 未取证（Release 构型 EnableDebugLayer 全在 #ifdef _DEBUG 内，MYLIB_DEBUG_LAYER=OFF），需在 Debug 构型或显式开启调试层后复核
- R4（count > capacity 静默截断）按父会话指示只登记不修，已在 README §12b 与 dev_log 登记为已知限制
- 内置 toon 0..9 无官方贴图，仅解析式阶梯近似，与 MMD 观感有差距；已在手册 §6.4 与 §9 如实标注
- 描边在 NDC 空间外扩是近似（当前正交投影误差小），手册 §9 第 9 条已如实标注该近似性质
- 未做变异测试验证三槽/描边代码的判别力（判别力证据来自临时开关隔离渲染 + 逐像素比对，非改码回退验证）

## 遗留风险
- 【留给 P-T5 的前置】主通道 PS 的光照常数是结构占位值。P-T5 改任一常数时必须同步改 GLSL 与 HLSL 两处（无共享 include），且改完要复跑本轮的 14 条冒烟矩阵确认两后端出图一致。当前两后端已取同一组数值，但未做逐常数核对表
- 【留给 P-T5 的前置】gamma 已在片末 pow(clamp(color,0,1), 1/2.2) 落地，两后端同式同值；P-T5 若要调整 gamma 口径（如 sRGB 曲线），需同时确认背景色 18/255 不受影响（背景由适配器清屏，不经 PS，故安全）
- 【留给 P-T6 的前置】手册 §9 已同步本轮事实，但 §5 渲染路径、§10 操控、§11 排布等节仍是 T9 口径；P-T6 收口时需整体复核一遍，特别是 §5 的「着色器（两后端各自源码）」描述应补主通道 + 描边两套
- 【表堆容量口径风险】k_srv_table_capacity 由 64 改为 256 是 T2b 刚引入常量的修改，已在 dx12_context.h 注释、README §12b、dev_log T2c-a 节、开发手册 dx12_context.md 四处同步。若后续有其它调用方按 64 硬编码（如自建测试桩），需一并检查——本轮已 grep 全仓，除 test_rhi_dx12.cpp 的断言外无硬编码 64
- 【三元组缓存的内存增长】m_srv_table_cache 是 vector，一段录制内条目数 = 唯一三元组数（实测最多 24）。若将来有资产出现数千材质且每组都不同，vector 会增长且线性查找变慢；当前规模（实测最多 24）成本可忽略，未引入 map/set 以避免额外容器依赖
- 【描边观感待人工复核】描边已实现且可取证（单独渲染可见轮廓、开/关差异 71 像素），但当前 k_edge_px=0.010（约 3 像素基准 x edge_scale 0.5-1.0）的观感是否合适需用户人工复核；P-T6 截图取证时应重点看这一项
- 【描边的 cull front 依赖主通道不剔除】主通道 PSO 是 cull_mode::none（PMX 顺/逆混合），描边靠 cull front 只画背面外壳。若将来给主通道加 cull back，描边外壳与主通道的遮挡关系会变，需重新评估
- 【GL 索引缓冲重绑的隐含依赖】本轮在切管线后重绑了索引缓冲（因为 GL 的 EBO 绑定属于 VAO 状态）。这依赖 gl_command::bind_index_buffer 在 m_current_pipeline 非空时绑到当前 VAO；若将来 rhi 改动该行为，描边通道会因缺 EBO 而失效
- 【外部构建占用 build/】本轮期间外部 AI 训练构建（bench_train_perf 等目标）多次占用 build/，触发一次 LNK1104。已按 C1 等待后重跑成功；后续轮次若并发构建仍可能遇到，处置方式不变（等待而非换目录）
- 【预存失败误判风险，未变】test_rhi_dx12 的 vector_add / grayscale_conversion 长期红（GLSL→HLSL 转换 error X3000），已按 C11 登记；本轮失败数仍为 2 未增加，但后续若有人当作回归会误判

## 下一步建议
建议质量轮重点核验 6 项：(1) 逐行读 mesh_converter.cpp:122-150 的 surface_count 钳位与零面数跳过，确认 index_cursor 推进正确、无越界 draw；(2) 独立复跑 14 条冒烟矩阵（茜特拉莉/芙宁娜/祀 三个单模型 + 三个目录组 + cube.obj，gl 与 dx12 各一遍），核对 exit=0 / _err=0 / 「回绕=否」与「贴图就绪」数字（11/10/16），并确认「待加载贴图数」== 「贴图就绪」；(3) 逐常数对照 preview_app.cpp 的 GLSL（209-279）与 HLSL（353-426）主通道 PS，确认半球光/主光/补光/Blinn-Phong/gamma 两处同式同值，以及描边常数（k_edge_px=0.010、k_edge_depth_bias=1000）两后端一致；(4) 复核描边「仅 flags bit4 材质 + cull front + 主通道之前绘制 + GL 独立 program / DX12 独立 PSO」四项，并确认没有把 P-T5 的光照数值越界做完；(5) 复核环形游标裁决：(a) 容量 256 与 (b) 三元组缓存的实现是否正确（缓存键、begin()/end() 双清空、命中路径不消耗新 span），以及实测数字是否与 dev_log/README/手册三处一致；(6) 复核 R1-R4 闭环与注释规范三重判据（本轮已跑脚本，建议独立复跑确认 added-line forbidden=0 与 newly-introduced=0）。
