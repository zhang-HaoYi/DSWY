# T8：云杼·「模型预览」目标（engine 交付产物首个 example）设计计划

> **For agentic workers:** 本计划是 T8 的实现定稿依据（2026-10-24 用户画像确认 + 只读调研后落盘）。
> 调研事实来自 examples/ai_cli、yolov8_demo、大庚剑阵、灵枢、脚本管理器与 ui/rhi/engine 三方头文件亲读。
> 实现用 checkbox（`- [ ]`）跟踪；发现与用户画像冲突时停下询问，不得擅自改判。

**Goal:** 在 `examples/云杼/` 下挂载新目标「**模型预览**」：终端 UI（库 ui 终端子分支，只做选择）扫描 exe 旁 `res/models` 下的模型、选择 rhi 后端（auto/dx12/gl），随后开窗显示所选模型的**网格几何**（材质/纹理 r1 不上）。

**范围:** 仅新增 `examples/云杼/**`、`examples/CMakeLists.txt`（+1 行挂载）、`docs/开发手册/examples/云杼/模型预览.md`（手册一篇）；**不触碰** engine 模型层 18 文件、rhi 三头 deprecated 标注、AI/**、engine/core/**、engine/ecs/**、file/**、tests/**（fixture 只读复用）。

**Tech Stack:** C++20、`mylib_ui_terminal`（交互菜单，零链接依赖）、`mylib_engine`（modelDispatcher 懒加载）、rhi（backend_type + create_context_with_fallback + ui_canvas_bridge 八步直绘母本）、SDL2 窗口栈（显示段）、CMake 裸 add_executable。

---

## 1. 已裁决的画像分叉（2026-10-24 用户确认，不得改判）

| # | 分叉 | 裁决 |
|---|---|---|
| E1 | 定位 | 云杼 = engine 交付产物 → 走 engine 原生分支；`examples/云杼/` 现有 4 份 .md 是**初稿无参考价值**，不作依据 |
| E2 | 选择 UI | 库 ui 分支的**终端子分支**（控制台只做选择）；**避免引入 window 子分支重库与 GPU 上下文污染**——`mylib_ui_terminal` 零 target_link_libraries（仅 2 个 TU）实测成立，SDL2/GPU 依赖仅允许出现在显示段 |
| E3 | 流程 | 终端选择（模型+后端）→ 窗口显示；理解确认：终端负责选、窗口负责显 |
| E4 | 后端 | rhi 初始化参数；**非 auto 时须显式传后端字段**。rhi 真实 API 无 "auto/dx12/gl" 字符串 → 本目标内做映射：`"auto"`→`backend_type::none`、`"dx12"`→`directx12`、`"gl"`→`opengl`，经 `create_context_with_fallback()`（auto=Win 下 dx12→gl 回退；dx12 失败回退 gl；gl 不回退；nullptr=失败报错退出） |
| E5 | 显示内容 | 仅网格几何（位置/法线/UV），材质/纹理 r1 不上 |
| E6 | 扫描 | exe 旁 `res/models`（`file::get_executable_path()` 口径），当前支持格式全收：obj/gltf/glb/pmx（fbx/dae 不入菜单——r1 占位 unsupported）；**文件**与**含 .pmx 的目录（组）**混排列出，目录项标注「目录组（N 个模型）」 |

## 2. 概念模型

```text
main.cpp（终端段：mylib_ui_terminal，零 SDL2/GPU）
  ① interactive_menu 列出 res/models 扫描结果（文件+目录组混排，中文名原样）
  ② interactive_menu 选择后端：auto / dx12 / gl（默认 auto，非 auto=显式指定）
  ③ → preview_app::run(model_path, format, backend_str)
       （显示段：SDL2 栈，照 ui_canvas_bridge 八步母本）
       force_register_all() → create_context_with_fallback(映射后枚举)
       sdl2::window → ui_window_adapter → window_manager 注册
       mesh_converter：engine 模型内容 → rhi mesh_data（example 层，见 §4-D3）
       深度 attachment（母本 depth_test=false → T8 开深度，新面）
       循环：绘制网格 + 事件泵；ESC/关窗 → 释放（release 配对）→ 回终端菜单
  循环直至用户退出
```

**分工边界：**

1. 模型解析与缓存 = engine 模型层（`modelDispatcher::acquire/release` **配对契约**逐字遵守；跨帧不缓存裸指针——显示段每次开窗重新 acquire、关窗 release）。
2. 模型层→rhi 的网格**转换器放 example 层**（D11「模型层零 rhi 依赖」钉死，转换器引 rhi 头不得进 `engine/asset/model/**`；rhi/asset 加载器已 deprecated 不用）。
3. 终端段与显示段在同一 exe 内分时使用：先终端后窗口，窗口关闭后回到终端；终端库本体保持零依赖污染（E2）。

## 3. 文件与目录清单（目录↔手册同构）

```text
examples/CMakeLists.txt                        — 仅追加 add_subdirectory(云杼)（其余零改动）
examples/云杼/CMakeLists.txt                   — 新建：add_subdirectory(模型预览)
examples/云杼/模型预览/CMakeLists.txt          — 新建：裸 add_executable 三件套（见 §4-D1）
examples/云杼/模型预览/main.cpp                — 终端段：扫描/双菜单/循环；后端字符串映射表
examples/云杼/模型预览/preview_app.h           — 显示段接口：run(model_path, format, backend_str) → int（0=正常退出）
examples/云杼/模型预览/preview_app.cpp         — SDL2 窗口+桥接八步+深度 attachment+绘制循环+资源释放
examples/云杼/模型预览/mesh_converter.h        — 转换器：模型层内容 → rhi mesh_data（4 形态各一入口）
examples/云杼/模型预览/mesh_converter.cpp      — SoA→交错 vertex、sub_meshes、tangent 补算、（D7 扩展点）节点矩阵
docs/开发手册/examples/云杼/模型预览.md        — 手册一篇（模块定位/依赖/用法/后端口径/已知边界）
```

**res 口径（E6 消费）：** 构建时 POST_BUILD `copy_directory "${CMAKE_SOURCE_DIR}/tests/engine/res" "$<TARGET_FILE_DIR>/res"`（fixture **单一来源**复用 T6 资产：cube.obj、minimal.gltf(+bin)、茜特拉莉_夏日/、芙宁娜/；**不再复制第二份 46MB 入库**）；运行期 `file::get_executable_path()` 定位 exe 旁 `res/models` 扫描。

## 4. 关键设计决策（调研落点，实现不得偏离）

- **D1 CMake（贴 yolov8_demo/大庚剑阵先例）：** 裸 `add_executable`（WIN32 子系统与否贴大庚剑阵先例，终端入口保留控制台）；链 `mylib_ui_terminal mylib_message mylib_engine` + `mylib_ui_core` + WHOLE_ARCHIVE `mylib_ui_sdl2 mylib_ui_rhi` + SDL2 兼容式（SDL2::SDL2 + SDL2main，image/ttf 按门禁需要）+ OpenGL::GL + GLEW::GLEW +（WIN32）d3d12 dxgi dxguid；后端补链 WHOLE_ARCHIVE `mylib_rhi_opengl` +（WIN32）`mylib_rhi_dx12`（符号面补链口径）；门禁 = TARGET SDL2::SDL2 && 三 ui 目标 && OpenGL/GLEW 不满足则 `return()` 跳过本目标（贴 tests/engine r3 配方）；输出 `bin/<配置>/云杼/模型预览`。构建须 `-DMYLIB_BUILD_EXAMPLES=ON`。
- **D2 显示通路 = example 内自写桥接循环（不动 engine 交付面）：** 照 `src/engine/ui_canvas_bridge.cpp` 八步母本（create_shader → render_pass → pipeline_layout → graphics_pipeline → create_buffer/map 上传 → GL 手工 VAO 或 DX12 concrete 路径 → cmd 绘制 → submit）；**与母本的差异仅两处**：① 开深度（depth attachment + depth_test=true，两后端各自实测）；② 顶点数据来自 mesh_converter 而非写死三角形。uiCanvasBridge 本体（写死三角形）**不扩展不复用**，避免动 engine 交付面。
- **D3 转换器（example 层）：** engine SoA `vector<float>` → rhi 交错 `vector<vertex{pos,normal,uv,tangent}>`；tangent 缺省经 `calculate_tangents()` 补算（需 uv；无 uv 的模型置零向量）；四形态入口：`convert(objDocument)`（单 mesh 无 sub_mesh）、`convert(gltfScene)`（**多 primitive 摊平为多 mesh 逐个上传逐个绘制**；material_index 暂不映射）、`convert(pmxDocument)`（材质 `surface_count` → sub_meshes）、`convert(pmxGroupModel)`（各成员逐个转换单独绘制）；索引 u32 统一。
- **D4 gltf 节点矩阵 r1 不应用：** 几何以原始坐标显示（minimal.gltf 的 TRS(1,2,3) 会整体平移——预览可接受）；摊平矩阵列为扩展点写入手册（qf 裁决口径与 pmx_model「骨骼留接口」同款：如实标注不实现）。
- **D5 菜单口径：** 扫描结果按路径字节序升序（确定性，与 pmx 组装配同款）；单文件显示扩展名，目录组显示「目录组（N 个 .pmx）」；扫描为空→提示后退出码非零；fbx/dae 文件不列入（列入也只能 unsupported，干脆不展示，手册注明）。
- **D6 后端映射与失败口径：** 映射表写死在 main.cpp（三键外的值=invalid_argument 直接报错退出）；`create_context_with_fallback` 返回 nullptr → 终端打印失败原因、回菜单重选（不崩）；DX12 已知 P1「纯白」在 ui_renderer overlay 路径，bridge 式直绘已验证正常——但 T8 直绘+深度是新面，两后端须各自实测非纯白。
- **D7 中文路径：** 全链路 `std::u8string` 中转（Q6-OBS-1 教训——MSVC fs::path 窄串陷阱；扫描、菜单、acquire、转换器全适用）；fixture 含两组中文目录（茜特拉莉_夏日/芙宁娜）即行为实证。
- **D8 异常与退出：** 公开链路不抛——acquire 失败（result）打印 message 回菜单；窗口/上下文创建失败同上；正常退出顺序 = 释放 rhi 资源 → release(model*) → shutdown 终端 → exit 0。

## 5. 硬约束（实现时不可违反）

1. engine 模型层 18 文件、rhi 三头 deprecated 标注、AI/**、engine/core/**、engine/ecs/**、file/**、tests/** **零改动**（fixture 只读）；`src/engine/CMakeLists.txt`、根 CMakeLists 零改动；`.gitignore` 零改动。
2. `examples/CMakeLists.txt` 仅 +1 行 `add_subdirectory(云杼)`。
3. 模型层零 rhi 依赖口径不破（转换器在 example 层）；不 include `rhi/asset/{asset_manager,gltf_loader}.h`（deprecated）。
4. `acquire/release` 配对契约逐字（§5.3 口径）；不缓存裸指针跨帧。
5. 终端段零 SDL2/GPU 链接使用（只用 mylib_ui_terminal + message API）；SDL2 栈仅 preview_app.cpp 显示段。
6. MSVC 串行构建；git 零写操作（提交统一归收尾批次）。

## 6. 验收标准

1. `-DMYLIB_BUILD_EXAMPLES=ON` 配置 + 串行构建「模型预览」目标 exit 0（门禁不满足时目标跳过不算失败，但本机全套满足须真实构建）。
2. 运行：终端菜单列出 res/models 全部模型（cube.obj、minimal.gltf、茜特拉莉_夏日（组 5）、芙宁娜（组））；中文名原样显示无乱码。
3. 三档后端各实测一轮：auto（本机 dx12→gl 回退链）、显式 dx12、显式 gl——网格几何上屏非纯白、深度前后遮挡正确、ESC/关窗回菜单、再选模型正常。
4. 四形态渲染实测：cube.obj、minimal.gltf、茜特拉莉_夏日单文件、目录组；中文路径全程正常（D16 延伸实证）。
5. 手册一篇在位，与代码口径一致（后端映射/深度新面/节点矩阵扩展点/扫描口径如实标注）。
6. `git status` 无本目标之外的意外变更；零禁改文件触碰。

## 7. 任务拆解与路线

- 路线 1（模块内共享）：**r7 实现轮 → q7 质量轮（只读独立验收）**；未过走 f7/fa7 修复链。
- r7 结束写检查点 `{TEMP}/dsh-checkpoints/1-model-preview-r7.md`（续用现有序列）；q7 同理。
- 全部通过后并入**收尾批次**（用户已裁决：与模型层任务一起收尾提交；计划文件不入提交——本文件同样不入）。

## 8. 已知风险（如实标注，不阻塞）

1. DX12 直绘+深度 = 新面：P1 纯白问题在 overlay 路径、直绘已验证正常，但 T8 首次开深度 attachment，两后端须实测兜底；失败时降级提示用户切 gl。
2. glb 无独立 fixture（与 gltf 同解析通路）；菜单能列出用户自放的 .glb，仓内不造样本（fixture 属 tests，不为 example 造第二样本——如需另立裁决）。
3. 裸 swapchain 全仓 0 调用点，不首用（D2 钉死走 bridge 母本路径）。
4. 终端 raw mode 与 SDL2 窗口事件泵分时切换若有终端状态残留（按键吞没等），r1 以「关窗后重置终端状态」处理，实测兜底。
