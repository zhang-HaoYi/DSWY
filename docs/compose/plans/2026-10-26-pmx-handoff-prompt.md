# PMX 加载补全 + 模型预览增强 接续提示词

> 交出方：DSH 会话（2026-10-26 23:10）
> 计划文档：`docs/compose/plans/2026-10-26-pmx-loading-and-preview-enhance.md`（含 E1–E9 裁决、D1–D30 决策、§8 风险 10 条）
> **接手前必读**：本文件 + 计划文档。**不要重新做方案探讨，直接实现。**
> 上一轮背景：T9 接续提示词 `docs/compose/plans/2026-10-25-t9-handoff-prompt.md`（DX12 深度 + PMX 贴图，已完成）
> **⚠️ T9 那份文档里有一条会害你的错误指令，见 §7.1 —— 务必先看。**

---

## 0. 一句话现状

上一轮（T9）交付了：DX12 深度遮挡、PMX 主贴图、鼠标拖动旋转 + 滚轮缩放 + 方向键旋转、PMX 目录组横向排布。全部 `--smoke` 通过。

本轮要做的是**五个新目标**（详见计划文档 §7 任务表）：

| 任务 | 内容 |
| ---- | ---- |
| T1 | **engine**：PMX 解析器从"跳过不入库"改为"解析入库"（顶点 deform/addUV、骨骼/IK、morph、显示枠、刚体、关节、软体）+ `byte_size` + 手册 |
| T2 | **rhi**：新增 `bind_graphics_texture_table`（带默认实现的虚函数）+ DX12 共享 SRV 表堆 |
| T3 | **example**：材质绑定表扩全字段 + base/sphere/toon 三槽贴图 + **描边第二遍绘制** + 两处缺陷修复 |
| T4 | **example**：方向键平移（`cam_state.pan` + Shift 加速 + 钳位） |
| T5 | **example**：全局光照（gamma 校正 + 半球环境光 + 主/补光 + Blinn-Phong） |
| T6 | 收口：手册同步、构建、`--smoke` 回归、截图取证 |

**路线 1**：全部任务交叉依赖 `preview_app.cpp` 与同一套着色器，串行执行，末尾**单一最终质量轮**。

**没有未结的崩溃 bug**。T9 的「鼠标一动就 0xC0000005」已定性并消除，见 §1。

---

## 1. T9「鼠标一动就崩」已结案（**不要再查**）

**结论：与本项目代码无关。** 根因是**上一轮把 `build` 目录改成了 Low 完整性级别**，导致 GamePP（GPP64.dll 游戏覆盖层）注入后空帧挂载崩溃。指令地址 `0x0`、栈上 0 帧属本项目 —— 全部由此解释。

**用户已确认恢复正常。** ⇒ T9 接续提示词 §5.5 的三个判决实验（停用 GamePP / 不注册鼠标回调 / 用 T8 版对照）**全部作废，不要做**。T9 那份文档 §7 待办第 1 项「定性与修掉鼠标一动就崩」**已完成，不要接**。

**由此产生的硬纪律（计划 E9）**：
- 继续用现有 `build`（**正常完整性**）。
- **禁止**改构建目录、**禁止** `icacls /setintegritylevel`、**禁止**改 ACL 或取目录所有权。
- 构建被沙箱/权限拒绝时**第一反应是申请提权**（`sandbox_permissions` 最窄够用模式），不是换目录、不是改权限。

---

## 2. 已裁决（用户 2026-10-26 确认，**不得改判**）

