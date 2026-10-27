# PMX 加载补全 + 模型预览增强（方向键平移 / 全局光照 / 材质完整消费 / 描边）设计计划

> **For agentic workers:** 本计划是本轮实现的定稿依据（2026-10-26 只读调研 + 用户画像确认后落盘）。
> 事实来源优先级：**代码亲读 >** **`docs/开发手册/engine/**`（权威口径）>** **`docs/开发手册/examples/云杼/模型预览.md`（已过期，仅作历史参考）**；
> `examples/云杼/` 下四份初稿（开发方向/实施计划/引擎架构设计/云杼引擎开发文档）**无参考价值，不作依据**。
> 实现用 checkbox（`- [ ]`）跟踪；发现与用户画像冲突时**停下询问**，不得擅自改判。

**Goal:** 五件事——
① **PMX 加载完整性**：把解析器现在"只跳过不入库"的骨骼/IK、morph、显示枠、刚体、关节、软体（2.1）与顶点蒙皮 deform、追加 UV **真正入库**，并同步 `byte_size()` 与手册；
② **材质完整消费**：PMX 材质 flags / specular / ambient / edge_color / edge_scale / sphere / toon 真正参与渲染，**含描边第二遍绘制**；
③ **rhi 多贴图绑定扩展**（用户 2026-10-26 裁决："rhi侧"）：让同一材质能同时绑定 base / sphere / toon 三张贴图，两后端一致；
④ **方向键平移**：←→ 水平平移、↑↓ 垂直平移（旋转继续由鼠标左键拖动负责），Shift 加速；
⑤ **全局光照补强**：片元末尾 **gamma 校正**（这是"暗"的头号原因）+ 半球环境光 + 主光/补光双向光，参数写死进着色器，两后端数值严格一致。

**附带收口两处实打实缺陷**（调研发现、文档未记载）：`mesh_converter.cpp:122-134` 的 `surface_count` 不钳到剩余索引数（可越界 draw）；`preview_app.cpp:887-893` 贴图去重表在收集阶段恒空（重复解码上传）。

**范围:**
`include/engine/asset/model/pmx_model.h` + `src/engine/asset/model/pmx_model.cpp`（解析入库）、
`include/rhi/resources.h`（**唯一一处抽象面改动**：新增带默认实现的虚函数）、`include/rhi/directx12/dx12_command.h` + `dx12_device.h`/`dx12_context.h`（共享 SRV 表）、`include/rhi/opengl/gl_command.h`（如默认实现不足）、`include/rhi/directx12/README.md` + `docs/rhi_dev_log.md`、
`examples/云杼/模型预览/{mesh_converter.h,mesh_converter.cpp,preview_app.cpp}`、
`docs/开发手册/engine/asset/model/pmx_model.md`、`docs/开发手册/examples/云杼/模型预览.md`、`docs/开发手册/engine/README.md` §10.3。

**不触碰:** `include/rhi/device.h`、`include/rhi/types.h`、`engine/core/**`、`engine/ecs/**`、`AI/**`、`file/**`、`tests/**`（fixture 只读）、`examples/云杼/` 四份初稿、`main.cpp`（终端段无需改动）。

**Tech Stack:** C++20、MSVC、CMake（preset `x64-debug`，`MYLIB_BUILD_EXAMPLES=ON`）、DX12 + OpenGL 双后端、SDL2 事件层、glm、stb_image（engine 侧已隔离）。

---

## 1. 已裁决的画像分叉（2026-10-26 用户确认，不得改判）

