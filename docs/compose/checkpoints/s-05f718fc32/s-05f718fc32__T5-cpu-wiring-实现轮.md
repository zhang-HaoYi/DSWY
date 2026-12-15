# T5-cpu-wiring-实现轮

生成时间：2026-12-10T12:23:05.597Z
> 会话：s-05f718fc32

## 本轮目标
T5 CPU 侧接线：纹理 7→9、ensure_gpu_pipeline 第七步与 LDS 降级、stereo_depth_gpu 两次 census dispatch 与正反向 binding、census_enabled 开关与唯一性阈值分开给、shutdown 全路径释放、[depth-timing] 增 census/match 字段；并闭环 T4 挂账 C2（census_enabled=false 与 HEAD 输出逐像素容差 0 的实跑用例）。

## 变更文件
- include/CV/camera/stereo_camera.h：stereo_depth_params 新增 census_enabled(默认 true) 与 census_uniqueness_ratio(默认 20)；新增 m_census_dispatcher、m_left_census_tex/m_right_census_tex、m_gpu_census_shader_active/m_gpu_lds_census_blocked、census 计时成员；新增受控友元 stereo_c2_test_access 供 C2 用例驱动私有 GPU 管线；ensure_gpu_pipeline 签名加 census_enabled 参数。
- src/CV/camera/stereo_camera.cpp：ensure_depth_textures 快路径/重建/校验 7→9 张（两张 rg32ui census 图）；stereo_depth_gpu 在 match 前加左右两次 k_stereo_census_glsl dispatch（binding 0=src/1=census，push=[w,h]）与 census 段计时；SAD 路径 3 binding 原样保留，Census 路径 4 binding（正向 0=left/1=right/2=right_census/3=disp，反向 0=right/1=left/2=left_census/3=disp）按 T4 着色器源码核实；唯一性阈值按实现分开（SAD 用 p.uniqueness_ratio 默认 5，Census 用 p.census_uniqueness_ratio 默认 20=margin 2 位）；ensure_gpu_pipeline 加步2.5/7 LDS 判定（21536 B 实测阈值、16384 B 规范下限、0 按 32768 兜底）、步7/7 census dispatcher 编译、运行期开关切换就地重编译主着色器；shutdown_gpu_pipeline 释放全部新资源；[depth-timing] 日志增 census= 字段且 match= 仅含主匹配段。
- tests/cv/test_cv_stereo_c2_fallback.cpp（新建）：两用例——off_mode_matches_head_pixel_exact 用固定 seed 合成左右目驱动 OFF 模式，再独立复刻 HEAD 的 SAD+combine+EMA+filterSpeckles 管线，逐像素 32 位位模式比对容差 0；census_path_smoke_realrun 验证 census_enabled=true 实跑产出有效视差。
- tests/cv/CMakeLists.txt：注册 test_cv_stereo_c2_fallback 并照 Census 测试范式补链 GLEW/OpenGL、WHOLE_ARCHIVE mylib_rhi_opengl、USE_GLFW、WIN32 下 mylib_rhi_dx12。
- docs/开发手册/cv/camera/stereo_camera.md：§3.2 参数表新增 census_enabled/census_uniqueness_ratio 两行；§5.5 增加 T5 接线表（binding/阈值/纹理/切换）与 LDS 降级判定说明；T1 计时注记更新为含 census= 字段。

## 关键决策
- 用户裁定：① SAD 默认 uniqueness_ratio=5、⑤ Census 默认=20（与本轮 census_uniqueness_ratio=20、margin=2 的 §4 口径一致），在检查点与手册登记。
- binding 以 T4 着色器源码为准：census 预计算 2 binding、Census 主匹配 4 binding（正向 {left,right,right_census,disp}、反向 {right,left,left_census,disp}）；原提示的 {0,1,2,3,4} 是 5 槽设计草案，不采用。
- LDS 阈值按 T4 实测 21536 B 判定（不是方案原设计 25888 B）；16384 B 为 GL 4.3 规范下限，0 上报按 32768 B 兜底。
- off 模式仍创建两张 census 纹理但不 dispatch，使 9 张快路径条件简单、开关切换不触发整批重建；不影响 C2 字节级/输出级一致性。
- C2 取证优先真跑：用独立复刻的 HEAD 管线做输出级逐像素容差 0 断言，而非仅源码级证据。