| # | 裁决 |
|---|---|
| **E1** | 方向键 = **←→ 水平平移（NDC X）、↑↓ 垂直平移（NDC Y）**；键盘旋转**取消**（旋转只由鼠标左键拖动负责）；Shift 加速。**不做**"↑↓ 前后推进"——当前是 CPU 侧正交投影（无透视除法），前后推进不产生尺寸变化，语义无意义 |
| **E2** | 全局光照 = **gamma 校正 + 主光/半球环境光，参数编译期写死进着色器**。**不引入** tone mapping / IBL / 运行时调参 |
| **E3** | PMX 补全 = **层级一（数据入库）+ 层级二（材质完整消费）**。**不做层级三**：不做骨骼姿态求解、不做 morph 顶点位移应用（动作曲线在 VMD，PMX 不含） |
| **E4** | toon / sphere 贴图 **走 rhi 侧**（用户原话）：扩展 rhi 支持"一次绑定多张纹理"，两后端真采样。**不接受**"仅 GL 真上、DX12 降级" |
| **E5** | **描边本轮做**（第二遍绘制：沿法线外扩 `edge_scale`、剔除正面、用 `edge_color`，仅对 `flags bit4` 材质） |
| **E6** | 两处已知缺陷**纳入本轮**（`surface_count` 钳位、贴图去重失效） |
| **E7** | 验收 = **构建 + `--smoke` 回归 + 截图人工确认**。观感（暗部、描边、贴图朝向）**必须用户复核** |
| **E8** | T9 硬约束"`resources.h` 零改动"**本轮失效**（E4 已推翻）。仍坚持**只增不改**：新虚函数带默认实现，现有调用方行为逐位不变 |
| **E9** | 构建目录用现有 `build`，**禁止**改完整性级别（见 §1） |

---

## 3. 硬约束（违反即缺陷）

1. `include/rhi/device.h`、`include/rhi/types.h` **零改动**；`include/rhi/resources.h` **只允许新增一个带默认实现的虚函数**，不得改既有声明签名。
2. 新增虚函数**必须带默认实现**；`src/engine/ui_canvas_bridge.cpp`、`src/ui_rhi/rhi_ui_renderer.cpp` 与 `preview_app.cpp` 既有单纹理路径**行为逐位不变**。
3. engine 模型层**零 rhi 依赖**：`grep -r "rhi/" src/engine/asset/model/` 必须无匹配。
4. **PMX 步进规则逐字节不变**（计划 D1）：只允许把 `c.skip(n)` 换成读字段，**禁止**调块顺序、**禁止**改门控表达式（骨骼标志位判定、IK 链循环、morph 类型偏移表、软体 `version >= 2.05f`）。
5. **`pmxVertex` 保持 36 字节**（计划 D2）：`pmx_model.cpp:60` 的 `static_assert` 不得放宽。deform 走 `pmxDocument::vertex_deforms` 平行数组。
6. **两后端着色器数值严格一致**：GLSL 与 HLSL 各一份内嵌字符串，**没有共享 include**。光照常数、gamma、描边系数必须同值。
7. **不引入 MVP uniform、不动 DX12 根签名可见性**（b0 恒 `D3D12_SHADER_VISIBILITY_VERTEX`，`dx12_pipeline.h:97`）。
8. **贴图解码禁止 `stbi_load(filename)`**（中文路径必挂）⇒ 继续 `file::read_bytes` + `stbi_load_from_memory`。
9. fixture 只读；`tests/**` 零改动；`examples/云杼/` 四份初稿零改动；**`main.cpp` 零改动**（终端段无需动）。
10. **串行构建**（MSVC 并行易爆内存）；**git 零写操作**（提交统一归收尾批次）。
11. 只允许运行 `模型预览.exe` 的 `--list` / `--smoke`；禁止 ctest 全量、禁止其它 example、禁止长时交互 UI。
12. 构建用现有 `build`（E9）。

---

## 4. 关键代码位置（省你重新调研）

### 4.1 PMX 解析器（engine）