| #  | 分叉 | 裁决 |
| -- | ---- | ---- |
| **E1** | 方向键语义 | **←→ 水平平移（NDC X）、↑↓ 垂直平移（NDC Y）**。键盘旋转取消（旋转只由鼠标左键拖动负责）。Shift 加速。**不做**"↑↓ 前后推进"——当前是 CPU 侧正交投影（无透视除法），前后推进不产生尺寸变化，语义无意义。 |
| **E2** | 全局光照路线 | **gamma 校正 + 主光/半球环境光，参数编译期写死进着色器**。不引入 tone mapping / IBL（`tone_mapping.h` 仅 GL 实现、DX12 不可复用，属新增渲染阶段，远超本轮）。**不做**运行时调参（DX12 根签名 b0 可见性 = VERTEX 是硬约束）。 |
| **E3** | PMX 补全层级 | **层级一（数据入库）+ 层级二（材质完整消费）**。**不做层级三**：不做骨骼绑定姿态求解、不做 morph 顶点位移应用（动作曲线在 VMD，PMX 本身不含；播放动画不在本轮）。 |
| **E4** | toon / sphere 贴图 | **走 rhi 侧**（用户原话）：扩展 rhi 支持"一次绑定多张纹理"，两后端真采样。**不接受**"仅 GL 侧真上、DX12 降级"的两后端不一致方案。 |
| **E5** | 描边 | **本轮做**（第二遍绘制：沿法线外扩 `edge_scale`、剔除正面、用 `edge_color`，仅对 `flags bit4` 置位的材质）。 |
| **E6** | 两处已知缺陷 | **纳入本轮**，单列任务（`surface_count` 钳位、贴图去重失效）。 |
| **E7** | 验收口径 | **构建 + `--smoke` 回归 + 截图人工确认**。`exit 0` + 日志零 `_err` + DX12 debug layer 零 ERROR 可自动化；**观感（暗部是否可辨、材质是否正确、描边是否合理）必须用户复核**。 |
| **E8** | T9 硬约束的推翻 | T9 §5 第 1 条"`include/rhi/resources.h` **零改动**"**本轮失效**——用户已裁决走 rhi 侧（E4）。仍坚持：**只增不改**，新增虚函数必须带默认实现，现有调用方行为逐位不变。 |
| **E9** | 构建目录 | 继续使用现有 `build`（**正常完整性**）。**禁止**改构建目录、禁止调完整性级别（历史事故：build 被改为低完整性 ⇒ GamePP 注入空帧挂载崩溃 0xC0000005，已定性并恢复）。 |

## 2. 概念模型

```text
【A. PMX 数据入库（engine）】"跳过" → "解析"
  现状：skip_trailing() 逐条目步进偏移 + 只记 *_count（骨骼/IK/morph/显示枠/刚体/关节/软体）
        parse_core()  顶点的 deform（BDEF1/2/4/SDEF/QDEF）与追加 UV 同样只 skip
  改后：同一批步进逻辑改为"边读边存"，偏移推进规则**逐字节不变**（现有 5 真样本 EOF delta=0
        的验证结论必须保持）⇒ 风险最低的改法是"把 c.skip(n) 换成字段读取"，不动块顺序与门控。
  结构：pmxDocument 在 *_count 旁追加容器；顶点 deform 走**平行数组**（保持 pmxVertex 36 字节 POD）

【B. 材质完整消费（example）】PMX 材质字段 → 渲染
  mesh_converter：pmx_material_binding 扩到全字段（flags/specular/ambient/edge_color/edge_scale
                  /sphere_index+mode/toon_flag+index/三条贴图路径）
  preview_app：① 主通道 PS 用 hemisphere 环境 + 双向光 + Blinn-Phong 高光 + gamma
               ② sphere 贴图（sph/spa）按 mode 乘算/加算/追加UV
               ③ toon：外部纹理 → 采样 t2 相乘；内置 0..9 → 解析式卡通阶梯近似
               ④ 描边：独立管线（外扩 + 剔除正面 + edge_color），在主通道**之前**绘制

【C. rhi 多贴图绑定（rhi）】一张材质 3 张贴图
  现状：dx12_command::bind_graphics_texture 忽略 slot，把根参数表指向"该纹理自己的 1 槽堆"
        ⇒ 一次只能有 1 张贴图可见（t1/t2 无从绑定）
  改后：新增 resources.h 虚函数（**带默认实现**，默认 = 循环调旧接口 ⇒ 现有后端零改动）：
        virtual void bind_graphics_texture_table(uint32_t start_slot, texture* const* texs, uint32_t count)
          · GL：默认实现即可（glActiveTexture(GL_TEXTURE0+i) 逐槽绑）
          · DX12：override —— 设备级共享 SRV 表堆（容量 64），把 N 张纹理各自的 SRV
            用 CopyDescriptorsSimple 拷到连续槽位，再 SetGraphicsRootDescriptorTable 一次指向表首
  根签名：SRV 表数量由着色器反射的 textures 总数决定（HLSL 声明 t0/t1/t2 ⇒ 自动 = 3）

【D. 方向键平移（example）】正交投影下"移动" = 屏幕空间平移
  cam_state{ yaw, pitch, zoom, pan:vec2 }
  rebuild_transformed: v.position = (rot*local + lay.offset) * zoom + vec3(pan, 0)
  ←→ 改 pan.x、↑↓ 改 pan.y（每帧固定步长，Shift ×4），pan 钳 ±1.5 NDC

【E. 全局光照（example）】着色器内，两后端数值严格一致
  ambient = mix(ground, sky, n.y*0.5+0.5) * hemi_strength          // 半球环境光
  key     = max(dot(n, L_key), 0)  * key_color                      // 主光
  fill    = max(dot(n, L_fill), 0) * fill_color                     // 补光（消背光死黑）
  spec    = pow(max(dot(n, H), 0), shininess) * specular_strength   // Blinn-Phong
  color   = albedo * (ambient*(0.35 + 0.65*mat_ambient) + key + fill) + albedo.rgb*spec
  out     = pow(saturate(color), 1/2.2)                             // gamma 校正（头号修复）
```