## 验证方式与结果
构建：cmake -S . -B build 重新配置注册新目标；cmake --build build --config Debug --target mylib_CV 成功；--config Debug --target test_cv_stereo_c2_fallback 成功；--config Release --target mylib_CV test_cv_stereo_c2_fallback test_cv_stereo_depth_census test_cv_stereo_depth 全部成功。构建前确认无活跃 cmake/ninja/msbuild/cl 进程。实跑（RTX 5060 Laptop，GL 4.6 NVIDIA 621.40，LDS 49152 B）：Debug test_cv_stereo_c2_fallback 2/2 PASSED、真空跑 0/2、exit 0；C2 输出级比对 256x192=49152 像素逐像素不一致 0、容差 0；census 路径 49152 点有效 44275、uniqueness_ratio=20；Release 同用例 2/2 PASSED、exit 0。聚焦 ctest -R 'test_cv_(stereo|depth_colormap)' Debug：5 Passed / 1 Disabled / 0 failed / 3.45s。曾误跑全量 ctest -R ^test_cv_ 扫入 test_cv_orb（关键点检测，684 秒），与本轮无关，已改聚焦范围重跑；全量结果亦 13 Passed / 3 Disabled / 0 failed。证据：examples/Robot Control/logs/run7_t5_c2_fallback_realrun.log、run7_t5_c2_release.log、run7_t5_ctest_cv.log、run7_t5_ctest_stereo_focused.log。C9 不变量：未改 Census 着色器头、未改 combine/EMA、未改 num_disparities(96)、未改标定公式、未引入新依赖；off 模式 shader_source=binding/ push 与 HEAD 逐项一致并由输出级实跑钉死。

## 未完成项
- SSBO/5×5 降级着色器未实现：LDS <21536 时 Census 路径当前确定性 CPU 回退（打日志），5×5 降级着色器登记为 T8 前待办；明确降级路径已落地（不是静默错算）。
- 端到端 ≤25ms（C4）未实测：本轮为 CPU 侧接线与输出一致性，未做真机全链路计时；[depth-timing] 已具备 census= 与 match= 字段可供 T7 采集。
- 运行期 census_enabled 切换的就地重编译已实现但未单独写用例；C2 用例分别用独立实例覆盖 off 与 on 两条路径。
- C2 测试为绕开与本用例无关的 atexit 崩溃（shader_loader 静态析构期二次 print 触发 MES::fmt 已析构）在 main 末尾用 std::_Exit 保留真实退出码；该遗留库缺陷不在本轮白名单内，未修改。

## 遗留风险
- LDS 21536 B 超 GL 4.3 规范下限 16384 B，只满足下限的实现 Census 路径走 CPU 回退；真机 49152 B 可跑。
- census_uniqueness_ratio 是 T5 为分开给默认值新增的字段，T6 引入 min_cost_margin 时需明确二者的迁移/兼容口径，避免重复语义。
- off 模式也创建 rg32ui census 纹理，显存较 HEAD 多约 8*w*h 字节（一帧 1280x720 约 7.3MB），T7 需纳入显存评估。
- C2 用例的 HEAD 复刻复用了产品侧 k_stereo_depth_glsl/combine/EMA 字符串常量（T4 已字节护栏钉死为与 HEAD 相同），若将来这些常量被有意修改，复刻需同步更新固定基准。

## 下一步建议
T6 参数结构与灰度开关：在 census_enabled/census_uniqueness_ratio 基础上接入 census_window/refine_window/min_cost_margin 的钳正与三处说明；与本轮的 uniqueness_ratio 分开给口径对齐（① 用 5、⑤ 用 20，⑤ 对应 margin=2）。T8 前补 5×5 LDS 降级着色器或 SSBO 分块、方案 §7 的 3×3 块累加偏差台账、反向护栏判据与遮挡合成场、make_stripes 调用。