| 文件 | 关键位置 |
| ---- | -------- |
| `include/engine/asset/model/pmx_model.h`（244 行） | `pmxVertex`(L87-94) / `pmxMaterial`(L97-114) / `pmxDocument`(L117-138) / `pmxModel`(L141-159) / `pmxGroupModel`(L162-182) / `parse_pmx`(L190) / `parse_pmx_group`(L199) / `pmxImage`(L212-216) / `resolve_pmx_texture_path`(L227) / `load_pmx_texture`(L240) |
| `src/engine/asset/model/pmx_model.cpp`（1181 行） | 工具 L58-919（`utf16le_to_utf8` L148-183、`cursor_t` L189-330、`hdr_t` L336-346）<br>**`parse_core()` L365-674**（头/顶点/面/纹理/材质）<br>**`skip_trailing()` L685-897**（骨骼 L688-739 / morph L741-802 / 显示枠 L804-828 / 刚体 L830-844 / 关节 L846-860 / 软体 L862-896）<br>`byte_size()` L945-967<br>`parse_pmx()` L997-1059 |
| `src/engine/asset/model/pmx_texture.cpp`（198 行） | 贴图路径解析 + stb 解码（T9 新增，本轮不动） |

**顶点块现状（`parse_core` L481-520）**：只存 pos12 + normal12 + uv8 + edge_scale4 = 36 字节 POD；追加 UV 在 L490-492 按 `adduv*16` **跳过**；deform 五类型在 L493-518 **全部只 skip**。`min_stride = 38 + adduv*16`（L473）——**改造后这个公式仍成立**（步进规则没变）。

**尾部块现状**：每块只做 `c.skip(...)` 步进 + 记 `doc.*_count`。改造 = 把 `skip` 换成字段读取。

### 4.2 预览程序（example）

| 文件 | 关键位置 |
| ---- | -------- |
| `examples/云杼/模型预览/preview_app.cpp`（1298 行，单 TU） | GLSL 着色器 **L188-219**、HLSL **L223-274**<br>`k_bg_rgb=18` L278<br>`draw_range` L280-288<br>`build_merged` L291-310<br>**`cam_state` L317-321**、`clamp_cam` L331-341、键步长 L346-348<br>`mesh_layout` L351-357、`rebuild_transformed` **L376-397**（几何真源在 **L392**）<br>后端映射 `map_backend` L445-450、候选序 L477-496<br>管线创建 L756-769（`cull_mode::none` 在 L796）<br>贴图收集 **L862-895**（去重 bug 在 **L887-893**）、上传 L897-923<br>draw_range→槽位 L928-941<br>GL VAO L943-963<br>事件注册 **L1003-1047**<br>帧循环 L1049-1236、方向键处理 **L1090-1095**、`cam_dirty` 重写 L1106-1116<br>DX12 深度 L1143-1146、贴图转 SRV L1150-1166<br>绘制循环 **L1168-1211**（diffuse 传参 L1183-1209）<br>释放 L1240-1283 |
| `examples/云杼/模型预览/mesh_converter.h`（75 行） | `pmx_material_binding` L59-64、`build_pmx_material_bindings` L71-73 |
| `examples/云杼/模型预览/mesh_converter.cpp`（181 行） | `convert(pmxDocument)` **L110-140**（`surface_count` 越界 bug 在 **L122-134**）<br>`convert(pmxGroupModel)` L143-152<br>`build_pmx_material_bindings` L157-179 |
| `examples/云杼/模型预览/main.cpp`（252 行） | 纯终端菜单，**本轮不动**。`--list` L167-178、`--smoke` L181-202 |

### 4.3 rhi（多贴图扩展）