**分工边界：**

1. **PMX 语义归 engine**：结构定义、解析、`byte_size()`、手册全部在 `engine/asset/model/**`。**engine 模型层零 rhi 依赖**口径不破。
2. **贴图路径解析与解码仍归 engine**（T9 已定，D11/D7 不变）；example 只做上传/绑定/采样。
3. **rhi 只增不改**：新增虚函数带默认实现；`device.h`/`types.h` 零改动；现有三个调用方（`ui_canvas_bridge.cpp`、`rhi_ui_renderer.cpp`、`preview_app.cpp` 旧路径）行为逐位不变。
4. **渲染决策归 example**：材质参数怎么用、描边怎么画、光照怎么配、平移怎么做，全在 `examples/云杼/模型预览/**`。
5. **不引入 MVP uniform**：保持 T9 D18 的"CPU 侧变换到 NDC"架构。平移只是给 NDC 坐标加一个偏移量，不碰矩阵链路、不碰 DX12 根签名可见性。

## 3. 文件清单与改动面

```text
【engine · PMX 数据入库】
include/engine/asset/model/pmx_model.h
  — +pmxVertexDeform{ type, bones[4], weights[4], sdef_c/r0/r1 }（平行数组元素）
  — pmxDocument +add_uv_count:uint8 / add_uv:vector<float>（扁平，stride = adduv*4）
                  +vertex_deforms:vector<pmxVertexDeform>
                  +bones:vector<pmxBone>（含 pmxBoneIk / pmxBoneIkLink）
                  +morphs:vector<pmxMorph>（含 pmxMorphOffset）
                  +display_frames:vector<pmxDisplayFrame>（含 pmxDisplayElement）
                  +rigid_bodies:vector<pmxRigidBody>
                  +joints:vector<pmxJoint>
                  +soft_bodies:vector<pmxSoftBody>
  — 头注「D13 r1 支持子集写死」段整体改写为 r2 口径（说明现在入库、但仍不驱动动画）
src/engine/asset/model/pmx_model.cpp
  — parse_core 顶点段：adduv 改为入库；deform 五类型改为读字段（**偏移推进规则不变**）
  — skip_trailing → parse_trailing：逐块由"skip"改"读字段入库"，块顺序/门控/失败语义不变
  — pmxModel::byte_size() 补新容器（容器 size()*sizeof + string size()，行内标量不计）
  — static_assert(sizeof(pmxVertex)==36) 保持不变（deform 走平行数组，不动 pmxVertex）
  — min_stride 预检公式不变（38 + adduv*16 仍成立：步进规则未变）
docs/开发手册/engine/asset/model/pmx_model.md
  — §5.2「r1 支持子集与跳过清单」→「支持清单」（逐段：已入库字段表）
  — §5.5 byte_size 公式 + 新增容器的计法
  — §7 FAQ：「*_count 只是跳过计数，不要当骨骼可用」→ 改为「已入库，但本层不驱动动画」

【rhi · 多贴图绑定】
include/rhi/resources.h
  — +virtual void bind_graphics_texture_table(uint32_t start_slot,
                                               texture* const* texs, uint32_t count)
    **带默认实现**（循环调 bind_graphics_texture(start_slot+i, texs[i])）
    ⇒ 现有所有后端与调用方零改动、行为逐位不变
include/rhi/directx12/dx12_context.h 或 dx12_device.h
  — +共享 SRV 表堆（shader-visible，容量 64）+ 表首 CPU/GPU handle + 访问器
    （现有 m_dsv_heap 先例；不新建每纹理堆）
include/rhi/directx12/dx12_command.h
  — +override bind_graphics_texture_table：CopyDescriptorsSimple 拷 N 个 SRV 到连续槽位
    → SetDescriptorHeaps(表堆) → SetGraphicsRootDescriptorTable(m_srv_table_root_index, 表首)
  — 旧 bind_graphics_texture 保持原样（向后兼容，不动）
include/rhi/opengl/gl_command.h
  — 默认实现已够（glActiveTexture 逐槽）；仅在需要绑定缓存一致性时补 override
include/rhi/directx12/README.md / docs/rhi_dev_log.md
  — 多贴图表小节（堆容量、拷贝成本、与旧单纹理路径的关系）

【example · 材质/贴图/描边消费 + 两处缺陷】
examples/云杼/模型预览/mesh_converter.h
  — pmx_material_binding 扩字段：flags/specular/specular_strength/ambient/edge_color/edge_scale
    /sphere_index/sphere_mode/toon_flag/toon_index/sphere_path/toon_path
examples/云杼/模型预览/mesh_converter.cpp
  — build_pmx_material_bindings 填全字段（sphere/toon 路径同样经 resolve_pmx_texture_path）
  — convert(pmxDocument)：**surface_count 钳到剩余索引数**（E6 缺陷 1）+ 零面数材质跳过
  — convert(pmxDocument)：把 add_uv / deform 一并带出（供后续蒙皮扩展，本轮不消费）
examples/云杼/模型预览/preview_app.cpp
  — 着色器双写（GLSL + HLSL 数值严格一致）：半球光 + 双向光 + Blinn-Phong + gamma
  — 主通道 PS 增加 sphere（t1，按 mode 乘算/加算/追加UV）与 toon（t2 采样 / 内置阶梯）
  — 新增描边管线（VS 沿法线外扩 + 剔除正面 + edge_color），主通道之前绘制
  — 材质参数传输：GL 走 uniform；DX12 走根常量 b0 的 4 个 float4 槽 + COLOR0..3 插值器
  — draw_range 增加 outline 标记（flags bit4）与材质参数索引
  — **贴图去重修复**（E6 缺陷 2）：收集阶段用本地 map 判重并占位，上传后回填槽位
  — 描边/主通道各自的 PSO 变体（cull_mode front / none）
docs/开发手册/examples/云杼/模型预览.md
  — §6 已知边界 1/4 改写（DX12 深度已补、材质/纹理已上）；补 T9 与本轮章节
  — 新增：贴图链路（base/sphere/toon 三槽）、操控说明（鼠标旋转 + 方向键平移 + Shift 加速）、
    光照口径（半球光参数、gamma 1/2.2）、描边规则（flags bit4）
docs/开发手册/engine/README.md §10.3 — 分工速查表同步（pmx 新增容器与 byte_size）

【计划本身】
docs/compose/plans/2026-10-26-pmx-loading-and-preview-enhance.md — 本文件（不入提交，同 T8/T9 先例）
```

