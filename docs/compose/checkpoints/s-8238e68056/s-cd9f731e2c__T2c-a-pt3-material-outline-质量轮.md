# T2c-a-pt3-material-outline-质量轮

生成时间：2026-12-19T05:13:59.966Z
> 会话：s-cd9f731e2c

## 本轮目标
独立只读验收 T2c-a（=子方案 P-T3）：对照 docs/compose/plans/2026-10-27-pmx-loading-and-preview-enhance.md §6 T3 的七条质量门逐条复验，独立审查实现者超出 T2b 登记的环形游标裁决（扩容 64→256 + 三元组缓存），闭环 R1–R4，自跑 ctest/rhi/冒烟与注释三重判据，判定通过/未通过并列出「自述与事实不符」清单。

## 变更文件
- 未改动任何代码/文档/构建产物；本轮唯一写操作为本检查点 + %TEMP% 下的 6 个只读分析脚本（t2ca_pmx_surf.py / t2ca_comment_audit.py / t2ca_comment_audit2.py / t2ca_viol_count.py / t2ca_mat_stats.py / t2ca_texgate.py / t2ca_readme_check.py / t2ca_group_triples2.py），仓内零中间产物。
- 只读命令：git status --porcelain（实测 131 项，与实现者自述一致）；git diff --numstat（全量 + 红线 7 文件）；git diff -U0/-U2（7 个代码文件 + 6 个 md）；git show HEAD:<file> 逐文件回读（用于存量违规集合差）；Select-String 全仓 grep k_srv_table_capacity / 64 / 21 次 / 85 / SV_POSITION / depth_bias / pan / is_shift_pressed；icacls build（完整性级别核查）；Get-CimInstance 逐个确认活跃构建进程归属。
- 构建（build 工具，固定 build 目录 VS 18 2026 / x64 / Release，串行 /m:1）：cmake --build build --config Release --target test_context_host test_ui_canvas_bridge test_coordinate test_context_spike test_engine_runtime test_ecs test_depth_backproject_cv test_model_dispatcher → 两次 LNK1104（先 mylib_parser.lib、后 mylib_network.lib）经 Get-CimInstance 确认均为外部 AI 训练构建（PID 620/51952/55040/46340/50724，目标 test_v3_*/test_op_parity_*/bench_train_perf）占用；按 C1 等待其全部退出（12:49:53 / 12:50:57）后重跑同一条命令 → exit 0，8 个目标全部重新产出 exe（12:50:21–12:52:34）。未换构建目录、未改 ACL/完整性级别、未用 icacls、未关安全策略。
- 测试：ctest --test-dir build/tests/engine -C Release --output-on-failure → 100% tests passed, 0 tests failed out of 8，Total 22.33 sec，CTEST_EXIT=0（重编后取得）；build\tests\Release\rhi\test_rhi_dx12.exe → 12 tests ran / PASSED 10 / FAILED 2，EXITCODE=1。
- 冒烟（自跑 32 条 + --list 1 条，全部真实执行）：build\bin\Release\云杼\模型预览.exe --smoke <资产> <gl|dx12>。覆盖 dx12 全部 20 个 .pmx 单模型 + gl 4 个单模型 + 3 个目录组 × 2 后端 + cube.obj × 2 后端。全部 exit=0、日志 |ERR| 计数=0；GL 侧各有 1 条 |WAR| 为「GL_NVX_gpu_memory_info 不可用」的既有环境告警，与本轮无关。--list exit=0，列出 obj/gltf/3 个 pmx 目录组共 5 项。