| 文件 | 关键位置 |
| ---- | -------- |
| `include/rhi/resources.h` | `command_buffer` 虚接口 L257-314；`set_graphics_uniform_matrix4f` L282、`set_graphics_uniform_int` L289、`bind_graphics_texture` L296 —— **新增虚函数插在这里** |
| `include/rhi/directx12/dx12_command.h` | `set_graphics_uniform_matrix4f` L733-739（写 16 个 32bit 根常量）<br>**`set_graphics_uniform_int` L741-748 是空操作**（坑）<br>**`bind_graphics_texture` L750-764**：忽略 slot、指向该纹理自己的 1 槽堆 ⇒ **一次只能 1 张贴图**<br>`begin_ui_render_pass` L779-827（含深度分支）<br>`m_srv_table_root_index` L886 |
| `include/rhi/directx12/dx12_pipeline.h` | `create_root_signature` L74-174：根常量 b0 **L92-98**（`ShaderVisibility = VERTEX` 在 **L97**）；SRV 表 **L100-122**（数量按反射 `refl->textures` 自动算 ⇒ 声明 t0/t1/t2 自动 = 3）；静态采样器 s0 L124-139 |
| `include/rhi/opengl/gl_command.h` | `set_graphics_uniform_matrix4f` L487-495、`set_graphics_uniform_int` L497-504（**GL 是真实现**）、`bind_graphics_texture` L506-517（`glActiveTexture(GL_TEXTURE0+slot)`，有绑定镜像缓存） |

**DX12 多贴图的硬事实**：`bind_graphics_texture` 走 `dx12_tex->get_srv_heap()`（每纹理自带 1 槽堆），`SetGraphicsRootDescriptorTable` 一次只能指向一个连续区 ⇒ 想同时绑 3 张必须用**共享表堆 + CopyDescriptorsSimple 拷到连续槽位**（计划 D9）。

### 4.4 文档

| 文件 | 现状 |
| ---- | ---- |
| `docs/开发手册/engine/asset/model/pmx_model.md`（416 行） | 权威七章式手册。§5.2「r1 支持子集与跳过清单」、§5.5 byte_size、§7 FAQ（L406 现写「`*_count` 只是跳过计数，不要当骨骼可用」——**本轮要改**） |
| `docs/开发手册/examples/云杼/模型预览.md`（123 行） | **严重过期**：L5/L107-109/L114-115 仍写 T8 状态（"材质/纹理 r1 不上"、"DX12 无深度遮挡"），缺整个 T9 章节。**本轮重写** |
| `docs/开发手册/engine/README.md`（571 行） | §10.3 asset 模型层分工速查表（L524-569），需同步 pmx 新容器 |

**写作风格**（照抄既有）：全中文、技术名词保留英文；模块页用 `## 1. 模块定位` / `## 2. 引入方式与依赖` / `## 3. 类结构与状态` / `## 4. API 参考`（`### 4.1` 逐函数）/ `## 5. 行为详解` / `## 6. 验收点对照` / `## 7. 常见问题`；头部三行引用块（模块文件/职责/交叉链接）；正文以表格为主；`> ⚠️` 引用块写死禁令。

---

## 5. 本轮最重要的三条设计决策（实现时最容易走偏）

### 5.1 T1：步进规则逐字节不变是硬红线
现有 `skip_trailing()` 的块顺序与偏移推进，经 mmd-parser（three.js MMDLoader 引用的权威实现）仲裁 + **5 个真样本全量走到 EOF `delta = 0`** 双重验证。改造只允许"把 `c.skip(n, "块名")` 换成字段读取（读同样 n 字节）"。**任何块顺序调整、任何门控表达式改动都会让 delta 归零验证失效**，而你没有第二个验证手段。

具体门控（**一字不改**）：
- 骨骼：`fl & 0x0001`（尾接点是索引 vs 向量）、`fl & 0x0300`（继承块）、`fl & 0x0400`（固定轴）、`fl & 0x0800`（局部轴）、`fl & 0x2000`（外部父 **uint32 4 字节，不是 bidx**）、`fl & 0x0020`（IK）
- morph：类型 0/9 用 `moidx`、1 用 `vidx`、2 用 `bidx`、3-7 用 `vidx`、8 用 `midx` + 113 字节、10 用 `rbidx`
- 显示枠：元素类型 0 用 `bidx`，其余用 `moidx`
- 软体：`if (hi.version >= 2.05f)` 门控