## 4. 关键设计决策（实现不得偏离）

### 4.1 PMX 数据入库（engine）

- **D1 步进规则逐字节不变是硬红线。** 现有 `skip_trailing()` 的块顺序与偏移推进经 mmd-parser 仲裁 + 5 真样本全量走到 EOF delta=0 双重验证。改造只允许"把 `c.skip(n, ...)` 换成字段读取（读同样 n 字节）"，**禁止**调整块顺序、禁止改动任何条件分支的门控表达式（骨骼标志位判定、IK 链循环、morph 类型偏移表、软体 `version >= 2.05f` 门控）。
- **D2 顶点 deform 走平行数组，pmxVertex 保持 36 字节。** `pmx_model.cpp:60` 的 `static_assert(sizeof(pmxVertex) == 36)` 是既有契约（`byte_size` 整块计的先例），改结构体会连带改动 `min_stride` 预检（`pmx_model.cpp:473`）。改为 `pmxDocument::vertex_deforms`（长度 = vertices.size()，元素 ≈ 72 字节），`pmxVertex` 一字不动。
- **D3 追加 UV 用扁平 float 数组。** `pmxDocument::add_uv`（长度 = vertices × adduv × 4）+ `add_uv_count`（= 头部 `globals[1]`）。adduv = 0 时容器为空，零内存成本。
- **D4 未知 deform 类型仍是完全错误。** 现状 `default: parse_error`（`pmx_model.cpp:506-512`）保持不变——无法推进偏移就不能安全继续。
- **D5 尾部块的失败语义不变。** 任一尾部块读失败 → `cursor.err` 置位 → 调用方 `_war` 后停走保已解析内容（`parse_pmx` 的 `pmx_model.cpp:1040-1047`）。入库改造**不得**把"尾部块失败"升级为整体失败。
- **D6 结构尽量 POD 化。** 骨骼/morph/刚体/关节/软体内部用 `std::array` 而非嵌套 vector（IK 链与 morph 偏移、显示枠元素、软体锚定/顶点针是天然变长，允许 vector）。`byte_size()` 逐容器按 `size()*sizeof(element)` 计，string 按 `size()`。
- **D7 材质 morph 的 112 字节参数原样存 `std::array<float,28>`**，不解释语义（与 `pmxMaterial::meta` 同口径：不解释原文）。

### 4.2 rhi 多贴图绑定