## 关键决策
- 总判定：通过（P-T3 七条质量门逐条实测通过），附 5 条需修项（全部为文档数字/行号错误，非代码缺陷）+ 3 条可接受已登记项。依据：七条质量门全部独立复验成立；R1–R4 全部闭环；ctest 8/8 与 rhi 12 ran/10 PASSED/2 FAILED（失败数未增）在**重编后**达成；注释规范新增零违规；C2/C12/红线/examples 规则全部合规。
- 质量门① pmx_material_binding 全字段：通过。逐字段对照子方案 P-T3 要求的 flags/specular/ambient/edge/sphere/toon + 三条贴图路径，实测 mesh_converter.h:63-96 的 struct 含 16 个数据字段（material_index / texture_index / sphere_index / toon_index / texture_path / sphere_path / toon_path / diffuse / specular / specular_strength / ambient / flags / edge_color / edge_scale / sphere_mode / toon_flag）+ 2 个辅助判定（has_edge() 取 flags bit4、has_toon_texture()）。实现者自述「17 字段」实为 16 数据字段 + 2 方法，计数口径略偏但**覆盖无缺**；pmxMaterial 的 name/name_en/meta/surface_count 属非渲染参数（name 已进 sub_mesh.name、surface_count 已在 convert 消费），不计入渲染字段合理。
- 质量门② 三槽缺失回退 1×1 白纹理：通过。preview_app.cpp:1124-1138 实测槽 0 由 dev->create_texture(texture_2d, r8g8b8a8_unorm, extents3d{1,1,1}, 1, 1, sampled) 建 1×1 并 upload_data({255,255,255,255})，确为真 1×1 白纹理；:1643-1652 的 slot_ptr lambda 对越界/空/负槽号一律返回 textures[0].get()，tri[3] 由调用方补真实指针，:1652 bind_graphics_texture_table(0, tri, 3) 从 t0 起一次绑全 ⇒ 符合 T2b 契约「必须由调用方补真实指针」，未依赖 DX12 空指针占位。
- 质量门③ sphere 3 mode / toon 双来源：通过。GLSL:249-255 与 HLSL:396-402 同构：smode>=1 才采样 t1，smode==1 乘算、smode==2 加算、其余（3）走乘算并用普通 uv（本 example 顶点布局无 add_uv，与 D16「add_uv[0] 缺失退化普通 uv」一致）。toon 按 flag 真分支：preview_app.cpp:1678 flags[1] = (r.toon_slot>0)?1:0；着色器 GLSL:270-274 / HLSL:417-421 以 params3.y>0.5 分流到 texture(u_toon) 采样或 builtin_toon 解析式阶梯；:1252-1255 toon_flag==0 才取 t2 槽、flag==1 时 toon_slot 留 0 ⇒ 与 D17 一致。
- 质量门④ 描边四要素：通过，逐项回读确认。(a) cull_mode::front 在 preview_app.cpp:1071；(b) 独立 pipeline_edge/layout_edge 声明 :969-970、layout_edge 创建 :1013、PSO 创建 :1089-1092；(c) 描边绘制循环 :1581-1633 确实整体位于主通道 bind_graphics_pipeline(pipeline…) :1636 与主循环 :1638-1706 **之前**，顺序成立（这是深度关系关键，已专门核实）；(d) has_edge() 过滤 bit4 在 :1584 `if (r.index_count == 0 || !r.has_edge) continue;`，has_edge() 实现 mesh_converter.h:92 `(flags & 0x10u) != 0`。GL 侧另有独立 program（:996-999 组合源码、:1320-1324 独立 VAO）与切管线后重绑 EBO（:1587），DX12 侧独立 PSO，两后端均满足「独立管线」。
- 质量门⑤ surface_count 钳位 + 零面数跳过：代码通过，但**实测不可判别**。mesh_converter.cpp:132-149 逐行核实：:133 index_cursor>=total_indices 则 break；:134-137 count = min(max(declared,0), remaining)，declared<=0 归一为 0；:138 count==0 时 continue（不产 sub_mesh、不推进 cursor，等价于推进 0）；:148 仅在有面时推进 index_cursor。钳位边界正确、无越界 draw 路径。但独立复算（自写 PMX 只读解析器）：**20 个 .pmx 的 surf_sum 全部 == fcount（0 个失配）**，且 **175 个材质中 surface_count==0 的为 0 个** ⇒ 钳位分支与零面数跳过分支在现有 fixture 上**从未被触发**，该修复只能靠代码阅读证明，无运行期判别力。实现者自述「20 资产 surf_sum == fcount」属实，但其作为「钳位生效」的证据是无效的（两者相等恰恰说明不需要钳位）。
- 质量门⑥ 贴图去重：通过。preview_app.cpp:1170-1186 用本地 seen_paths 在**收集阶段**判重（键 = engine 解析出的绝对路径），三条路径 t0/t1/t2 同一条去重通道；:1187 打印「待加载贴图数」。实测（自跑冒烟日志）：茜特拉莉_夏日.pmx 待加载 11 / 就绪 11；【芙宁娜】.pmx 10 / 10；目录组 茜特拉莉_夏日 16 / 16；目录组 芙宁娜 21 / 21；目录组 祀 22 / 22；祀.pmx 22 / 22。自写解析器独立复算：茜特拉莉纹理表 11 / 去重路径 11；芙宁娜 10 / 10；祀 22 / 22；目录组 16 / 21 / 22（成员纹理表之和 19 / 35 / 40）⇒ 全部满足质量门「待加载贴图数 ≤ 纹理表条数」。与 T9 旧口径 24 / 32 / 31 相比确已修复。
- 质量门⑦ GLSL/HLSL 9 常数逐值一致：通过。逐行对拍 GLSL:221-230 与 HLSL:369-377：k_sky_color (0.62,0.70,0.86)、k_ground_col (0.22,0.20,0.18)、k_hemi 0.30、k_key_dir (0.35,0.65,0.65)、k_key 0.50、k_fill_dir (-0.45,-0.25,-0.55)、k_fill 0.15、k_shininess 32.0、k_gamma 1.0/2.2 —— 9 个常数逐值相同，半球光/双向光/Blinn-Phong/gamma 结构同构。**越界判断**：常数被注释明确标注为「结构占位值，P-T5 才逐个钉死」（preview_app.cpp:178-180、手册 §9 第 8 条末段），且未做 P-T5 的最终对齐声明 ⇒ 结构就位 + 两后端同构 = 满足 P-T3，未越界做 P-T5。
- 【环形游标裁决】(a) 扩容四处同步：**未完全同步，1 处遗漏**。实测 k_srv_table_capacity = 256 在 dx12_context.h:484；README §12b:282/285 已写 256；docs/rhi_dev_log.md T2c-a 节已写 256；开发手册 dx12_context.md 的 ensure_srv_table_heap 行已写「容量 k_srv_table_capacity = 256」——**但同文件 :182 的 get_srv_table_cpu_handle 行仍写「slot 越界（>= 64）」**，与代码（dx12_context.h:519 `slot >= k_srv_table_capacity`）矛盾。该页本轮被改动（在 diff 内）却保留旧数字，属 §6.3「手册与代码同轮变更」的遗漏。
- 【环形游标裁决】(b) 三元组缓存实现正确性：**结构正确**。键 = FNV-1a 64 位哈希，输入 (first_slot<<32 | n) 后逐槽混入纹理裸指针（dx12_command.h:1035-1047）；命中路径 :848-856 只重发 SetDescriptorHeaps + SetGraphicsRootDescriptorTable、不重复 CopyDescriptorsSimple、不消耗新 span；失效时机 begin():99 与 end():132 双清空；缓存本身是 std::vector 线性查找，条目数 = 唯一三元组数，不构成新的回绕源。三点保留意见：(i) find_srv_table_cache:1050 只比 64 位哈希、不做全元组回比，理论哈希碰撞会静默复用错误槽位（实测 ≤24 条目、64 位 FNV，概率可忽略，登记即可）；(ii) 键含裸指针，若同段内纹理析构后新纹理复用同地址会误命中——当前 textures 向量活到 run 结束，不可触发；(iii) 缓存的正确性依赖「同一段录制内同一纹理对象 SRV 不变」，该前提成立。
- 【环形游标裁决】(c) 「实测 6 资产零回绕」真实性：**数字属实，但取证通道无效**。属实部分：自跑 32 条冒烟，日志行「三槽绑定占用: 绘制材质数=N 唯一贴图三元组=M 需表堆槽=K 容量=256 回绕=否」实测为 茜特拉莉 24/13/39、【芙宁娜】32/11/33、祀 34/18/54、目录组茜特拉莉 31/18/54、目录组祀 64/18/54、目录组芙宁娜 80/24/72 —— 与实现者自述完全一致；自写 PMX 解析器按解析后绝对路径独立复算唯一三元组得 13 / 11 / 18 / 18 / 18 / 24，逐项吻合。**但取证通道有两个缺陷**：(1) preview_app.cpp:1289 的 wrapped = (need_span > cap) 是**静态预测**（need_span = 三元组数×3），不是运行期游标实测值；(2) dx12_command.h:862 的回绕告警用 RHI_TRACE(info,…)，而 Release 构型 MYLIB_DEBUG_LAYER=OFF ⇒ RHI_DEBUG_ENABLE=0 ⇒ RHI_TRACE 展开为 ((void)0)（rhi_debug_config.h:304-309），该告警在本轮所有冒烟中**根本不可能打印**。故「零告警」不构成证据。我改用算术独立确认：单段录制内首槽恒 0、n 恒 3 ⇒ 每次未命中恰占 span=3，占用 = 3×唯一三元组数；另加描边一次 span=1（:1585-1594 的 edge_bound 只绑一次）⇒ 实测最大 24×3+1 = 73 ≤ 256，**结论「零回绕」成立**，但依据是算术而非日志。
- 【环形游标裁决】(d) 是否越界：**判定不越界，是必要的**。三条依据：(1) T2b 质量轮与修复审查轮都把环形游标列为「T2c 高危前置 2」，明确要求 T2c 开工前二选一，父会话亦要求 T2c-a 必须解决；(2) 子方案 §5 L86 的「本轮不做」写在 P-T2 语境下，其触发条件是「材质数暴涨」，而 P-T3 落地三槽逐 draw 绑定后该条件已真实成立（80 材质目录组按 span=3 需 240 槽 > 64），退路的前提已满足；(3) 实现者选的正是 §5 登记的退路 (b) 三元组缓存，并附加最小化常量改动 (a) 扩容——两者都在方案允许的方向内，未引入新架构。**但需登记**：容量 256 本身不是任何方案条款的原文数值，属 T2c-a 的自主决策；实现者已在 dx12_context.h:474-481、README §12b:309-323、dev_log T2c-a 节三处写明复算依据，登记充分。
- 【R1】闭环。dx12_command.h:782-785 已改为「取一段连续 span 槽并前移，span 的口径是 first_slot + n（不是 n…）」并补「容量 64 时 span=3 只能绑 21 次；现为 256」，与 :860-861 的 span = first_slot + n 代码一致。:777 仍写「t0 起连续 N 槽」但该句描述的是根描述符表映射的 N 个纹理寄存器（t0..tN-1），语义正确，不构成残留矛盾。
- 【R2】闭环，且我自己复算过：floor(256/3)=85、floor(64/3)=21。dev_log:682-683 写「单段录制可容纳 floor(256 / 3) = 85 次无缓存的三槽绑定」✓、写「实测最多 24 组 = 72 槽，利用率 28%」✓（72/256=28.125%）；README:309-323 与 dx12_command.h:785 的「64 时 21 次」✓。**但 README 的容量复算表与结论行数字错误**（见问题清单 1、2）。
- 【R3】闭环。resources.h:315-320 已从「请分开绑定或从 t0 起一次绑全」改为「必须从 t0 起一次绑全（把要保留的贴图一并放进本次数组）；在 DX12 上分批绑定…会让第二批的低位占位覆盖第一批已绑的贴图，不能用来保留」，与 dx12_command.h:870-875 的低位占位填充循环行为一致，措辞不再留歧义。
- 【R4】闭环（只登记不修）。README §12b:338-341 新增「已知限制（count 超容量静默截断）」小节，写明 n = min(count, capacity)、超出的纹理不绑不报错、三槽调用不触发、无用例覆盖；dev_log T2c-a 节 R4 行同步登记「只登记不修（本轮范围外）」。与 dx12_command.h:807 的 (std::min)(count, capacity) 一致。
- 【回归实测】ctest 8/8 全绿（CTEST_EXIT=0，Total 22.33 sec），逐目标 test_coordinate 0.15｜test_context_spike 0.60｜test_context_host 5.23｜test_ui_canvas_bridge 14.53｜test_engine_runtime 0.77｜test_ecs 0.51｜test_depth_backproject_cv 0.16｜test_model_dispatcher 0.37 全部 Passed。rhi 目标 12 ran / 10 PASSED / 2 FAILED，失败仍为 dx12_compute_fixture.vector_add 与 grayscale_conversion（HEAD 预存，C11 已登记），失败数未高于基线；5 条三槽/表堆用例全部 OK 并输出 [T2b 三槽读回] 主路径 rgba=255,255,255,255、对照(t0=黑) rgba=0,255,255,255、[T2b first_slot 读回] first_slot=1 rgba=0,255,255,255。
- 【陈旧性检查——重要发现】开工时实测 build/tests/Release/engine/*.exe mtime 全部为 2026-12-19 11:11–11:12，而本轮改动的 rhi 头（resources.h 11:48:46 / dx12_command.h 11:48:41 / dx12_context.h 11:47:49）更晚，且 test_context_host.cpp 直接 #include <rhi/resources.h>、<rhi/directx12/dx12_context.h>（:44-46、:60-61）⇒ **实现者提交 ctest 8/8 时使用的 engine 测试二进制是陈旧的**。我重编 8 个目标后才取得有效的 8/8。这正是上一轮（T2b 质量轮）靠此步发现的同类问题。
- 【注释规范 §3.2 三重判据】通过。判据(1)：git diff -U0 取 + 行（排除 +++），7 个代码文件合计 **1726 行新增**（preview_app.cpp 587 / mesh_converter.h 43 / mesh_converter.cpp 62 / resources.h 32 / dx12_command.h 186 / dx12_context.h 84 / test_rhi_dx12.cpp 732），禁用 token（** 作加粗 / 反引号 / 三反引号 / UTF-8 emoji）命中 **0**。我写了两个独立脚本（第一版按行首判注释、第二版按字符串字面量感知提取真实注释片段）交叉验证，两版结论一致。判据(2)：与 git show HEAD:<file> 全量违规行集合做多重集差，**7 个文件 newly-introduced 全为 0**；worktree 存量 resources.h 2 / dx12_command.h 2 / dx12_context.h 7，HEAD 同值未变。判据(3)：把 worktree 全量违规行号与 git diff -U0 的 + 行号区间求交，**violations_inside 全为 0** ⇒ 没有任何存量违规落在本轮改动的行内。===== / ----- 分隔线与 @file/@brief 按 §3.2 允许。
- 【「顺手清掉 11 处存量」核实】**数字不符，实为 9 处**，但性质判定正确。按字符串字面量感知的严格集合差：preview_app.cpp removed=5（alpha cutoff 反引号 1 处 + **加粗 4 处）、mesh_converter.h removed=4（**分工口径**/`resolve_pmx_texture_path`、`load_pmx_texture`、**各自**/`model_path`、`texture_path` 四处），合计 9；其余 5 文件 removed=0。实现者称 11 处，与我的严格计数差 2（其口径应为按行粗判，把 mesh_converter.h 的 6 行计入）。关键结论：这 9 处经 git show HEAD 逐条回读确认**确为 HEAD 存量**，不是本轮引入后被误当存量，§3.3「变更该处时整改」的定性正确。
- 【C2】通过。git diff --numstat -- tests/engine/CMakeLists.txt tests/rhi/CMakeLists.txt 无输出（零 diff）；tests/engine/CMakeLists.txt 实测 8 个 add_test（test_coordinate / test_context_spike / test_context_host / test_ui_canvas_bridge / test_engine_runtime / test_ecs / test_depth_backproject_cv / test_model_dispatcher），未新增目标；新用例进既有 test_rhi_dx12 目标。
- 【C12】通过。git status --porcelain 我自己实测 **131 项**（与实现者收工口径一致，不引用 127/109/577/86）。本轮 13 文件全部为「 M」，逐文件 numstat 见 changes；并行归属文件 include/rhi/types.h 3/1、compute_shader.h 3/1、gl_command.h 2/0、dx12_pipeline.h 9/0、dx12_resources.h 10/0、debug/rhi_debug_config.h 11/6 均为 T2b 遗留或用户并行编辑，与本轮 13 文件无同文件同行冲突。红线实测零 diff（CLEAN）：include/rhi/device.h、src/engine/ui_canvas_bridge.cpp、src/ui_rhi/rhi_ui_renderer.cpp、examples/云杼/模型预览/main.cpp、tests/engine/test_context_host.cpp、tests/engine/CMakeLists.txt、tests/rhi/CMakeLists.txt —— **test_context_host.cpp 确认零 diff**。
- 【§5 examples 规则】通过。examples/ 下本轮零新增文件（仅 3 个既有文件 M）；产物落 build/bin/Release/云杼/模型预览.exe，符合 build/bin/<cfg>/<交付物名称>/；example 源码（*.cpp/*.h）零 tests/ 引用；examples/云杼/模型预览/CMakeLists.txt 本轮零 diff，其 POST_BUILD 复制 tests/engine/res 属 D15 既有先例（非本轮引入）。
- 【C1 构建完整性】通过。build 目录仍为 E:\文档\work_space\C++\My_lib\build，icacls 实测 Mandatory Label\Medium Mandatory Level（非 Low）；两次 LNK1104 均经 Get-CimInstance 定位为外部 AI 训练构建占用 mylib_parser.lib / mylib_network.lib，按 C1 等待其退出后重跑同一命令成功；未换目录、未改 ACL、未调完整性级别、未用 icacls、未关安全策略、未用 sandbox_permissions。
- 【DX12 debug layer 零 ERROR 不可取证的独立判断】属实且可接受，不构成 T2c-a 不通过理由。核实：dx12_context.h 三处 EnableDebugLayer 全在 #ifdef _DEBUG 内（:146-150、:289-293、:328-332），构造初值 :128 为 false；build/CMakeCache.txt 实测 MYLIB_DEBUG_LAYER:BOOL=OFF；冒烟日志实测打印「<DX12_Context> D3D12 调试层: OFF」。故质量门⑤的「debug layer 零 ERROR」在本构型下字面不可满足。判定：该子项实质是「无越界 draw」，而越界路径已由钳位代码阅读 + 20 资产 surf_sum==fcount 佐证；但须如实记录——**钳位分支在现有 fixture 上从未被触发（0 个失配、0 个零面数材质），修复的判别力未被证明**，且 Release 下调试层无法兜底。建议移交 T2c-c/P-T6：在 Debug 构型或 -DMYLIB_DEBUG_LAYER=ON 下复跑，并补一个截断 PMX 夹具真正触发钳位分支。

## 验证方式与结果
【七条质量门逐条实测】①全字段覆盖 16 数据字段 + 2 辅助判定，P-T3 要求的 flags/specular/ambient/edge/sphere/toon + 三条路径无缺；②槽 0 为真 1×1 rgba8 {255,255,255,255}，slot_ptr 由调用方补真实指针、未依赖 DX12 占位；③sphere smode 1/2/3 与 toon flag 分支两后端同构且与 D16/D17 一致；④cull front :1071 / 独立 pipeline_edge+layout_edge :969-970,1013,1089-1092 / 描边循环 :1581-1633 确在主通道 :1636 之前 / has_edge bit4 :1584 与 mesh_converter.h:92 —— 四项逐项成立；⑤钳位 :134-137 与零面数跳过 :138 代码正确，但 20 资产 surf_sum==fcount、175 材质零面数=0 ⇒ 分支未被触发，无运行期判别力；⑥去重 :1170-1186 收集阶段生效，实测 11/11、10/10、16/16、21/21、22/22，独立解析器复算纹理表 11/10/22 与去重路径 11/10/22 全部 ≤；⑦9 常数 GLSL:221-230 vs HLSL:369-377 逐值相同，未越界做 P-T5。

【R1–R4】R1 dx12_command.h:782-785 span 口径与 :860-861 代码一致；R2 floor(256/3)=85 已写入 dev_log:682，floor(64/3)=21 保留为历史口径；R3 resources.h:315-320 已收敛为「必须从 t0 起一次绑全」；R4 README:338-341 + dev_log R4 行已登记 count>capacity 静默截断。

【我独立算出的槽位数字】单段录制首槽恒 0、n 恒 3 ⇒ 未命中每次占 span=3；占用 = 3×唯一三元组数；描边另占 span=1（edge_bound 只绑一次）⇒ 实测最大 24×3+1=73 ≤ 256。逐资产唯一三元组（自写 PMX 解析器按解析后绝对路径复算）：茜特拉莉_夏日 13、芙宁娜 11、祀 18、芙宁娜_荒 10、目录组茜特拉莉 18、目录组祀 18、目录组芙宁娜 24 ⇒ 槽 39/33/54/30/54/54/72，与冒烟日志逐项吻合。正确值与错误值对照：README 与 dx12_context.h:480 写「最大 32 组 / 96 槽 / 37.5%」，实测最大 **24 组 / 72 槽 / 28.125%**（dev_log:682-683 与手册 §9 第 10 条表均为正确的 24/72/28%）。

【ctest】重编后 100% tests passed, 0 failed out of 8，CTEST_EXIT=0，Total 22.33 sec。

【rhi】12 tests ran / PASSED 10 / FAILED 2（vector_add + grayscale_conversion 预存），EXITCODE=1，失败数未高于基线。

【冒烟 32 条 + --list 1 条】dx12 覆盖全部 20 个 .pmx 单模型，gl 覆盖 4 个，3 个目录组 × 2 后端，cube.obj × 2 后端 —— 全部 exit=0、|ERR|=0。日志「三槽绑定占用」行逐条记录，全部「容量=256 回绕=否」。--list exit=0 列出 5 项。

【注释三重判据】新增 1726 行禁用 token 命中 0；newly-introduced 全 0；violations_inside 全 0；顺手整改存量实测 9 处（非自述的 11 处），经 HEAD 回读确认确为存量。

【C12】git status --porcelain 实测 131 项；红线 7 文件零 diff；test_context_host.cpp 零 diff；C2 两个 CMakeLists 零 diff、8 个 add_test。

【§3.2 注释/§6.3 文档】死链检查：6 个 md 的新增行 markdown 链接全部 Test-Path True，死链 0。SV_POSITION 警示注释 preview_app.cpp:459-461 存在且无禁用 token。深度偏移警示在手册 §9 第 9 条 + 表内「深度关系」行，技术描述正确（GL 与 DX12 NDC z 方向相反，改管线 depth_bias 而非着色器 z），与 gl_pipeline.h:237-242 的 glPolygonOffset 和 dx12_pipeline.h:380-382 的 DepthBias/SlopeScaledDepthBias 实现一致。

## 未完成项
- P-T4（方向键平移）/ P-T5（光照常数钉死）/ P-T6（收口）按范围不做，本轮不验收。实测 preview_app.cpp 全文无 pan / k_key_pan_step / is_shift_pressed，cam_state 仍只有 yaw/pitch/zoom ⇒ P-T4 边界未被越界实现。
- 未做变异测试（回退实现验证描边/三槽/钳位代码的判别力）。三槽判别力有 test_rhi_dx12 的 t0 换黑对照用例兜底；**钳位与零面数跳过分支无任何判别力证据**（现有 20 个 fixture 全部 surf_sum==fcount、零面数材质 0 个）。
- DX12 debug layer 零 ERROR 未取证，且在本构型下不可取证（三处 EnableDebugLayer 全在 #ifdef _DEBUG、MYLIB_DEBUG_LAYER=OFF、日志实测「D3D12 调试层: OFF」）。
- 未在 Debug 构型或 -DMYLIB_DEBUG_LAYER=ON 下复跑冒烟（会开启 RHI_TRACE 与 D3D12 调试层，属另一套构型验证，超出本轮只读验收的成本预算）。

## 遗留风险
- 【需修·文档数字矛盾，优先级最高】include/rhi/directx12/README.md:317-318 的容量复算表两行错误：目录组 芙宁娜 写「（15 个 .pmx）… 唯一三元组 32 / 缓存后 96」，实测成员数 **13**、三元组 **24**、槽 **72**；目录组 明日方舟：终末地_祀 写「唯一三元组 32 / 缓存后 96」，实测 **18 / 54**。连带 :321-322 的结论「三元组缓存把实际占用降到最多 96 槽（利用率 37.5%）」错误，正确值为 **72 槽 / 28.125%**。同错误出现在 include/rhi/directx12/dx12_context.h:480 注释「实测最大唯一三元组 32（96 槽）⇒ 256 槽利用率不超过 37.5%」。**dev_log:682-683 与手册 §9 第 10 条表都是正确的 24/72/28%** ⇒ 同一事实在四处有两种互相矛盾的记载，违反 STANDARDS §9「同一事实只允许在一处作为权威记载」。T2c-b/c 若读 README 会拿到错误口径。
- 【需修·§6.3 遗漏】docs/开发手册/rhi/directx12/dx12_context.md:182 仍写「slot 越界（>= 64）」，与代码 dx12_context.h:519 的 slot >= k_srv_table_capacity（=256）矛盾；该页本轮在 diff 内（+6 行）却未同步这一处，正是父会话点名要查的「有没有遗漏处仍写 64」——答案是有一处。
- 【需修·§6.3 同页残留旧口径】docs/开发手册/examples/云杼/模型预览.md §5 :95-100 仍把 build_pmx_material_bindings 描述为「material_index / texture_index / texture_path / diffuse，声明 mesh_converter.h:59-73」——这是 T9 的四字段旧口径与旧行号；实测 struct 已扩到 16 字段、位于 mesh_converter.h:63-96，:98 的「mesh_converter.cpp:155-174」也已漂移（build_pmx_material_bindings 在 185-224、resolve_one 在 175-181）。§9 第 1 条是正确的全字段表，故属同页两处口径不一致。
- 【需修·行号漂移】include/rhi/directx12/README.md:268 与 docs/rhi_dev_log.md 引「include/rhi/resources.h:300-328」，实测新增块为 **300-330**（:300 注释首行、:323-330 函数体、:331 空行）。属低危行号漂移，但两处需同改。
- 【可接受已登记·取证通道失效】「零回绕」的日志证据链不成立：preview_app.cpp:1289 的 wrapped 是静态预测而非游标实测；dx12_command.h:862 的回绕告警走 RHI_TRACE(info,…)，Release 下 RHI_DEBUG_ENABLE=0 使其展开为 ((void)0)，该告警在本次所有冒烟中不可能打印。结论本身经我的算术独立确认成立（最大 73 ≤ 256），但**后续轮次不应再把「日志无回绕告警」当作证据**，建议改为在 preview_app 打印真实游标终值或读回 cursor 做断言。
- 【可接受已登记·哈希碰撞】三元组缓存 find_srv_table_cache:1050 只比对 64 位 FNV 哈希、不做全元组回比；理论碰撞会静默复用错误槽位。实测条目 ≤24、64 位哈希，概率可忽略；若将来材质数上千建议改为「哈希 + 元组回比」。
- 【留给 T2c-b/c 的前置】钳位与零面数跳过分支在 20 个 fixture 上从未触发（surf_sum==fcount 全成立、零面数材质 0 个）⇒ 该缺陷修复只有代码阅读证据。建议补一个截断/损坏 PMX 夹具（或单元级构造 surface_count > 剩余索引）真正钉住，否则「surface_count 钳位生效」这一条质量门实质未被证明。
- 【留给 T2c-c/P-T6 的前置】DX12 debug layer 零 ERROR 需在 Debug 构型或 -DMYLIB_DEBUG_LAYER=ON 下取证；Release 下 EnableDebugLayer 全在 #ifdef _DEBUG 内，永远不开。
- 【外部构建占用 build/】本轮两次撞上 LNK1104（mylib_parser.lib、mylib_network.lib），均为外部 AI 训练构建（test_v3_*/test_op_parity_*/bench_train_perf）占用。按 C1 等待后重跑成功；后续轮次并发构建仍可能遇到，处置方式不变（等待而非换目录/改 ACL）。
- 【engine 测试二进制陈旧风险，已在本题复现】实现者提交的 ctest 8/8 建立在 11:11 的旧 exe 上，而 rhi 头改动在 11:47-11:48，且 test_context_host.cpp 直接包含这些头。我重编后才取得有效 8/8。后续每轮必须把「先确认 8 个目标已针对本轮头改动重编」作为 ctest 复跑前提。
- 【预存失败误判风险，未变】test_rhi_dx12 的 vector_add / grayscale_conversion 长期红（GLSL→HLSL error X3000），失败数仍为 2 未增加；后续若有人当回归会误判。