### 5.2 T2：带默认实现是"只增不改"的关键
```cpp
// include/rhi/resources.h —— 非纯虚，默认体循环调旧接口
virtual void bind_graphics_texture_table(uint32_t start_slot,
                                         texture* const* texs, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) bind_graphics_texture(start_slot + i, texs[i]);
}
```
⇒ GL 后端**不用写 override**（GL 每槽独立 texture unit，逐槽绑天然正确）；只有 DX12 需要 override。现有三个调用方零改动、行为逐位不变。这是把"改 rhi"压缩到最小的唯一办法。

DX12 override 要做：设备/上下文建一个 **shader-visible 共享 SRV 表堆（容量 64）** → 每 draw 用 `CopyDescriptorsSimple(count, 表首CPU+start_slot, 源CPU)` 拷 N 个 SRV 到连续槽位 → `SetDescriptorHeaps(表堆)` → `SetGraphicsRootDescriptorTable(m_srv_table_root_index, 表首GPU)`。N ≤ 3，成本可忽略。

### 5.3 T5：暗的头号原因不是缺灯，是无 gamma
全链路**无 sRGB 编码**：DX12 交换链 `R8G8B8A8_UNORM`（`dx12_context.h:988`）、管线 `r8g8b8a8_unorm`（`preview_app.cpp:775/811`）、GL 从未设 `GL_FRAMEBUFFER_SRGB`（全仓 0 命中）⇒ 线性值直接上屏。

**第一步就是片元末尾 `pow(saturate(color), 1.0/2.2)`**，两后端同值。半球光/补光在其后。**不要**改交换链格式或纹理格式（要动 DX12 交换链与 GL 属性，风险远大于收益）。

---

## 6. 两处必须一起修的实打实缺陷（E6）

### 6.1 `surface_count` 不钳到剩余索引数（可越界 draw）
`mesh_converter.cpp:122-134`：`sm.index_count = static_cast<uint32_t>(doc.materials[i].surface_count)`，**不钳**。解析器只对"面数和 ≠ 索引数"发 `_war` 仍返回成功（`pmx_model.cpp:670-672`）⇒ 面数和 > 索引数时 `draw_indexed`（`preview_app.cpp:1210`）读出索引缓冲末尾。

**修法**：`sm.index_count = min(surface_count, indices.size() - index_cursor)`，`index_cursor` 钳到 `indices.size()`。

### 6.2 贴图去重表在收集阶段恒空（重复解码上传）
`preview_app.cpp:887-893`：收集 requests 时用 `path_to_slot.count(b.texture_path)` 判重，但 `path_to_slot` 要到 **L921** 上传循环里才填充 ⇒ 收集阶段永远为空 ⇒ 重复路径重复解码上传。这就是 T9 日志"纹理表 11 项、贴图就绪 24 张"的根因。

**修法**：收集阶段用本地 `std::unordered_map<std::string, size_t>`（path → requests 下标）判重，上传后**同时**回填 `path_to_slot` 与每个 request 的槽位。

---

## 7. 环境陷阱（会浪费很多时间）

### 7.1 ⚠️ T9 文档里有一条会害你的错误指令
T9 接续提示词 `§5.7` 写：

> ~~`build/` 目录若缺 Low 完整性标签 ⇒ CMake configure 会失败（`icacls "build" /setintegritylevel "(OI)(CI)L" /T /C`）~~

**这条是错的，而且是上一轮那次「鼠标一动就崩」的直接原因。** 把 build 改成 Low 完整性会让 GamePP 注入后空帧挂载崩溃。**绝对不要执行**。build 必须是正常完整性（计划 E9）。

### 7.2 崩溃残留进程锁住 exe
崩溃后残留的 `模型预览` 进程**杀不掉**（`拒绝访问`），会累积并锁住 `模型预览.exe` ⇒ 下次链接报 `LNK1104: 无法打开文件 ... 模型预览.exe`。
- 规避：`[System.IO.File]::Move(exe, "oldN.exe")` 之后再 build（**改名可以，删除不行**）
- 残留 exe 需**用户手动删**（或重启）