- **D8 新接口带默认实现，是"只增不改"的关键。** `resources.h` 新增 `bind_graphics_texture_table`，**非纯虚**，默认体 = 循环调用既有 `bind_graphics_texture(start_slot+i, texs[i])`。⇒ ① 现有调用方零改动；② GL 后端不写 override 也正确（GL 每槽独立 texture unit）；③ 只有 DX12 需要 override。这是对 T9 "resources.h 零改动"约束（E8 已推翻）的**最小化落地**。
- **D9 DX12 用设备级共享 SRV 表堆，容量 64。** 不复用每纹理各自的 1 槽堆（无法连续），也不新建每 draw 的堆（泄漏风险）。表堆在上下文/设备初始化时建一次，shutdown 释放。每 draw 用 `CopyDescriptorsSimple(count, 表首CPU+start_slot, 源CPU)` 拷贝（N ≤ 3，成本可忽略）。
- **D10 根签名 SRV 数量由反射自动决定。** `dx12_pipeline.h:100-106` 已按 `refl->textures` 总数算 `srv_count`；HLSL 声明 t0/t1/t2 ⇒ srv_count = 3，**无需改根签名构建逻辑**。
- **D11 采样器复用静态 s0。** 三张贴图共用 `register(s0)`（线性过滤 + CLAMP），不新增静态采样器。
- **D12 DX12 的材质参数仍走 b0 根常量 + 插值器。** b0 可见性 = VERTEX（`dx12_pipeline.h:97`，D2 约束不得动）⇒ 参数在 VS 写入 `COLOR0..COLOR3`，PS 从插值器读。4 个 float4 槽分配：
  `u_params[0] = (diffuse.rgb, diffuse.a)`、`u_params[1] = (ambient.rgb, specular_strength)`、
  `u_params[2] = (specular.rgb, sphere_mode)`、`u_params[3] = (edge_scale, aspect, toon_flag, toon_index)`。
  描边管线是**独立 pipeline + 独立根签名**，其 b0 槽位分配独立（`[0] = edge_color`、`[1] = (edge_scale, aspect, 0, 0)`），不与主通道抢槽。

### 4.3 example 材质 / 贴图 / 描边消费

- **D13 surface_count 必须钳位（E6 缺陷 1）。** `convert(pmxDocument)` 里 `sm.index_count = min(surface_count, indices.size() - index_cursor)`，并把 `index_cursor` 钳到 `indices.size()`。解析器只对"面数和 ≠ 索引数"发 `_war` 仍返回成功（`pmx_model.cpp:670-672`），所以**必须**在消费侧兜底，否则 `draw_indexed` 读出索引缓冲末尾。
- **D14 贴图去重必须在收集阶段生效（E6 缺陷 2）。** 现状 `path_to_slot.count(...)`（`preview_app.cpp:890`）判重时表恒空，因为表要到 L921 上传循环才填。改为收集阶段用本地 `std::unordered_map<std::string, size_t>`（path → requests 下标）判重，上传后**同时**回填 `path_to_slot` 与每个 request 的槽位。
- **D15 三槽语义固定：t0 = base、t1 = sphere、t2 = toon。** 任一槽缺失时绑 1×1 白纹理（T9 D15 先例：单一路径、无分支、DX12 少 PSO 变体）。sphere/toon 的"有无"由 `u_params[2].w`（sphere_mode）与 `u_params[3].z`（toon_flag）判定。
- **D16 sphere 三种 mode。** 0=关、1=乘算（`albedo *= sph.rgb`）、2=加算（`albedo += sph.rgb`）、3=追加 UV（用 add_uv[0].xy 采样，add_uv 缺失时退化为普通 uv）。UV 采样口径与 base 一致（不翻转，T9 D10）。
- **D17 toon 两种来源。** `toon_flag == 0` ⇒ 外部纹理（t2 采样后与颜色相乘）；`toon_flag == 1` ⇒ 内置 0..9，**本轮用解析式卡通阶梯近似**（`toon = step(threshold, N·L)` 分档，内置 0..9 的官方贴图不随引擎分发）。手册如实标注该近似。
- **D18 描边是独立第二遍，主通道之前绘制。** 独立管线：VS 沿法线在 NDC 空间外扩 `edge_scale × k_outline_px / 视口高度 × 2`（含宽高比修正），FS 输出 `edge_color`；光栅态 **剔除正面**（cull front）、深度测试开、深度写开。只有 `flags bit4`（`0x10`）置位的材质产生描边 draw_range。GL 侧需要独立 gl program；DX12 侧独立 PSO 变体。
- **D19 双面/半透明边界如实标注。** 现状 pipeline 恒 `cull_mode::none`（`preview_app.cpp:796`）⇒ PMX `flags bit0`（双面）已被"恒双面"覆盖，本轮**不**按 bit0 分 PSO（避免 PSO 爆炸）。半透明（`diffuse.a < 1`）仍走 alpha cutoff `0.5`，真 alpha 混合不做（DX12 blend 只能进 PSO，T9 D16/D17 口径延续）。
- **D20 材质参数的 GL 通道。** GL 侧新增 uniform：`u_ambient`(vec3)、`u_specular`(vec3)、`u_specular_strength`(float)、`u_edge_color`(vec4)、`u_edge_scale`(float)、`u_sphere_mode`(int)、`u_toon_mode`(int)。逐 draw 用 `glProgramUniform*` 直写（`u_diffuse` 现有先例）。