## 下一步建议
结论：**通过**（P-T3 七条质量门逐条通过，R1–R4 闭环，回归实测达标），附 5 条需修（全部为文档数字/行号，非代码缺陷）。建议可进入 T2c-b（P-T4 方向键平移），前置项清单：

(1) 【进 T2c-b 前建议先修，成本约 4 行】README.md:317-318 两行表格改为「目录组 芙宁娜（13 个 .pmx）| 80 | 240 | 24 | 72」与「目录组 明日方舟：终末地_祀（2 个 .pmx）| 64 | 192 | 18 | 54」，:321-322 结论改为「最多 72 槽（利用率 28.125%）」；dx12_context.h:480 注释同步改为「实测最大唯一三元组 24（72 槽）⇒ 利用率不超过 28.125%」。理由是这四处与 dev_log:682-683 的正确值互相矛盾，属 §9「同一事实只允许一处权威记载」的违反，且 T2c-b/c 会读这些文档。

(2) 【同批修】docs/开发手册/rhi/directx12/dx12_context.md:182「>= 64」→「>= 256」；README.md:268 与 dev_log 的「resources.h:300-328」→「300-330」；手册 §5:95-100 的四字段旧描述与旧行号改为指向 §9 第 1 条的全字段表。

(3) 【T2c-b 不依赖，但需带账】钳位/零面数跳过分支无判别力（20 个 fixture 全部 surf_sum==fcount、零面数材质 0 个）。建议在 T2c-c 收口前补一个截断 PMX 夹具或在 Debug 构型下取证，否则「surface_count 钳位生效」这条质量门实质只有代码阅读证据。

(4) 【T2c-b 不依赖】「零回绕」不应再以「日志无回绕告警」为证据（RHI_TRACE 在 Release 被编掉、wrapped 是静态预测）；本轮已用算术独立确认最大 73 ≤ 256，后续若要留证应在 preview_app 打印真实游标终值。

(5) 【P-T4 边界确认，无需动作】实测 preview_app.cpp 全文无 pan / k_key_pan_step / is_shift_pressed，cam_state 仍只有 yaw/pitch/zoom，P-T5 常数标注为结构占位值 ⇒ T2c-a 未越界做 P-T4/P-T5，T2c-b 可从干净基线开工。

(6) 【构型提醒】T2c-b 改 preview_app.cpp 后需重编 model_preview 目标；若遇 LNK1104，按 C1 等待外部 AI 训练构建退出后重跑同一命令（本轮两次均如此处置成功）。