### 7.3 其它
- **不要短时间批量启动程序**（用户明确反馈过：会卡死、污染环境、干扰复现）。
- 中文路径：所有路径参数走 UTF-8 中转（`std::u8string`），不能用窄 `argv`。
- `T9_DIAG` / `T9_SIMULATE_INPUT` / `T9_NO_DEPTH` 三个诊断开关默认全关；`T9_DIAG=1` 会装 VEH（依赖 `dbghelp`）。**收尾前建议移除或加注释说明是临时件**（T9 §8b.1 遗留）。

---

## 8. 验收判据

### 8.1 构建（串行）
```powershell
cmake --build build --target mylib_engine mylib_rhi model_preview --config Release
```
exit 0，零新警告。若被沙箱/权限拒绝 ⇒ **申请提权**，不改目录、不改完整性级别。

### 8.2 冒烟 8 条（退出码 0 + 日志无 `_err` + DX12 debug layer 零 ERROR）
```powershell
$exe = "build/bin/Release/云杼/模型预览.exe"
$res = "build/bin/Release/云杼/res/models"     # 或 tests/engine/res/models
& $exe --list
& $exe --smoke "$res/cube.obj" gl
& $exe --smoke "$res/cube.obj" dx12
& $exe --smoke "$res/茜特拉莉_夏日/茜特拉莉_夏日.pmx" gl
& $exe --smoke "$res/茜特拉莉_夏日/茜特拉莉_夏日.pmx" dx12
& $exe --smoke "$res/芙宁娜/【芙宁娜】.pmx" gl
& $exe --smoke "$res/芙宁娜/【芙宁娜】.pmx" dx12
& $exe --smoke "$res/茜特拉莉_夏日" gl        # 目录组
& $exe --smoke "$res/茜特拉莉_夏日" dx12
```
退出码语义：2=后端映射错、3=后端不可用、4=acquire 失败、5=无网格、6=rhi 资源/管线失败、7=显示段异常。

**GL 末帧 BMP 必须打开看图复核**：`%TEMP%\model_preview_gl_last.bmp`。

### 8.3 静态判据（计划 §6 全 15 条，摘关键）
| # | 判据 |
|---|---|
| 2 | `device.h`/`types.h` **零 hunk**；`resources.h` 仅新增一个带默认实现的虚函数 |
| 3 | `ui_canvas_bridge.cpp`、`rhi_ui_renderer.cpp` **零 hunk** |
| 4 | `grep -r "rhi/" src/engine/asset/model/` 无匹配 |
| 5 | 5 个 fixture 全量 `parse_pmx` 成功，末尾偏移 == 文件大小（**delta = 0**） |
| 6 | `bone_count == bones.size()`、`morph_count == morphs.size()`、其余 `*_count` 同理；`vertex_deforms.size() == vertices.size()` |
| 9 | 主模型日志「待加载贴图数」≤ 纹理表条数（**不再是 24**） |

### 8.4 必须用户人工复核（E7）
- 方向键平移手感（静态核对无法替代实机点按）
- 暗部是否可辨、是否过曝
- 描边是否合理
- 两后端观感是否一致（光照、贴图朝向、描边）
- sphere / toon 表现是否符合预期

**GL 冒烟会输出末帧 BMP**，可作为可读证据交用户。

### 8.5 已知实测数据（可直接用）
- `茜特拉莉_夏日.pmx`：**材质 24 / 纹理表 11**；纹理表 = `tex\颜.png`, `skin.bmp`, `hair.bmp`, `tex\髮.png`, `tex\目1.png`, `tex\目2.png`, `toon_defo.bmp`, `tex\肌.png`, `tex\体.png`, `tex\sp.png`, `spa\hair_s.bmp`
- `【芙宁娜】.pmx`：**材质 32 / 纹理表 10**
- T9 已实测全部冒烟 exit 0（含 31 张贴图、组排布 `total_w=6.473 gap=0.08 组缩放=0.253`）