### 4.4 方向键平移（E1）

- **D21 pan 加进 cam_state，只改一行几何真源。** `rebuild_transformed` 的 `v.position`（`preview_app.cpp:392`）改为 `(rot*local + lay.offset) * cam.zoom + glm::vec3(cam.pan, 0.0f)`。法线不受平移影响。
- **D22 键位：←→ 改 pan.x、↑↓ 改 pan.y；键盘旋转取消。** 现有 `on_key_down`/`on_key_up` 的 `SDLK_LEFT/RIGHT/UP/DOWN` 分支保留（只换动作），**必须在同一个回调内**（`sdl2::event_dispatcher` 每事件类型只有一个槽，`preview_app.cpp:1007-1008` 已记教训）。旋转只由鼠标左键拖动负责（`on_mouse_motion` 现有逻辑不动）。
- **D23 Shift 加速用现成 API，不用 keycode 混 scancode。** 帧循环里读 `win::keyboard::is_shift_pressed()`（`include/rhi/window/input.h:27`）。⚠️ **禁止**把 `win::keyboard::is_pressed` 与 keycode 混用（该表按 scancode 写、`keys[512]` 守卫会静默返回 false）。
- **D24 平移步长与钳位。** 每帧固定步长（延续 T9 D18 "固定步长非时间步长"口径），`k_key_pan_step = 0.02f` NDC/帧，Shift × 4；`pan` 钳 `[-1.5, 1.5]`（防模型被推出视野后找不回来）。`clamp_cam` 增加 pan 钳位。

### 4.5 全局光照（E2）

- **D25 gamma 是头号修复，先做。** 全链路无 sRGB 编码（DX12 交换链 `R8G8B8A8_UNORM`、管线 `r8g8b8a8_unorm`、GL 无 `GL_FRAMEBUFFER_SRGB`）⇒ 线性值直接上屏。两后端片元末尾统一 `pow(saturate(color), 1.0/2.2)`。**不改**交换链格式、**不改**纹理格式（改格式要动 DX12 交换链与 GL 属性，风险远大于收益）。
- **D26 半球环境光取代常数 0.30。** `ambient = mix(ground, sky, n.y*0.5+0.5) * hemi_strength`，参数写死进着色器（`sky = (0.42,0.48,0.58)`、`ground = (0.22,0.20,0.18)`、`hemi_strength = 0.55`，实现时可微调但**两后端必须同值**）。
- **D27 主光 + 补光消背光死黑。** 主光沿用现方向 `normalize(0.35, 0.65, 0.65)`、强度 0.75；补光 `normalize(-0.45, -0.25, -0.55)`、强度 0.30、颜色略偏冷。两光都是方向光（无位置），法线随相机旋转 ⇒ 补光保证任何角度都不至于只剩环境项。
- **D28 材质 ambient 参与暗部。** `ambient_term = hemi * (0.35 + 0.65 * mat_ambient)`。PMX 材质 `ambient` 已解析（`pmx_model.h:103`），本轮经 `pmx_material_binding` 送进着色器。
- **D29 Blinn-Phong 高光。** `spec = pow(max(dot(n, normalize(L_key + V)), 0), 32) * specular_strength`；`V` 取常量 `(0,0,1)`（相机沿 +Z 看，正交投影下视线方向恒定）。高光乘 `mat_specular` 色。
- **D30 背景色不动（18/255）。** 保持 T9 冒烟证据口径（"模型着色恒亮于背景 ⇒ 非纯白非背景"）。gamma 后模型变亮，对比度反而更好；若用户复核认为背景仍太暗，单独调 `k_bg_rgb`（不属本轮硬要求）。

## 5. 硬约束（实现时不可违反）

