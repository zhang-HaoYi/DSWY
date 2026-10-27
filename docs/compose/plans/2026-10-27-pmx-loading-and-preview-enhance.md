# pmx-loading-and-preview-enhance

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-10-27T08:42:07.016Z
> 会话：session-7f16d3fe-1a73-498a-8e52-f60abb1ea086
> 路线裁定：路线 1（共享 preview_app.cpp 与同一套着色器，多任务共享最终质量轮）：T1 与 T2 互不依赖可先行，随后严格串行 T3 → T4 → T5 → T6，最后 T7 最终质量轮全量覆盖 T1–T6。A 段一旦开始必须全部跑完。检查点路径 {系统临时目录}/dsh-checkpoints/<任务号>-<任务名>-<轮次>.md，任务名 ASCII（如 T1-pmx-parse-store-实现轮.md、T7-final-quality-质量轮.md）。

---

## 0. 目标与范围

在 T9 交付基础上完成五件事并收口两处缺陷，范围与裁决承接 docs/compose/plans/2026-10-26-pmx-loading-and-preview-enhance.md：① PMX 加载完整性——把解析器「只跳过不入库」的骨骼/IK、morph、显示枠、刚体、关节、软体与顶点蒙皮 deform、追加 UV 真正入库，同步 byte_size() 与手册，偏移推进规则逐字节不变；② 材质完整消费——flags/specular/ambient/edge/sphere/toon 参与渲染并含描边第二遍绘制；③ rhi 多贴图绑定扩展（用户裁决「rhi 侧」，推翻 T9「resources.h 零改动」约束但只增不改：新增带默认实现的虚函数），让同一材质同时绑定 base/sphere/toon 三张贴图且两后端一致；④ 方向键平移（←→ 水平、↑↓ 垂直，Shift 加速，旋转仅鼠标拖动）；⑤ 全局光照补强——片末 gamma 校正（暗的头号原因）+ 半球环境光 + 主/补光双向光，参数编译期写死、两后端数值严格一致；同时修复 mesh_converter surface_count 未钳位与贴图去重表收集阶段恒空两处实打实缺陷。路线 1 串行 T1→T6 共享一个最终质量轮，观感验收由用户人工复核。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **include/rhi/device.h、include/rhi/types.h 零改动；include/rhi/resources.h 仅允许新增一个带默认实现的虚函数，不得改动既有声明签名** | 裁决 E8：只增不改，对 T9「resources.h 零改动」的最小化落地 | git diff 中 device.h/types.h 无 hunk；resources.h 仅一个新虚函数且非纯虚 |
| **新增虚函数必须带默认实现（默认体 = 循环调既有 bind_graphics_texture），ui_canvas_bridge.cpp、rhi_ui_renderer.cpp 与 preview_app.cpp 既有单纹理路径行为逐位不变** | 现有调用方零改动是回归底线 | git diff 两文件零 hunk；旧路径 --smoke 回归通过 |
| **engine 模型层零 rhi 依赖** | 分层边界不破 | grep -r "rhi/" src/engine/asset/model/ 无匹配 |
| **PMX 步进规则逐字节不变：只允许把 c.skip(n) 换成读同样 n 字节的字段读取，禁止调整块顺序、禁止改任何门控表达式（骨骼标志位、IK 链循环、morph 类型偏移表、软体 version>=2.05f 门控）** | 现有 5 真样本 EOF delta=0 是双重验证过的硬红线 | 改后 5 个 fixture 全量 parse_pmx 成功且末尾偏移 == 文件大小 |
| **pmxVertex 保持 36 字节，static_assert 不得放宽；deform 走平行数组** | 改结构体会连带 min_stride 预检 | static_assert(sizeof(pmxVertex)==36) 在位，min_stride 预检公式不变 |
| **两后端着色器数值严格一致：GLSL 与 HLSL 的光照常数、gamma、描边外扩系数必须同值** | 无共享 include，双写易漂移 | 常数逐个核对表 + 双后端截图对比 |
| **不引入 MVP uniform、不动 DX12 根签名可见性（b0 恒 VERTEX）** | 保持 CPU 侧变换到 NDC 架构与 dx12_pipeline.h:97 约束 | 无新增 uniform 矩阵；dx12_pipeline.h b0 可见性零 hunk |
| **贴图解码禁止 stbi_load(filename)；继续 file::read_bytes + stbi_load_from_memory** | 中文路径必挂 | grep stbi_load( 确认无文件名直载调用 |
| **fixture 只读；tests/** 零改动；examples/云杼/ 四份初稿零改动；main.cpp 零改动** | 验收证据与历史文档不可篡改 | git diff --stat 对应路径为空 |
| **串行构建（MSVC 并行易爆内存）；git 零写操作，提交统一归收尾批次** | 防止内存爆掉与提交时机混乱 | 构建命令串行；实现轮无 git add/commit |
| **只允许运行 模型预览.exe 的 --list / --smoke；禁止 ctest 全量、禁止其它 example、禁止长时交互 UI** | 运行白名单 | 检查点记录的运行命令全部在白名单内 |
| **构建目录固定用现有 build（正常完整性）；被沙箱/权限/完整性拒绝时必须申请提权，禁止改构建目录、禁止调完整性级别、禁止改 ACL、禁止关安全策略** | 历史事故：build 被改为低完整性 ⇒ 注入空帧挂载崩溃；全局硬性约束 | 拒绝案例记录程序/目录/错误信息并附提权申请，无自行绕过痕迹 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| PMX 尾部数据入库 | skip_trailing 只记 *_count 不入库；顶点 deform（BDEF1/2/4/SDEF/QDEF）与追加 UV 只跳过 | 骨骼/IK、morph、显示枠、刚体、关节、软体与 deform/addUV 全部入库，各 *_count == 容器 size()，vertex_deforms.size() == vertices.size()，5 样本 EOF delta=0 |
| byte_size() 与手册 | 未计新容器；手册 §5.2 为「跳过清单」、§7 写「*_count 只是跳过计数」 | byte_size 计入全部新容器；手册 §5.2 改支持清单、§5.5 公式同步、§7 改「已入库但本层不驱动动画」 |
| rhi 多贴图绑定 | dx12_command::bind_graphics_texture 忽略 slot，一次只有 1 张贴图可见 | bind_graphics_texture_table 三槽（t0/t1/t2）两后端真采样；DX12 设备级共享 SRV 表堆容量 64，根签名 srv_count 由反射自动=3 |
| resources.h 抽象面 | T9 约束为零改动 | 仅新增一个带默认实现的虚函数，既有三个调用方零 hunk、行为逐位不变 |
| 材质完整消费与描边 | flags/specular/ambient/edge_color/edge_scale/sphere/toon 未消费；无描边 | 全字段经 pmx_material_binding 参与渲染；flags bit4 材质产生描边第二遍（外扩+cull front+edge_color，主通道前）；两后端一致 |
| 操控 | 方向键旋转（T9 实现） | ←→ 改 pan.x、↑↓ 改 pan.y（Shift ×4），pan 钳 ±1.5 NDC，键盘旋转取消、旋转仅鼠标左键拖动 |
| 全局光照 | 常数环境光 0.30、线性值直上屏（观感暗） | 片末 pow(…,1/2.2) + 半球环境光 + 主/补光 + Blinn-Phong + 材质 ambient 参与，两后端常数同值；GL 末帧 BMP 暗部非纯黑、亮部非纯白 |
| 两处已知缺陷 | surface_count 未钳到剩余索引数（可越界 draw）；贴图去重表收集阶段恒空（24 张重复上传） | 钳位生效零越界（debug layer 零 ERROR）；「待加载贴图数」≤ 纹理表条数 |
| 验收回归 | T9 冒烟 8 条 exit 0 | 串行构建 exit 0 零新警告；--smoke gl/dx12 exit 0 零 _err；DX12 debug layer 零 ERROR |

## 3. 明确不做

- 层级三：骨骼绑定姿态求解、morph 顶点位移应用、VMD 动画播放（动作曲线不在 PMX）
- tone mapping / IBL / 运行时调参（tone_mapping.h 仅 GL 实现，DX12 根签名 b0 可见性=VERTEX 是硬约束）
- 真 alpha 混合（半透明仍走 cutoff 0.5）
- 按 PMX flags bit0（双面）分 PSO（现状恒 cull none 已覆盖，避免 PSO 爆炸）
- MVP uniform 与 DX12 根签名可见性改动
- 内置 toon 0..9 官方贴图分发（用解析式阶梯近似）
- ctest 全量、其它 example、长时交互 UI
- main.cpp / 终端段改动
- 实现轮内的 git 提交（归收尾批次）

## 4. 关键决策

- E1 方向键 = NDC 水平/垂直平移，键盘旋转取消，Shift 加速；不做「↑↓ 前后推进」（正交投影无尺寸变化）
- E2 光照路线 = gamma + 半球环境光 + 主/补光，编译期写死；不做 tone mapping/IBL/运行时调参
- E3 补全层级 = 数据入库 + 材质完整消费；不做层级三
- E4 toon/sphere 走 rhi 侧多贴图绑定，两后端真采样；不接受 GL 真上、DX12 降级的不一致方案
- E5 描边本轮做：第二遍绘制，沿法线外扩 edge_scale、剔正面、edge_color，仅 flags bit4 材质
- E6 两处缺陷（surface_count 钳位、贴图去重失效）纳入本轮单列任务
- E7 验收 = 构建 + --smoke 回归 + 截图；exit 0/零 _err/debug layer 零 ERROR 可自动化，观感必须用户复核
- E8 T9「resources.h 零改动」本轮失效，但仍只增不改：新虚函数带默认实现
- E9 构建目录继续用现有 build（正常完整性），禁改目录、禁调完整性级别
- D1 PMX 步进规则逐字节不变是硬红线，改造仅限 skip 换字段读取
- D2 顶点 deform 走平行数组，pmxVertex 保持 36 字节
- D8 新接口带默认实现是只增不改的关键：GL 不写 override 也正确，仅 DX12 需要 override
- D9 DX12 用设备级共享 SRV 表堆（容量 64），CopyDescriptorsSimple 每 draw 拷 N≤3 个 SRV
- D13 surface_count 必须钳位：sm.index_count = min(surface_count, indices.size()-index_cursor)
- D14 贴图去重在收集阶段用本地 unordered_map 判重，上传后回填槽位
- D15 三槽语义固定 t0=base、t1=sphere、t2=toon，缺失绑 1×1 白纹理
- D16 sphere 三种 mode：0 关、1 乘算、2 加算、3 追加 UV（add_uv[0] 缺失退化普通 uv）
- D17 toon 双来源：flag=0 外部纹理 t2 采样相乘；flag=1 内置 0..9 用解析式阶梯近似
- D18 描边是独立第二遍主通道前绘制，独立管线 + cull front + 深度测试/写开
- D21/D22 平移只改 rebuild_transformed 一行几何真源；键位必须在同一个回调内（每事件类型只有一个槽）
- D23 Shift 用 is_shift_pressed()，禁止 keycode 与 scancode 混用
- D25 gamma 是头号修复：不改交换链格式、不改纹理格式，只在片末 pow(…,1/2.2)
- D30 背景色 18/255 不动（保持 T9 冒烟证据口径）

## 5. 风险

- DX12 共享 SRV 表堆是新资源生命周期：与既有 m_dsv_heap 放置冲突则退回设备级持有；end_ui_render_pass 后不得有悬垂 descriptor 引用
- CopyDescriptorsSimple 每 draw 一次：N≤3 成本可忽略；材质数暴涨时的退路是三元组缓存表槽（本轮不做）
- 描边在 NDC 空间外扩是近似：当前正交投影误差小，手册如实标注
- 内置 toon 0..9 无官方贴图 ⇒ 解析式阶梯与 MMD 观感有差距，手册标注
- byte_size 显著抬高：vertex_deforms 每顶点 ~72 字节，58927 顶点 ≈ 4.2 MB，分发器缓存预算若按 byte_size 卡阈值需复核
- 软体（2.1）无真样本：入库字段正确性无法用现有 fixture 证明，验收如实标注「未用真样本验证」
- enable_depth_test 在 DX12 适配器空转（T9 遗留）：本轮不修，仅手册标注
- 半透明仍走 cutoff 0.5，非真混合，MMD 半透明观感本轮达不到
- 方向键平移与鼠标旋转共用 cam_dirty ⇒ 每帧全量重写顶点缓冲；58927 顶点实测可接受，卡顿退路是降频重算（本轮不做）
- 两后端着色器手工双写无共享 include：任何光照改动必须逐常数核对，否则双后端出图不一致——本计划最易出错点

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · engine PMX 数据入库

**路线：** 路线 1
**改动意图：** 把 parse_core 顶点段的 adduv/deform 与 skip_trailing 尾部块由「跳过」改为「读字段入库」，偏移推进逐字节不变；pmxDocument 追加容器（deform 走平行数组、add_uv 扁平、其余块 POD 化用 std::array，变长允许 vector）；pmxModel::byte_size() 补新容器；头注改写为 r2 口径；同步手册 §5.2/§5.5/§7。
**涉及范围：** include/engine/asset/model/pmx_model.h、src/engine/asset/model/pmx_model.cpp、docs/开发手册/engine/asset/model/pmx_model.md

**质量门：**

- [ ] 5 个 fixture 全量 parse_pmx 成功且 EOF delta=0
- [ ] 各 *_count == 容器 size()；vertex_deforms.size() == vertices.size()
- [ ] static_assert(sizeof(pmxVertex)==36) 保持，min_stride 预检公式不变
- [ ] byte_size() 非零、随入库增长，手册公式逐项对齐
- [ ] 尾部块失败语义不变（_war 后停走保已解析内容）
- [ ] 未知 deform 类型仍为 parse_error

### T2 · rhi 多贴图绑定

**路线：** 路线 1
**改动意图：** resources.h 新增非纯虚 bind_graphics_texture_table（默认体循环调旧接口）；DX12 侧建设备级共享 shader-visible SRV 表堆（容量 64，先例 m_dsv_heap），override 内 CopyDescriptorsSimple 拷 N 个 SRV → SetDescriptorHeaps → SetGraphicsRootDescriptorTable；GL 走默认实现即可；根签名 srv_count 由 refl->textures 反射自动决定；README/dev_log 补小节。
**涉及范围：** include/rhi/resources.h、include/rhi/directx12/dx12_context.h 或 dx12_device.h、include/rhi/directx12/dx12_command.h、include/rhi/opengl/gl_command.h（如需）、include/rhi/directx12/README.md、docs/rhi_dev_log.md

**质量门：**

- [ ] device.h/types.h 零 hunk；resources.h 仅一个带默认实现的虚函数
- [ ] ui_canvas_bridge.cpp、rhi_ui_renderer.cpp 零 hunk，旧路径行为逐位不变
- [ ] DX12 三槽绑定可用：HLSL 声明 t0/t1/t2 ⇒ srv_count=3，无需改根签名构建逻辑
- [ ] 表堆初始化/shutdown 生命周期完整，end_ui_render_pass 后无悬垂 descriptor
- [ ] 三张贴图共用静态采样器 s0，不新增

### T3 · example 材质消费/三槽贴图/描边 + 两缺陷

**路线：** 路线 1
**改动意图：** pmx_material_binding 扩到全字段（flags/specular/ambient/edge/sphere/toon + 三条贴图路径，sphere/toon 路径同走 resolve_pmx_texture_path）；preview_app 着色器双写（半球光+双向光+Blinn-Phong+gamma 的主通道 PS、sphere t1 按 mode、toon t2 采样或内置阶梯）、描边独立管线（VS 沿法线外扩 + cull front，主通道前绘制）、材质参数 GL 走 uniform、DX12 走 b0 根常量 4 个 float4 槽 + COLOR0..3 插值器；同时修 surface_count 钳位与贴图去重收集阶段判重。依赖 T1（数据）、T2（绑定接口）。
**涉及范围：** examples/云杼/模型预览/mesh_converter.h、mesh_converter.cpp、preview_app.cpp

**质量门：**

- [ ] pmx_material_binding 全字段填充
- [ ] t0/t1/t2 三槽缺失回退 1×1 白纹理
- [ ] sphere 3 mode、toon 双来源按 D16/D17 落地
- [ ] 描边仅 flags bit4 材质、cull front、主通道之前绘制，GL 独立 program / DX12 独立 PSO
- [ ] surface_count 钳到剩余索引数，零面数材质跳过，debug layer 零 ERROR
- [ ] 贴图去重收集阶段生效：「待加载贴图数」≤ 纹理表条数
- [ ] GLSL/HLSL 光照与描边常数逐个一致

### T4 · example 方向键平移

**路线：** 路线 1
**改动意图：** cam_state 加 pan:vec2，rebuild_transformed 的 v.position 改为 (rot*local+lay.offset)*zoom + vec3(pan,0)（法线不受影响）；on_key_down/on_key_up 同一回调内把 ←→→pan.x、↑↓→pan.y（键盘旋转动作替换掉）；帧循环读 is_shift_pressed() ×4 加速；k_key_pan_step=0.02 NDC/帧，clamp_cam 增加 pan 钳 ±1.5；鼠标旋转逻辑不动。
**涉及范围：** examples/云杼/模型预览/preview_app.cpp

**质量门：**

- [ ] cam_state.pan 进入 rebuild_transformed 且仅此一处几何真源
- [ ] 键位映射在同一回调内且旋转已取消
- [ ] Shift 加速与 pan 钳位到位，未混用 keycode/scancode
- [ ] 鼠标左键拖动旋转行为不变

### T5 · example 全局光照

**路线：** 路线 1
**改动意图：** 两后端片元末尾统一 pow(saturate(color),1/2.2)（头号修复，不改交换链/纹理格式）；半球环境光 mix(ground,sky,n.y*0.5+0.5)*hemi_strength 取代常数 0.30；主光 normalize(0.35,0.65,0.65) 强度 0.75 + 补光 normalize(-0.45,-0.25,-0.55) 强度 0.30；材质 ambient 经 binding 参与暗部；Blinn-Phong 高光 V=(0,0,1)、shininess 32；背景 18/255 不动。
**涉及范围：** examples/云杼/模型预览/preview_app.cpp（GLSL + HLSL 双写）

**质量门：**

- [ ] 两后端片末 gamma 同式同值
- [ ] 半球光/主光/补光常数两后端逐个一致
- [ ] 材质 ambient/specular 参与计算
- [ ] GL 末帧 BMP 可读出暗部非纯黑、亮部非纯白
- [ ] 背景色未变

### T6 · 收口：手册同步 + 构建 + 冒烟 + 截图取证

**路线：** 路线 1
**改动意图：** 同步 docs/开发手册/examples/云杼/模型预览.md（§6 边界 1/4 改写 + 贴图三槽链路 + 操控说明 + 光照口径 + 描边规则）与 docs/开发手册/engine/README.md §10.3 分工速查表；串行构建目标 mylib_engine/mylib_rhi/model_preview；跑 --smoke 双后端回归并采集 GL 末帧 BMP 与 DX12 截图。
**涉及范围：** docs/开发手册/examples/云杼/模型预览.md、docs/开发手册/engine/README.md、构建与冒烟命令

**质量门：**

- [ ] 两份手册更新完毕
- [ ] 串行构建 exit 0 且零新警告
- [ ] --smoke gl / --smoke dx12 exit 0、日志零 _err
- [ ] DX12 debug layer 零 ERROR
- [ ] GL 末帧 BMP + DX12 截图留证并交用户复核

### T7 · 最终质量轮（只读）

**路线：** 路线 1
**改动意图：** 独立只读子代理全量验收，逐条比对验收表 15 项，索引 T1–T6 检查点；不改任何代码，父会话只采信本结论。
**涉及范围：** T1–T6 全部产出（只读）

**质量门：**

- [ ] 15 项验收中可自动化项全部通过
- [ ] 静态约束类（rhi 只增不改、engine 零 rhi、EOF delta=0、36 字节、双后端同值）逐条核实
- [ ] 需人工项（方向键手感、两后端观感一致）提交用户复核并记录结论
- [ ] 输出通过/未通过及具体问题清单

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