---

## 9. 待办清单（按优先级）

| # | 事项 | 说明 |
|---|---|---|
| **1** | **T1 engine PMX 入库** | 计划 §4.1 D1–D7。改后必须重新验证 5 样本 delta=0 |
| **2** | **T2 rhi 多贴图** | 计划 §4.2 D8–D12。默认实现是"只增不改"的关键 |
| **3** | **T3 example 材质/贴图/描边** | 依赖 T1、T2。含两处缺陷修复（§6） |
| **4** | **T4 方向键平移** | 依赖 T3（同文件）。计划 §4.4 D21–D24 |
| **5** | **T5 全局光照** | 依赖 T4（同文件）。计划 §4.5 D25–D30 |
| **6** | **T6 收口** | 手册同步 + 构建 + 冒烟 + 截图 |
| 7 | 最终质量轮 | 只读独立验收子代理，逐条比对计划 §6 |
| 8 | 清理临时件 | T9 遗留诊断代码（VEH / `T9_STAGE` / `T9_SIMULATE_INPUT` / `T9_NO_DEPTH`）+ 崩溃残留 `old*.exe`（需用户手动删） |
| 9 | 收尾提交 | 只暂存本次变更路径；message 概述全部变更 |

---

## 10. 已知风险（如实标注，不阻塞）

1. **DX12 共享 SRV 表堆是新资源生命周期**：若放置位置与既有 `m_dsv_heap`（`dx12_context.h:973-981`，1 descriptor）冲突，退回"设备级持有"方案。**必须**在 `end_ui_render_pass` 后确认无悬垂 descriptor 引用。
2. **`CopyDescriptorsSimple` 每 draw 一次**：N ≤ 3 成本可忽略；若将来成为热点，退路是"按 (t0,t1,t2) 三元组缓存表槽"（本轮不做）。
3. **描边在 NDC 空间外扩是近似**：法线已在相机空间，与真视图空间外扩在极端透视下会有差异。当前正交投影下误差小，手册标注为近似。
4. **内置 toon 0..9 无官方贴图**（不随引擎分发）⇒ 解析式阶梯近似，观感与 MMD 有差距。
5. **PMX 入库显著抬高 `byte_size()`**：`vertex_deforms` 每顶点 ~72 字节，58927 顶点 ≈ **+4.2 MB**。分发器缓存预算若按 `byte_size` 卡阈值，需复核是否频繁驱逐。**手册必须标注该量级变化**。
6. **软体（2.1）无真样本**（`CONTEXT.md:20` 已挂账）：降级路径已验证优雅，但"入库字段正确"**无法用现有 fixture 证明**。验收时如实标注"未用真样本验证"。
7. **半透明材质（`diffuse.a < 1`）仍走 cutoff 0.5**，不是真混合（DX12 blend 只能进 PSO）。MMD 的半透明观感本轮达不到。
8. **方向键平移每帧全量 memcpy 重写顶点缓冲**（`preview_app.cpp:1106-1116`）。连续按时每帧 dirty ⇒ CPU 变换成为热点。58927 顶点实测可接受；若卡顿，退路是"降频重算"（本轮不做）。
9. **`enable_depth_test` 在 DX12 适配器是空转**（`dx12_window_adapter.h:40`，T9 §8.7 遗留）——本轮不修，描边与主通道都直接走 rhi 命令侧。
10. **两后端着色器手工同步是最易出错的地方**：GLSL 与 HLSL 各一份内嵌字符串，无共享 include。任何光照改动必须双写并逐常数核对。

---

## 11. 一句话交接

**没有未结崩溃。** 从 T1（engine PMX 入库）开始，按 T1→T6 串行。三条不能忘：**PMX 步进规则逐字节不变**（D1）、**rhi 新虚函数带默认实现**（D8）、**暗的头号原因是无 gamma 而非缺灯**（D25）。观感类验收必须交用户复核。