1. **`include/rhi/device.h`、`include/rhi/types.h` 零改动**；`include/rhi/resources.h` **只允许新增一个带默认实现的虚函数**（E8），不得改动既有声明签名。
2. **新增虚函数必须带默认实现**，`ui_canvas_bridge.cpp`、`rhi_ui_renderer.cpp` 与 `preview_app.cpp` 既有单纹理路径**行为逐位不变**（回归判据）。
3. **engine 模型层零 rhi 依赖**：`grep -r "rhi/" src/engine/asset/model/` 必须无匹配。
4. **PMX 步进规则逐字节不变**（D1）：改后必须仍能对 5 个真样本走到 EOF `delta = 0`。
5. **`pmxVertex` 保持 36 字节**（D2），`static_assert` 不得放宽。
6. **两后端着色器数值严格一致**：GLSL 与 HLSL 的光照常数、gamma、描边外扩系数必须同值；任何单侧改动都是缺陷。
7. **不引入 MVP uniform、不动 DX12 根签名可见性**（b0 恒 VERTEX）。
8. **贴图解码禁止 `stbi_load(filename)`**（中文路径必挂）；继续 `file::read_bytes` + `stbi_load_from_memory`。
9. **fixture 只读、`tests/**` 零改动、`examples/云杼/` 四份初稿零改动、`main.cpp` 零改动**。
10. **串行构建**（MSVC 并行易爆内存）；**git 零写操作**（提交统一归收尾批次）。
11. **只允许运行 `模型预览.exe` 的 `--list` / `--smoke`**；禁止 ctest 全量、禁止运行其它 example、禁止长时交互 UI。
12. **构建目录必须用现有 `build`**（E9）；被沙箱/权限拒绝时**申请提权**，不得改目录、不得调完整性级别、不得改 ACL。

## 6. 验收标准

| #  | 验收项 | 判据 | 本轮可判 |
| -- | ------ | ---- | -------- |
| 1 | 串行构建通过 | `cmake --build build --target mylib_engine mylib_rhi model_preview`（及依赖）exit 0，零新警告 | ✅ 可判 |
| 2 | rhi 抽象面只增不改 | `git diff` 中 `device.h`/`types.h` 无 hunk；`resources.h` 仅新增一个带默认实现的虚函数 | ✅ 可判 |
| 3 | 现有调用方零改动 | `ui_canvas_bridge.cpp`、`rhi_ui_renderer.cpp` 无 hunk | ✅ 可判 |
| 4 | engine 零 rhi 依赖 | `grep -r "rhi/" src/engine/asset/model/` 无匹配 | ✅ 可判 |
| 5 | PMX 步进未破坏 | 5 个 fixture 全量 `parse_pmx` 成功，且末尾偏移 == 文件大小（`delta = 0`） | ✅ 可判（需一次性离线核对） |
| 6 | 数据入库完整 | 主模型 `bone_count == bones.size()`、`morph_count == morphs.size()`、`rigid_body_count`/`joint_count`/`display_frame_count`/`soft_body_count` 同理；`vertex_deforms.size() == vertices.size()` | ✅ 可判 |
| 7 | byte_size 与手册一致 | 手册 §5.5 公式与实现逐项对齐；`byte_size()` 非零且随入库容器增长 | ✅ 可判 |
| 8 | surface_count 钳位生效 | 构造/选取面数和 > 索引数的样本，`draw_indexed` 不越界（debug layer 零 ERROR 或 GL 无异常） | ✅ 可判 |
| 9 | 贴图去重生效 | 主模型日志「待加载贴图数」≤ 纹理表条数（不再是 24），「贴图就绪」与之匹配 | ✅ 可判 |
| 10 | 三贴图绑定两后端可用 | `--smoke gl` / `--smoke dx12` exit 0，日志无纹理绑定错误；DX12 debug layer 零 ERROR | ✅ 部分可判 |
| 11 | 方向键平移可用 | 静态核对：`cam_state.pan` 进 `rebuild_transformed`、键位映射正确、Shift 加速与钳位到位；**实机手感需人工** | ❌ 需人工 |
| 12 | 光照不暗、不过曝 | GL 末帧 BMP 可读出：暗部非纯黑、亮部非纯白；DX12 观感人工复核 | ✅ 部分可判 |
| 13 | 描边可见 | GL 末帧 BMP 可见描边轮廓（对 flags bit4 材质）；DX12 人工复核 | ✅ 部分可判 |
| 14 | 两后端观感一致 | 光照、贴图朝向、描边在两后端一致 | ❌ 需人工 |
| 15 | 手册同步 | `pmx_model.md` §5.2/§5.5/§7、`模型预览.md` §6 + 新增章节、`engine/README.md` §10.3 全部更新 | ✅ 可判 |

> **E7 说明**：`exit 0` + 日志零 `_err` + DX12 debug layer 零 ERROR 是可自动化的部分；**观感正确性（暗部、描边、贴图是否颠倒）必须用户人工复核**。GL 冒烟会输出末帧 BMP（`capture_gl_bmp`），作为可读证据。

## 7. 任务拆解与路线

**路线 1（共享模块 + 单一最终质量轮）**：全部任务交叉依赖 `preview_app.cpp` 与同一套着色器，共用一个最终质量轮。

串行顺序（T2 是 T3 的前置，T1 与 T2 互不依赖可先跑）：

| 任务 | 内容 | 依赖 |
| ---- | ---- | ---- |
| **T1** | engine：PMX 数据入库（顶点 deform/addUV、骨骼/IK、morph、显示枠、刚体、关节、软体）+ `byte_size` + `pmx_model.md` | 无 |
| **T2** | rhi：`bind_graphics_texture_table` 默认实现 + DX12 共享 SRV 表堆 + README/dev_log | 无 |
| **T3** | example：材质绑定表扩字段 + 三槽贴图消费 + sphere/toon + **描边第二遍** + 两处缺陷修复 | T1、T2 |
| **T4** | example：方向键平移（`cam_state.pan` + 键位 + Shift + 钳位） | T3（同文件） |
| **T5** | example：全局光照（gamma + 半球光 + 主/补光 + Blinn-Phong + 材质 ambient） | T4（同文件） |
| **T6** | 收口：手册同步（`模型预览.md` 重写过期章节 + `engine/README.md`）、构建、`--smoke` 回归、截图取证 | T1–T5 |
| **q** | 最终质量轮：只读全量验收，逐条比对 §6 | T1–T6 |

检查点路径：`{系统临时目录}/dsh-checkpoints/`，文件名 `<任务号>-<任务名>-<轮次>.md`（任务名 ASCII）。
例：`T1-pmx-parse-store-实现轮.md`、`T3-material-outline-实现轮.md`、`Q-final-质量轮.md`。

## 8. 已知风险（如实标注，不阻塞）

1. **DX12 共享 SRV 表堆是新的资源生命周期**：表堆在设备/上下文初始化建、shutdown 释放。若放置位置与既有 `m_dsv_heap`（`dx12_context.h:973-981`）冲突，退回"设备级持有"方案。**必须**在 `end_ui_render_pass` 后确认没有悬垂的 descriptor 引用。
2. **`CopyDescriptorsSimple` 每 draw 一次**：N ≤ 3，成本可忽略；但若将来材质数暴涨导致逐 draw 拷贝成为热点，退路是"按 (t0,t1,t2) 三元组缓存表槽"（本轮不做，手册标注）。
3. **描边在 NDC 空间外扩是近似**：法线已在相机空间，NDC 外扩与真正的视图空间外扩在极端透视/大 FOV 下会有差异。当前正交投影下误差小；手册如实标注为近似。
4. **内置 toon 0..9 无官方贴图**（不随引擎分发）⇒ 解析式阶梯近似，观感与 MMD 有差距。手册标注。
5. **PMX 入库会显著抬高 `byte_size()`**：`vertex_deforms` 每顶点 ~72 字节，58927 顶点 ≈ 4.2 MB。分发器的缓存预算若按 `byte_size` 卡阈值，需复核是否会因此频繁驱逐。**手册必须标注该量级变化**。
6. **软体（2.1）无真样本**（`CONTEXT.md:20` 已挂账）：降级路径已验证优雅，但"入库字段正确"无法用现有 fixture 证明。本轮实现按规格读，**验收时如实标注"未用真样本验证"**。
7. **`enable_depth_test` 在 DX12 适配器是空转**（T9 §8.7 遗留，`dx12_window_adapter.h:40`）——本轮不修，描边与主通道都直接走 rhi 命令侧。
8. **半透明材质（`diffuse.a < 1`）仍走 cutoff 0.5**，不是真混合。MMD 的半透明观感本轮达不到，手册标注。
9. **方向键平移与鼠标旋转共用 `cam_dirty`**：每帧全量 memcpy 重写顶点缓冲（`preview_app.cpp:1106-1116`）。连续按方向键时每帧都 dirty ⇒ CPU 变换成为热点。58927 顶点规模实测可接受（T9 结论）；若卡顿，退路是"降频重算"（本轮不做）。
10. **两后端着色器手工同步**：GLSL 与 HLSL 各一份内嵌字符串，**没有**共享 include。任何光照改动必须双写并逐常数核对，否则 `--smoke gl` / `--smoke dx12` 出图不一致。这是本计划最易出错的地方。
