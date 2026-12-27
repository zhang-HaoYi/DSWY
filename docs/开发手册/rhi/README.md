# rhi 分支开发手册

> 适用范围：`include/rhi/` 与 `src/rhi/`  
> 源文件总数：头文件 **141**（`include/rhi/` 下 .h/.hpp）＋ 实现 **13**（`src/rhi/` 下 .cpp，含 dx12/opengl/vulkan 注册 TU）；手册总数：**138** 份（本 README ＋ 137 份分册），覆盖渲染硬件接口、资源、后端、窗口、场景、材质、调试、图形 API 钩子与 WebUI。  
> 手册拆分方案：按源码目录同构拆分；头文件与同名实现合并成册；`fence_wait_counter.cpp` 无同名头文件，单独成册。  
> 计数口径：`include/rhi/` 头文件与分册一一对应，例外两条 —— `include/rhi/directx12/dx12_perf_timeline.h` 暂无独立分册（存量缺口），`fence_wait_counter.md` 是纯实现 TU 分册（无同名头）。`include/rhi/debug/` 现为 **16 头 / 15 册**（R1b 新增 `metrics_timer.h`，R2 新增 `debug_exit_report.h` 与 `debug_hook.h`，后者暂无独立分册，存量缺口）。`include/rhi/hook/` 为 T2 新增 **5 头 / 1 册**（`rhi_hook.md` 合并收录 5 个钩子头）。索引表另有存量缺口：`include/rhi/vulkan/` 的 7 头 / 7 册未登记在 §2 的两张索引表中（本次修复轮只补 `debug/perf_timeline`，不改动其它存量登记面）。

本手册采用无示例体例：只记录源码中可核对的类型、签名、参数、返回值、行为边界和构建信息，不附完整运行示例；
唯一例外是 §5.2 的最小示例（`STANDARDS.md` §6.2 要求分支 README 含「最小开始」与可编译的最小示例）。

## 1. 这个分支是什么

`rhi` 是 DSWY 的渲染硬件接口层。它把图形后端的资源、命令、同步、着色器、窗口、场景、材质、后处理和调试能力收敛到统一接口，应用侧通过 `rhi` 抽象组织渲染逻辑。

分支共同约定：

| 约定 | 说明 |
|---|---|
| 路径 | 手册中的路径均自仓库根开始 |
| 事实来源 | 以 `include/rhi/` 与 `src/rhi/` 的实现为准，源码内 README 仅作背景 |
| 模块边界 | 一个头文件对应一本模块手册；同名 `.cpp` 并入该手册 |
| 示例 | 按无示例体例省略完整示例 |

## 2. 文件清单与归属

### 对外头文件

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| `include/rhi/active_device.h` | [active_device](active_device.md) | 提供 get_active_device、set_active_device、get_active_backend_type 等函数。 |
| `include/rhi/asset/asset_manager.h` | [asset_manager](asset/asset_manager.md) | 定义 asset_handle_base、asset_handle、asset_file_info、scan_result、asset_manager_config 等接口。 |
| `include/rhi/asset/gltf_loader.h` | [gltf_loader](asset/gltf_loader.md) | 定义 gltf_loader、load_result、load_config、glb_header、glb_chunk_header 等接口。 |
| `include/rhi/asset/material_data.h` | [material_data](asset/material_data.md) | 定义 texture_info、material_data 等接口。 |
| `include/rhi/asset/mesh_data.h` | [mesh_data](asset/mesh_data.md) | 定义 vertex、bounding_box、sub_mesh、mesh_data 等接口。 |
| `include/rhi/asset/rhi_asset_tests.h` | [rhi_asset_tests](asset/rhi_asset_tests.md) | 提供 test_scan_res_directory、test_gltf_loader、test_asset_cache、test_mesh_node、test_async_loading 等函数。 |
| `include/rhi/backend_registry.h` | [backend_registry](backend_registry.md) | 定义 reenter_guard、backend_registry、backend_auto_register 等接口。 |
| `include/rhi/buffer_pool.h` | [buffer_pool](buffer_pool.md) | 定义 buffer_pool 等接口。 |
| `include/rhi/command_queue.h` | [command_queue](command_queue.md) | 定义 recorded_command、command_recorder、command_batch、queue_statistics、submitter 等接口。 |
| `include/rhi/compute_shader.h` | [compute_shader](compute_shader.md) | 定义 compute_dispatch_dims、compute_shader_config、compute_result、deferred_submit_result、compute_shader_dispatcher 等接口。 |
| `include/rhi/context.h` | [context](context.md) | 定义 context、context_factory 等接口。 |
| `include/rhi/debug/buffer_inspector.h` | [buffer_inspector](debug/buffer_inspector.md) | 定义 buffer_meta_info、buffer_data_view、buffer_inspector_config、buffer_inspector 等接口。 |
| `include/rhi/debug/debug_device.h` | [debug_device](debug/debug_device.md) | 定义 debug_device 等接口。 |
| `include/rhi/debug/debug_layer.h` | [debug_layer](debug/debug_layer.md) | 定义 debug_context、debug_layer 等接口。 |
| `include/rhi/debug/debug_exit_report.h` | [debug_exit_report](debug/debug_exit_report.md) | R2 新增：退出报告（直接 I/O，不走 message，C6）。定义 exit_report_snapshot、collect_exit_report_snapshot、write_exit_report_once。整头 `#if DSWY_RHI_DEBUG_ENABLE` 包裹。 |
| `include/rhi/debug/debug_hook.h` | [debug_layer](debug/debug_layer.md) | R2 新增：context 包装钩子槽（install/get_context_wrapper）。整头 `#if DSWY_RHI_DEBUG_ENABLE` 包裹；关闭态零符号零串。 |
| `include/rhi/debug/debug_macros.h` | [debug_macros](debug/debug_macros.md) | 兼容壳：实体已迁至 rhi_debug_config.h，只保留 include。 |
| `include/rhi/debug/rhi_debug_config.h` | [rhi_debug_config](debug/rhi_debug_config.md) | 宏层：定义 DSWY_RHI_DEBUG_ENABLE、debug_level、should_log 与 RHI_TRACE/RHI_DEBUG_* 全部宏体。 |
| `include/rhi/debug/metrics_timer.h` | [metrics_timer](debug/metrics_timer.md) | 定义 cpu_timer、frame_time_recorder（纯标准库，零 GL 依赖）。 |
| `include/rhi/debug/perf_timeline.h` | [perf_timeline](debug/perf_timeline.md) | 定义 perf_timeline、timeline_mark、unavailable_perf_timeline 等接口；自有开关 DSWY_PERF_TIMELINE，刻意不做整头 DSWY_RHI_DEBUG_ENABLE 包裹。 |
| `include/rhi/debug/debug_resource.h` | [debug_resource](debug/debug_resource.md) | 定义 resource_tracker、resource_statistics、debug_buffer、debug_texture、debug_sampler 等接口。 |
| `include/rhi/debug/frame_history.h` | [frame_history](debug/frame_history.md) | 定义 frame_data、frame_history、performance_trend 等接口。 |
| `include/rhi/debug/gpu_timer.h` | [gpu_timer](debug/gpu_timer.md) | 定义 gpu_timer、gpu_timer_pool（GL 专用；cpu_timer / frame_time_recorder 已迁至 metrics_timer.h）。 |
| `include/rhi/debug/profiler.h` | [profiler](debug/profiler.md) | 定义 profiler_config、profiler、scoped_frame_timer、scoped_gpu_timer 等接口。 |
| `include/rhi/debug/resource_viewer.h` | [resource_viewer](debug/resource_viewer.md) | 定义 resource_entry、resource_filter、resource_viewer、kind_statistics 等接口。 |
| `include/rhi/debug/statistics.h` | [statistics](debug/statistics.md) | 定义 render_statistics、statistics_collector 等接口。 |
| `include/rhi/debug/texture_preview.h` | [texture_preview](debug/texture_preview.md) | 定义 texture_format_info、texture_meta_info、texture_preview 等接口。 |
| `include/rhi/descriptor_set.h` | [descriptor_set](descriptor_set.md) | 定义 descriptor_binding、descriptor_set_layout_create_info、descriptor_set_layout、descriptor_write、descriptor_copy 等接口。 |
| `include/rhi/device.h` | [device](device.md) | 定义 device_info、device、download_request 等接口。 |
| `include/rhi/directx12/dx12_backend.h` | [dx12_backend](directx12/dx12_backend.md) | 定义 dx12_features 等接口。 |
| `include/rhi/directx12/dx12_command.h` | [dx12_command](directx12/dx12_command.md) | 定义 dx12_command_buffer、dx12_command_pool 等接口。 |
| `include/rhi/directx12/dx12_command_queue.h` | [dx12_command_queue](directx12/dx12_command_queue.md) | 定义 dx12_submitter 等接口。 |
| `include/rhi/directx12/dx12_context.h` | [dx12_context](directx12/dx12_context.md) | 定义 simple_gpu_adapter、dx12_context 等接口。 |
| `include/rhi/directx12/dx12_descriptor_set.h` | [dx12_descriptor_set](directx12/dx12_descriptor_set.md) | 定义 dx12_descriptor_set_layout、dx12_descriptor_set、uav_view_slot、binding_data、dx12_descriptor_pool 等接口。 |
| `include/rhi/directx12/dx12_device.h` | [dx12_device](directx12/dx12_device.md) | 定义 dx12_fence、dx12_semaphore、dx12_render_pass、dx12_framebuffer、dx12_swapchain 等接口。 |
| `include/rhi/directx12/dx12_multi_gpu.h` | [dx12_multi_gpu](directx12/dx12_multi_gpu.md) | 定义 dx12_gpu_adapter、dx12_multi_gpu_enumerator、dx12_explicit_multi_gpu、linked_gpu_group、dx12_gpu_selector 等接口。 |
| `include/rhi/directx12/dx12_pipeline.h` | [dx12_pipeline](directx12/dx12_pipeline.md) | 定义 dx12_pipeline_layout、dx12_graphics_pipeline、dx12_compute_pipeline、byte_blob_view 等接口。 |
| `include/rhi/directx12/dx12_resources.h` | [dx12_resources](directx12/dx12_resources.md) | 定义 dx12_buffer、dx12_texture、dx12_sampler 等接口。 |
| `include/rhi/directx12/dx12_shader.h` | [dx12_shader](directx12/dx12_shader.md) | 定义 runtime、dx12_shader、VSOutput 等接口。 |
| `include/rhi/directx12/dx12_shader_reflection.h` | [dx12_shader_reflection](directx12/dx12_shader_reflection.md) | 定义 dx12_shader_reflector 等接口。 |
| `include/rhi/directx12/dx12_shader_variant.h` | [dx12_shader_variant](directx12/dx12_shader_variant.md) | 定义 dx12_shader_variant_compiler、dx12_shader_variant_cache、VSInput、VSOutput 等接口。 |
| `include/rhi/directx12/dx12_staging_buffer.h` | [dx12_staging_buffer](directx12/dx12_staging_buffer.md) | 定义 staging_buffer_desc、dx12_staging_buffer、dx12_staging_buffer_pool、dx12_buffer_pool、pending_entry 等接口。 |
| `include/rhi/directx12/dx12_texture_staging.h` | [dx12_texture_staging](directx12/dx12_texture_staging.md) | 定义 texture_staging_desc、dx12_texture_view、dx12_texture_staging、dx12_texture_staging_pool 等接口。 |
| `include/rhi/directx12/dx12_utils.h` | [dx12_utils](directx12/dx12_utils.md) | 定义 dx12_utils 等接口。 |
| `include/rhi/directx12/dx12_vram_monitor.h` | [dx12_vram_monitor](directx12/dx12_vram_monitor.md) | 定义 dx12_vram_monitor 等接口。 |
| `include/rhi/error_recovery.h` | [error_recovery](error_recovery.md) | 定义 error_context、recovery_result、error_recovery_manager、error_statistics 等接口。 |
| `include/rhi/event_test.h` | [event_test](event_test.md) | 提供 run_event_test_sdl2、window、run_event_test_glfw、run_event_test、print 等函数。 |
| `include/rhi/force_register_all.h` | [force_register_all](force_register_all.md) | 提供 force_register_all 等函数。 |
| `include/rhi/hook/rhi_hook.h` | [rhi_hook](hook/rhi_hook.md) | T2 新增：present 抓帧钩子公共入口（原子槽 install/get/capture，默认透明、显式安装）。整头 `#if DSWY_RHI_HOOK_ENABLE`。 |
| `include/rhi/hook/rhi_hook_config.h` | [rhi_hook](hook/rhi_hook.md) | T2 新增：编译开关 DSWY_RHI_HOOK_ENABLE（派生自中立头 debug/debug_config.hpp）。 |
| `include/rhi/hook/rhi_hook_types.h` | [rhi_hook](hook/rhi_hook.md) | T2 新增：frame_capture / capture_status 数据形态，复用 rhi::backend_type。 |
| `include/rhi/hook/dx12_present_hook.h` | [rhi_hook](hook/rhi_hook.md) | T2 新增：DX12 present 前抓帧声明（平台 `#if` 门控）。 |
| `include/rhi/hook/gl_present_hook.h` | [rhi_hook](hook/rhi_hook.md) | T2 新增：GL glReadPixels 抓帧声明（平台 `#if` 门控）。 |
| `include/rhi/fp16_env.h` | [fp16_env](fp16_env.md) | 定义 shader_name_hint_guard 等接口。 |
| `include/rhi/sm610_env.h` | [sm610_env](sm610_env.md) | T16：SM 6.10 LinAlg 能力轴开关/可用性缓存/_sm610 标记。 |
| `include/rhi/glfw/event.h` | [event](glfw/event.md) | 定义 event_dispatcher 等接口。 |
| `include/rhi/glfw/glfw_context_manager.h` | [glfw_context_manager](glfw/glfw_context_manager.md) | 定义 rhi_internal_event、glfw_context_manager 等接口。 |
| `include/rhi/glfw/init.h` | [init](glfw/init.md) | 定义 glfw_init 等接口。 |
| `include/rhi/glfw/window.h` | [window](glfw/window.md) | 定义 window 等接口。 |
| `include/rhi/material/material.h` | [material](material/material.md) | 提供 create_materials_from_data、register_materials_from_data、create_default_material_set 等函数。 |
| `include/rhi/material/material_base.h` | [material_base](material/material_base.md) | 定义 material_param_def、material_base 等接口。 |
| `include/rhi/material/material_instance.h` | [material_instance](material/material_instance.md) | 定义 param_override、material_instance 等接口。 |
| `include/rhi/material/material_library.h` | [material_library](material/material_library.md) | 定义 material_entry、material_library、library_stats 等接口。 |
| `include/rhi/material/material_variant.h` | [material_variant](material/material_variant.md) | 定义 material_variant_config、material_variant_manager、material_with_variants 等接口。 |
| `include/rhi/material/pbr_material.h` | [pbr_material](material/pbr_material.md) | 定义 pbr_material 等接口。 |
| `include/rhi/multi_gpu.h` | [multi_gpu](multi_gpu.md) | 定义 gpu_adapter_info、gpu_selection_config、gpu_selection_result、gpu_work_item、multi_gpu_config 等接口。 |
| `include/rhi/opengl/gl_bind_state.h` | [gl_bind_state](opengl/gl_bind_state.md) | 定义 gl_bind_state 等接口。 |
| `include/rhi/opengl/gl_buffer_pool.h` | [gl_buffer_pool](opengl/gl_buffer_pool.md) | 定义 gl_buffer_pool、pending_entry 等接口。 |
| `include/rhi/opengl/gl_command.h` | [gl_command](opengl/gl_command.md) | 定义 gl_command_buffer、gl_command_pool 等接口。 |
| `include/rhi/opengl/gl_context.h` | [gl_context](opengl/gl_context.md) | 定义 gl_context 等接口。 |
| `include/rhi/opengl/gl_descriptor_set.h` | [gl_descriptor_set](opengl/gl_descriptor_set.md) | 定义 gl_descriptor_set_layout、gl_descriptor_set、binding_data、gl_descriptor_pool、gl_descriptor_manager 等接口。 |
| `include/rhi/opengl/gl_device.h` | [gl_device](opengl/gl_device.md) | 定义 gl_fence、gl_semaphore、gl_render_pass、gl_framebuffer、gl_swapchain 等接口。 |
| `include/rhi/opengl/gl_multi_gpu.h` | [gl_multi_gpu](opengl/gl_multi_gpu.md) | 定义 gl_gpu_adapter、gl_multi_gpu_enumerator、gl_explicit_multi_gpu、gl_gpu_selector、gl_compute_pipeline_enhanced 等接口。 |
| `include/rhi/opengl/gl_pipeline.h` | [gl_pipeline](opengl/gl_pipeline.md) | 定义 gl_pipeline_layout、gl_graphics_pipeline、gl_compute_pipeline 等接口。 |
| `include/rhi/opengl/gl_resources.h` | [gl_resources](opengl/gl_resources.md) | 定义 gl_buffer、gl_texture、gl_sampler 等接口。 |
| `include/rhi/opengl/gl_shader.h` | [gl_shader](opengl/gl_shader.md) | 定义 gl_shader 等接口。 |
| `include/rhi/opengl/gl_shader_reflection.h` | [gl_shader_reflection](opengl/gl_shader_reflection.md) | 定义 gl_shader_reflector 等接口。 |
| `include/rhi/opengl/gl_shader_variant.h` | [gl_shader_variant](opengl/gl_shader_variant.md) | 定义 gl_shader_variant_compiler、gl_shader_variant_cache 等接口。 |
| `include/rhi/opengl/gl_submit_executor.h` | [gl_submit_executor](opengl/gl_submit_executor.md) | 定义 gl_submit_executor（GL 唯一执行线程，投递/泵/执行权交接）等接口。 |
| `include/rhi/opengl/gl_utils.h` | [gl_utils](opengl/gl_utils.md) | 定义 gl_utils 等接口。 |
| `include/rhi/opengl/gl_vram_monitor.h` | [gl_vram_monitor](opengl/gl_vram_monitor.md) | 定义 gl_vram_monitor 等接口。 |
| `include/rhi/opengl/glew_init.h` | [glew_init](opengl/glew_init.md) | 定义 glew_manager 等接口。 |
| `include/rhi/opengl/opengl_backend.h` | [opengl_backend](opengl/opengl_backend.md) | 定义 opengl_features 等接口。 |
| `include/rhi/postprocess/bloom.h` | [bloom](postprocess/bloom.md) | 定义 bloom_effect 等接口。 |
| `include/rhi/postprocess/color_correction.h` | [color_correction](postprocess/color_correction.md) | 定义 color_correction_effect 等接口。 |
| `include/rhi/postprocess/effect_chain.h` | [effect_chain](postprocess/effect_chain.md) | 定义 effect_chain 等接口。 |
| `include/rhi/postprocess/fullscreen_quad.h` | [fullscreen_quad](postprocess/fullscreen_quad.md) | 定义 fullscreen_quad 等接口。 |
| `include/rhi/postprocess/post_effect.h` | [post_effect](postprocess/post_effect.md) | 定义 effect_param、post_effect 等接口。 |
| `include/rhi/postprocess/postprocess.h` | [postprocess](postprocess/postprocess.md) | 提供 create_default_chain 等函数。 |
| `include/rhi/postprocess/render_target.h` | [render_target](postprocess/render_target.md) | 定义 render_target、render_target_pool 等接口。 |
| `include/rhi/postprocess/tone_mapping.h` | [tone_mapping](postprocess/tone_mapping.md) | 定义 tone_mapping_effect 等接口。 |
| `include/rhi/resources.h` | [resources](resources.md) | 定义 buffer、texture、sampler、shader、pipeline_layout 等接口。 |
| `include/rhi/rhi.h` | [rhi](rhi.md) | 提供 create_context、create_context_with_fallback 等函数。 |
| `include/rhi/scene/camera_node.h` | [camera_node](scene/camera_node.md) | 定义 frustum_plane、frustum、camera_node 等接口。 |
| `include/rhi/scene/light_node.h` | [light_node](scene/light_node.md) | 定义 shadow_config、light_node、light_contribution、directional_light_node、point_light_node 等接口。 |
| `include/rhi/scene/mesh_node.h` | [mesh_node](scene/mesh_node.md) | 定义 mesh_node、mesh_stats 等接口。 |
| `include/rhi/scene/scene.h` | [scene](scene/scene.md) | 定义 render_queue_item、scene、scene_statistics 等接口。 |
| `include/rhi/scene/scene_node.h` | [scene_node](scene/scene_node.md) | 定义 scene_node 等接口。 |
| `include/rhi/scene/transform_node.h` | [transform_node](scene/transform_node.md) | 定义 transform_node 等接口。 |
| `include/rhi/sdl2/event.h` | [event](sdl2/event.md) | 定义 event_dispatcher 等接口。 |
| `include/rhi/sdl2/init.h` | [init](sdl2/init.md) | 定义 sdl2_init 等接口。 |
| `include/rhi/sdl2/window.h` | [window](sdl2/window.md) | 定义 window 等接口。 |
| `include/rhi/shader_loader.h` | [shader_loader](shader_loader.md) | 定义 shader_load_progress、shader_info、shader_loader_config、shader_load_listener、shader_loader 等接口。 |
| `include/rhi/shader_reflection.h` | [shader_reflection](shader_reflection.md) | 定义 uniform_member、uniform_buffer_info、texture_info、storage_buffer_info、vertex_input_info 等接口。 |
| `include/rhi/shader_validator.h` | [shader_validator](shader_validator.md) | 定义 shader_validation_result、shader_validator 等接口。 |
| `include/rhi/shader_variant.h` | [shader_variant](shader_variant.md) | 定义 shader_keyword、shader_variant_key、shader_variant_definition、shader_variant_compile_result、shader_variant_collection 等接口。 |
| `include/rhi/types.h` | [types](types.md) | 定义 extents2d、extents3d、rect2d、clear_value、vertex_input_attribute 等接口。 |
| `include/rhi/utils/utf8.h` | [utf8](utils/utf8.md) | 提供 utf8_decode_next 等函数。 |
| `include/rhi/webui/bridge/command_bridge.h` | [command_bridge](webui/bridge/command_bridge.md) | 定义 command_bridge 等接口。 |
| `include/rhi/webui/bridge/command_queue.h` | [command_queue](webui/bridge/command_queue.md) | 定义 queued_command、command_queue 等接口。 |
| `include/rhi/webui/core/resource_manager.h` | [resource_manager](webui/core/resource_manager.md) | 定义 resource_info、resource_manager 等接口。 |
| `include/rhi/webui/core/webui_context.h` | [webui_context](webui/core/webui_context.md) | 定义 webui_context 等接口。 |
| `include/rhi/webui/core/webui_device.h` | [webui_device](webui/core/webui_device.md) | 定义 webui_device 等接口。 |
| `include/rhi/webui/core/webui_types.h` | [webui_types](webui/core/webui_types.md) | 定义 handle、buffer_tag、texture_tag、shader_tag、program_tag 等接口。 |
| `include/rhi/webui/http_server.h` | [http_server](webui/http_server.md) | 定义 HttpRequest、HttpResponse、HttpServer 等接口。 |
| `include/rhi/webui/init.h` | [init](webui/init.md) | 定义 WebUIConfig、WebUIManager 等接口。 |
| `include/rhi/webui/protocol/http_server.h` | [http_server](webui/protocol/http_server.md) | 定义 http_request、http_response、http_server 等接口。 |
| `include/rhi/webui/protocol/message.h` | [message](webui/protocol/message.md) | 定义 message_header、message 等接口。 |
| `include/rhi/webui/protocol/websocket_server.h` | [websocket_server](webui/protocol/websocket_server.md) | 定义 ws_frame、websocket_server 等接口。 |
| `include/rhi/webui/resources/webui_buffer.h` | [webui_buffer](webui/resources/webui_buffer.md) | 定义 webui_buffer 等接口。 |
| `include/rhi/webui/resources/webui_texture.h` | [webui_texture](webui/resources/webui_texture.md) | 定义 webui_texture 等接口。 |
| `include/rhi/webui/web_rhi_bridge.h` | [web_rhi_bridge](webui/web_rhi_bridge.md) | 定义 WebRHIResource、WebRHIBridge 等接口。 |
| `include/rhi/webui/websocket_server.h` | [websocket_server](webui/websocket_server.md) | 定义 WebSocketFrame、WebSocketServer 等接口。 |
| `include/rhi/webui/webui_context.h` | [webui_context](webui/webui_context.md) | 定义 webui_context、webui_device 等接口。 |
| `include/rhi/webui/webui_resources.h` | [webui_resources](webui/webui_resources.md) | 定义 webui_buffer、webui_texture、webui_sampler、webui_shader、webui_pipeline_layout 等接口。 |
| `include/rhi/window/context_manager.h` | [context_manager](window/context_manager.md) | 定义 context_create_desc、context_manager 等接口。 |
| `include/rhi/window/event.h` | [event](window/event.md) | 定义 event、window_event、window_resize_event、window_move_event、keyboard_event 等接口。 |
| `include/rhi/window/event_handler.h` | [event_handler](window/event_handler.md) | 定义 event_handler 等接口。 |
| `include/rhi/window/event_manager.h` | [event_manager](window/event_manager.md) | 定义 event_manager、listener_info、mouse_state、keyboard_state 等接口。 |
| `include/rhi/window/input.h` | [input](window/input.md) | 定义 keyboard、mouse 等接口。 |
| `include/rhi/window/rhi_utils.h` | [rhi_utils](window/rhi_utils.md) | 定义 window_attachment 等接口。 |
| `include/rhi/window/window.h` | [window](window/window.md) | 定义 window 等接口。 |

### 实现与构建

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| `src/rhi/CMakeLists.txt` | 构建配置 | 定义 `dswy_rhi` 静态库、依赖和 WebUI 选项；`add_subdirectory(hook)` 创建 `dswy_rhi_hook` |
| `src/rhi/hook/CMakeLists.txt` | 构建配置 | T2 新增：`dswy_add_library(NAME rhi_hook ...)` 独立 STATIC 库，显式链 runtime 三库，无 CV/OpenCV 依赖 |
| `src/rhi/hook/rhi_hook.cpp` | [rhi_hook](hook/rhi_hook.md) | T2 新增：查槽/转发/软失败与默认钩子安装 |
| `src/rhi/hook/rhi_hook_dx12.cpp` | [rhi_hook](hook/rhi_hook.md) | T2 新增：DX12 present 前 CopyTextureRegion → READBACK → Map 抓帧（平台 `#if`） |
| `src/rhi/hook/rhi_hook_gl.cpp` | [rhi_hook](hook/rhi_hook.md) | T2 新增：GL glReadPixels 抓帧（平台 `#if`） |
| `src/rhi/active_device.cpp` | [active_device](active_device.md) | 实现文件，并入对应头文件手册 |
| `src/rhi/event_manager.cpp` | [event_manager](window/event_manager.md) | 实现文件，并入对应头文件手册 |
| `src/rhi/fence_wait_counter.cpp` | [fence_wait_counter](fence_wait_counter.md) | 无同名头文件，单独成册 |
| `src/rhi/shader_loader.cpp` | [shader_loader](shader_loader.md) | 实现文件，并入对应头文件手册 |
| `src/rhi/web_rhi_bridge.cpp` | [web_rhi_bridge](webui/web_rhi_bridge.md) | 实现文件，并入对应头文件手册 |
| `src/rhi/webui/http_server.cpp` | [http_server](webui/protocol/http_server.md) | 实现文件，并入对应头文件手册 |
| `src/rhi/dx12/CMakeLists.txt` | 构建配置 | DirectX12 后端目标 `dswy_rhi_dx12`（源码目录收敛自 src/rhi_dx12） |
| `src/rhi/dx12/dx12_backend_register.cpp` | [dx12_backend](directx12/dx12_backend.md) | DirectX12 后端显式注册 TU |
| `src/rhi/opengl/CMakeLists.txt` | 构建配置 | OpenGL 后端目标 `dswy_rhi_opengl`（源码目录收敛自 src/rhi_opengl） |
| `src/rhi/opengl/gl_backend_register.cpp` | [opengl_backend](opengl/opengl_backend.md) | OpenGL 后端显式注册 TU |
| `src/rhi/vulkan/CMakeLists.txt` | 构建配置 | Vulkan 后端目标 `dswy_rhi_vulkan`（源码目录收敛自 src/rhi_vulkan） |
| `src/rhi/vulkan/vk_backend_register.cpp` | [vk_backend](vulkan/vk_backend.md) | Vulkan 后端显式注册 TU |
| `src/rhi/dx12_agility_exports.cpp` | 构建配置 | Agility SDK 导出符号库 `dswy_rhi_agility_exports` 的 TU |

### 源码内说明文件

| 相对路径 | 性质 |
|---|---|
| `include/rhi/directx12/README.md` | 源码背景说明，不单独成册 |
| `include/rhi/material/README.md` | 源码背景说明，不单独成册 |
| `include/rhi/opengl/README.md` | 源码背景说明，不单独成册 |
| `include/rhi/postprocess/README.md` | 源码背景说明，不单独成册 |
| `include/rhi/README.md` | 源码背景说明，不单独成册 |
| `include/rhi/scene/README.md` | 源码背景说明，不单独成册 |
| `include/rhi/webui/README.md` | 源码背景说明，不单独成册 |

### 本手册文件

| 相对链接 | 内容 |
|---|---|
| [active_device.md](active_device.md) | 提供 get_active_device、set_active_device、get_active_backend_type 等函数。 |
| [asset/asset_manager.md](asset/asset_manager.md) | 定义 asset_handle_base、asset_handle、asset_file_info、scan_result、asset_manager_config 等接口。 |
| [asset/gltf_loader.md](asset/gltf_loader.md) | 定义 gltf_loader、load_result、load_config、glb_header、glb_chunk_header 等接口。 |
| [asset/material_data.md](asset/material_data.md) | 定义 texture_info、material_data 等接口。 |
| [asset/mesh_data.md](asset/mesh_data.md) | 定义 vertex、bounding_box、sub_mesh、mesh_data 等接口。 |
| [asset/rhi_asset_tests.md](asset/rhi_asset_tests.md) | 提供 test_scan_res_directory、test_gltf_loader、test_asset_cache、test_mesh_node、test_async_loading 等函数。 |
| [backend_registry.md](backend_registry.md) | 定义 reenter_guard、backend_registry、backend_auto_register 等接口。 |
| [buffer_pool.md](buffer_pool.md) | 定义 buffer_pool 等接口。 |
| [command_queue.md](command_queue.md) | 定义 recorded_command、command_recorder、command_batch、queue_statistics、submitter 等接口。 |
| [compute_shader.md](compute_shader.md) | 定义 compute_dispatch_dims、compute_shader_config、compute_result、deferred_submit_result、compute_shader_dispatcher 等接口。 |
| [context.md](context.md) | 定义 context、context_factory 等接口。 |
| [debug/buffer_inspector.md](debug/buffer_inspector.md) | 定义 buffer_meta_info、buffer_data_view、buffer_inspector_config、buffer_inspector 等接口。 |
| [debug/debug_device.md](debug/debug_device.md) | 定义 debug_device 等接口。 |
| [debug/debug_layer.md](debug/debug_layer.md) | 定义 debug_context、debug_layer 等接口。 |
| [debug/debug_exit_report.md](debug/debug_exit_report.md) | R2 新增：退出报告（直接 I/O，不走 message，C6）。定义 exit_report_snapshot、collect_exit_report_snapshot、write_exit_report_once。 |
| [debug/debug_macros.md](debug/debug_macros.md) | 兼容壳：实体已迁至 rhi_debug_config.h，只保留 include。 |
| [debug/rhi_debug_config.md](debug/rhi_debug_config.md) | 宏层：定义 DSWY_RHI_DEBUG_ENABLE、debug_level、should_log 与 RHI_TRACE/RHI_DEBUG_* 全部宏体。 |
| [debug/metrics_timer.md](debug/metrics_timer.md) | 定义 cpu_timer、frame_time_recorder（纯标准库，零 GL 依赖）。 |
| [debug/perf_timeline.md](debug/perf_timeline.md) | 定义 perf_timeline、timeline_mark、unavailable_perf_timeline 等接口；自有开关 DSWY_PERF_TIMELINE，刻意不做整头 DSWY_RHI_DEBUG_ENABLE 包裹。 |
| [debug/debug_resource.md](debug/debug_resource.md) | 定义 resource_tracker、resource_statistics、debug_buffer、debug_texture、debug_sampler 等接口。 |
| [debug/frame_history.md](debug/frame_history.md) | 定义 frame_data、frame_history、performance_trend 等接口。 |
| [debug/gpu_timer.md](debug/gpu_timer.md) | 定义 gpu_timer、gpu_timer_pool（GL 专用；cpu_timer / frame_time_recorder 已迁至 metrics_timer.h）。 |
| [debug/profiler.md](debug/profiler.md) | 定义 profiler_config、profiler、scoped_frame_timer、scoped_gpu_timer 等接口。 |
| [debug/resource_viewer.md](debug/resource_viewer.md) | 定义 resource_entry、resource_filter、resource_viewer、kind_statistics 等接口。 |
| [debug/statistics.md](debug/statistics.md) | 定义 render_statistics、statistics_collector 等接口。 |
| [debug/texture_preview.md](debug/texture_preview.md) | 定义 texture_format_info、texture_meta_info、texture_preview 等接口。 |
| [descriptor_set.md](descriptor_set.md) | 定义 descriptor_binding、descriptor_set_layout_create_info、descriptor_set_layout、descriptor_write、descriptor_copy 等接口。 |
| [device.md](device.md) | 定义 device_info、device、download_request 等接口。 |
| [directx12/dx12_backend.md](directx12/dx12_backend.md) | 定义 dx12_features 等接口。 |
| [directx12/dx12_command.md](directx12/dx12_command.md) | 定义 dx12_command_buffer、dx12_command_pool 等接口。 |
| [directx12/dx12_command_queue.md](directx12/dx12_command_queue.md) | 定义 dx12_submitter 等接口。 |
| [directx12/dx12_context.md](directx12/dx12_context.md) | 定义 simple_gpu_adapter、dx12_context 等接口。 |
| [directx12/dx12_descriptor_set.md](directx12/dx12_descriptor_set.md) | 定义 dx12_descriptor_set_layout、dx12_descriptor_set、uav_view_slot、binding_data、dx12_descriptor_pool 等接口。 |
| [directx12/dx12_device.md](directx12/dx12_device.md) | 定义 dx12_fence、dx12_semaphore、dx12_render_pass、dx12_framebuffer、dx12_swapchain 等接口。 |
| [directx12/dx12_multi_gpu.md](directx12/dx12_multi_gpu.md) | 定义 dx12_gpu_adapter、dx12_multi_gpu_enumerator、dx12_explicit_multi_gpu、linked_gpu_group、dx12_gpu_selector 等接口。 |
| [directx12/dx12_pipeline.md](directx12/dx12_pipeline.md) | 定义 dx12_pipeline_layout、dx12_graphics_pipeline、dx12_compute_pipeline、byte_blob_view 等接口。 |
| [directx12/dx12_resources.md](directx12/dx12_resources.md) | 定义 dx12_buffer、dx12_texture、dx12_sampler 等接口。 |
| [directx12/dx12_shader.md](directx12/dx12_shader.md) | 定义 runtime、dx12_shader、VSOutput 等接口。 |
| [directx12/dx12_shader_reflection.md](directx12/dx12_shader_reflection.md) | 定义 dx12_shader_reflector 等接口。 |
| [directx12/dx12_shader_variant.md](directx12/dx12_shader_variant.md) | 定义 dx12_shader_variant_compiler、dx12_shader_variant_cache、VSInput、VSOutput 等接口。 |
| [directx12/dx12_staging_buffer.md](directx12/dx12_staging_buffer.md) | 定义 staging_buffer_desc、dx12_staging_buffer、dx12_staging_buffer_pool、dx12_buffer_pool、pending_entry 等接口。 |
| [directx12/dx12_texture_staging.md](directx12/dx12_texture_staging.md) | 定义 texture_staging_desc、dx12_texture_view、dx12_texture_staging、dx12_texture_staging_pool 等接口。 |
| [directx12/dx12_toolchain.md](directx12/dx12_toolchain.md) | T16：Agility SDK 1.621 + DXC 1.10.2611.19 工具链、运行时分发、SM 6.10 静态准备与能力查询。 |
| [directx12/dx12_utils.md](directx12/dx12_utils.md) | 定义 dx12_utils 等接口。 |
| [directx12/dx12_vram_monitor.md](directx12/dx12_vram_monitor.md) | 定义 dx12_vram_monitor 等接口。 |
| [error_recovery.md](error_recovery.md) | 定义 error_context、recovery_result、error_recovery_manager、error_statistics 等接口。 |
| [event_test.md](event_test.md) | 提供 run_event_test_sdl2、window、run_event_test_glfw、run_event_test、print 等函数。 |
| [force_register_all.md](force_register_all.md) | 提供 force_register_all 等函数。 |
| [fp16_env.md](fp16_env.md) | 定义 shader_name_hint_guard 等接口。 |
| [sm610_env.md](sm610_env.md) | T16：SM 6.10 LinAlg 能力轴开关/可用性缓存。 |
| [hook/rhi_hook.md](hook/rhi_hook.md) | T2 新增：rhi::hook present 抓帧原子槽、DX12/GL/VK 路径、runtime 缓冲所有权与门控。 |
| [glfw/event.md](glfw/event.md) | 定义 event_dispatcher 等接口。 |
| [glfw/glfw_context_manager.md](glfw/glfw_context_manager.md) | 定义 rhi_internal_event、glfw_context_manager 等接口。 |
| [glfw/init.md](glfw/init.md) | 定义 glfw_init 等接口。 |
| [glfw/window.md](glfw/window.md) | 定义 window 等接口。 |
| [material/material.md](material/material.md) | 提供 create_materials_from_data、register_materials_from_data、create_default_material_set 等函数。 |
| [material/material_base.md](material/material_base.md) | 定义 material_param_def、material_base 等接口。 |
| [material/material_instance.md](material/material_instance.md) | 定义 param_override、material_instance 等接口。 |
| [material/material_library.md](material/material_library.md) | 定义 material_entry、material_library、library_stats 等接口。 |
| [material/material_variant.md](material/material_variant.md) | 定义 material_variant_config、material_variant_manager、material_with_variants 等接口。 |
| [material/pbr_material.md](material/pbr_material.md) | 定义 pbr_material 等接口。 |
| [multi_gpu.md](multi_gpu.md) | 定义 gpu_adapter_info、gpu_selection_config、gpu_selection_result、gpu_work_item、multi_gpu_config 等接口。 |
| [opengl/gl_bind_state.md](opengl/gl_bind_state.md) | 定义 gl_bind_state 等接口。 |
| [opengl/gl_buffer_pool.md](opengl/gl_buffer_pool.md) | 定义 gl_buffer_pool、pending_entry 等接口。 |
| [opengl/gl_command.md](opengl/gl_command.md) | 定义 gl_command_buffer、gl_command_pool 等接口。 |
| [opengl/gl_context.md](opengl/gl_context.md) | 定义 gl_context 等接口。 |
| [opengl/gl_descriptor_set.md](opengl/gl_descriptor_set.md) | 定义 gl_descriptor_set_layout、gl_descriptor_set、binding_data、gl_descriptor_pool、gl_descriptor_manager 等接口。 |
| [opengl/gl_device.md](opengl/gl_device.md) | 定义 gl_fence、gl_semaphore、gl_render_pass、gl_framebuffer、gl_swapchain 等接口。 |
| [opengl/gl_multi_gpu.md](opengl/gl_multi_gpu.md) | 定义 gl_gpu_adapter、gl_multi_gpu_enumerator、gl_explicit_multi_gpu、gl_gpu_selector、gl_compute_pipeline_enhanced 等接口。 |
| [opengl/gl_pipeline.md](opengl/gl_pipeline.md) | 定义 gl_pipeline_layout、gl_graphics_pipeline、gl_compute_pipeline 等接口。 |
| [opengl/gl_resources.md](opengl/gl_resources.md) | 定义 gl_buffer、gl_texture、gl_sampler 等接口。 |
| [opengl/gl_shader.md](opengl/gl_shader.md) | 定义 gl_shader 等接口。 |
| [opengl/gl_shader_reflection.md](opengl/gl_shader_reflection.md) | 定义 gl_shader_reflector 等接口。 |
| [opengl/gl_shader_variant.md](opengl/gl_shader_variant.md) | 定义 gl_shader_variant_compiler、gl_shader_variant_cache 等接口。 |
| [opengl/gl_submit_executor.md](opengl/gl_submit_executor.md) | 定义 gl_submit_executor（GL 唯一执行线程，投递/泵/执行权交接）等接口。 |
| [opengl/gl_utils.md](opengl/gl_utils.md) | 定义 gl_utils 等接口。 |
| [opengl/gl_vram_monitor.md](opengl/gl_vram_monitor.md) | 定义 gl_vram_monitor 等接口。 |
| [opengl/glew_init.md](opengl/glew_init.md) | 定义 glew_manager 等接口。 |
| [opengl/opengl_backend.md](opengl/opengl_backend.md) | 定义 opengl_features 等接口。 |
| [postprocess/bloom.md](postprocess/bloom.md) | 定义 bloom_effect 等接口。 |
| [postprocess/color_correction.md](postprocess/color_correction.md) | 定义 color_correction_effect 等接口。 |
| [postprocess/effect_chain.md](postprocess/effect_chain.md) | 定义 effect_chain 等接口。 |
| [postprocess/fullscreen_quad.md](postprocess/fullscreen_quad.md) | 定义 fullscreen_quad 等接口。 |
| [postprocess/post_effect.md](postprocess/post_effect.md) | 定义 effect_param、post_effect 等接口。 |
| [postprocess/postprocess.md](postprocess/postprocess.md) | 提供 create_default_chain 等函数。 |
| [postprocess/render_target.md](postprocess/render_target.md) | 定义 render_target、render_target_pool 等接口。 |
| [postprocess/tone_mapping.md](postprocess/tone_mapping.md) | 定义 tone_mapping_effect 等接口。 |
| [resources.md](resources.md) | 定义 buffer、texture、sampler、shader、pipeline_layout 等接口。 |
| [rhi.md](rhi.md) | 提供 create_context、create_context_with_fallback 等函数。 |
| [scene/camera_node.md](scene/camera_node.md) | 定义 frustum_plane、frustum、camera_node 等接口。 |
| [scene/light_node.md](scene/light_node.md) | 定义 shadow_config、light_node、light_contribution、directional_light_node、point_light_node 等接口。 |
| [scene/mesh_node.md](scene/mesh_node.md) | 定义 mesh_node、mesh_stats 等接口。 |
| [scene/scene.md](scene/scene.md) | 定义 render_queue_item、scene、scene_statistics 等接口。 |
| [scene/scene_node.md](scene/scene_node.md) | 定义 scene_node 等接口。 |
| [scene/transform_node.md](scene/transform_node.md) | 定义 transform_node 等接口。 |
| [sdl2/event.md](sdl2/event.md) | 定义 event_dispatcher 等接口。 |
| [sdl2/init.md](sdl2/init.md) | 定义 sdl2_init 等接口。 |
| [sdl2/window.md](sdl2/window.md) | 定义 window 等接口。 |
| [shader_loader.md](shader_loader.md) | 定义 shader_load_progress、shader_info、shader_loader_config、shader_load_listener、shader_loader 等接口。 |
| [shader_reflection.md](shader_reflection.md) | 定义 uniform_member、uniform_buffer_info、texture_info、storage_buffer_info、vertex_input_info 等接口。 |
| [shader_validator.md](shader_validator.md) | 定义 shader_validation_result、shader_validator 等接口。 |
| [shader_variant.md](shader_variant.md) | 定义 shader_keyword、shader_variant_key、shader_variant_definition、shader_variant_compile_result、shader_variant_collection 等接口。 |
| [types.md](types.md) | 定义 extents2d、extents3d、rect2d、clear_value、vertex_input_attribute 等接口。 |
| [utils/utf8.md](utils/utf8.md) | 提供 utf8_decode_next 等函数。 |
| [webui/bridge/command_bridge.md](webui/bridge/command_bridge.md) | 定义 command_bridge 等接口。 |
| [webui/bridge/command_queue.md](webui/bridge/command_queue.md) | 定义 queued_command、command_queue 等接口。 |
| [webui/core/resource_manager.md](webui/core/resource_manager.md) | 定义 resource_info、resource_manager 等接口。 |
| [webui/core/webui_context.md](webui/core/webui_context.md) | 定义 webui_context 等接口。 |
| [webui/core/webui_device.md](webui/core/webui_device.md) | 定义 webui_device 等接口。 |
| [webui/core/webui_types.md](webui/core/webui_types.md) | 定义 handle、buffer_tag、texture_tag、shader_tag、program_tag 等接口。 |
| [webui/http_server.md](webui/http_server.md) | 定义 HttpRequest、HttpResponse、HttpServer 等接口。 |
| [webui/init.md](webui/init.md) | 定义 WebUIConfig、WebUIManager 等接口。 |
| [webui/protocol/http_server.md](webui/protocol/http_server.md) | 定义 http_request、http_response、http_server 等接口。 |
| [webui/protocol/message.md](webui/protocol/message.md) | 定义 message_header、message 等接口。 |
| [webui/protocol/websocket_server.md](webui/protocol/websocket_server.md) | 定义 ws_frame、websocket_server 等接口。 |
| [webui/resources/webui_buffer.md](webui/resources/webui_buffer.md) | 定义 webui_buffer 等接口。 |
| [webui/resources/webui_texture.md](webui/resources/webui_texture.md) | 定义 webui_texture 等接口。 |
| [webui/web_rhi_bridge.md](webui/web_rhi_bridge.md) | 定义 WebRHIResource、WebRHIBridge 等接口。 |
| [webui/websocket_server.md](webui/websocket_server.md) | 定义 WebSocketFrame、WebSocketServer 等接口。 |
| [webui/webui_context.md](webui/webui_context.md) | 定义 webui_context、webui_device 等接口。 |
| [webui/webui_resources.md](webui/webui_resources.md) | 定义 webui_buffer、webui_texture、webui_sampler、webui_shader、webui_pipeline_layout 等接口。 |
| [window/context_manager.md](window/context_manager.md) | 定义 context_create_desc、context_manager 等接口。 |
| [window/event.md](window/event.md) | 定义 event、window_event、window_resize_event、window_move_event、keyboard_event 等接口。 |
| [window/event_handler.md](window/event_handler.md) | 定义 event_handler 等接口。 |
| [window/event_manager.md](window/event_manager.md) | 定义 event_manager、listener_info、mouse_state、keyboard_state 等接口。 |
| [window/input.md](window/input.md) | 定义 keyboard、mouse 等接口。 |
| [window/rhi_utils.md](window/rhi_utils.md) | 定义 window_attachment 等接口。 |
| [window/window.md](window/window.md) | 定义 window 等接口。 |
| [fence_wait_counter.md](fence_wait_counter.md) | fence_wait_counter 实现手册 |

## 3. 文件引入方式

主入口：

```cpp
#include <rhi/rhi.h>
```

内部引入关系由各模块手册的“引入方式与依赖”列出。跨文档引用使用相对链接，子目录引用根级 README 使用 `../README.md`。

## 4. 公共约定

| 约定 | 定义位置 | 取值或语义 |
|---|---|---|
| 后端类型 | `include/rhi/types.h` | `none`、`opengl`、`vulkan`、`directx12`、`metal`、`webui` |
| 队列类型 | `include/rhi/types.h` | `graphics`、`compute`、`copy`；DX12 原生三队列，OpenGL 软映射到同一队列 |
| 延迟提交句柄 | `include/rhi/resources.h` | `0` 无效，`~0ull` 表示无可等待 GPU 工作，其余为后端句柄 |
| 构建目标 | `src/rhi/CMakeLists.txt` | `dswy_rhi`，Windows 额外链接 `d3d12`、`dxgi`、`dxguid` |
| 后端构建目标 | `src/rhi/dx12/CMakeLists.txt` 等 | `dswy_rhi_dx12` / `dswy_rhi_opengl` / `dswy_rhi_vulkan`，由 `DSWY_MODULES_ADVANCED` 注册 `rhi/dx12`、`rhi/opengl`、`rhi/vulkan` |
| 钩子构建目标 | `src/rhi/hook/CMakeLists.txt` | `dswy_rhi_hook`（T2，独立 STATIC 库），显式链 `dswy_rhi` / `dswy_runtime` / `dswy_runtime_memory` / `dswy_runtime_registry`；开关 `DSWY_RHI_HOOK_ENABLE` |
| 测试与输出 | `tests/rhi/CMakeLists.txt` | 聚合目标 `test_rhi`；输出 `build/tests/<Release|Debug>/rhi/`，hook 子分支输出 `rhi/hook/` |
| 导出宏 | `include/config.hpp`、各公共头 | 公共导出符号标注 `DSWY_API`（`MYLIB_API` 为兼容别名）；变量以 `DSWY_*` 为规范主名，旧名仅在别名区映射 |

错误处理以各接口返回值为准，源码没有统一异常错误码。失败返回值包括 `false`、`nullptr`、空 `unique_ptr` 或空句柄。

## 5. 最小开始

本节给出 rhi 分支的最小可用路径：先建库并链接，再跑一个能打印活跃设备状态的最小程序。
完整 API 面按 §2 的索引进入各分册页。

### 5.1 构建与链接

`dswy_rhi` 是静态库目标，源文件清单见 `src/rhi/CMakeLists.txt`：

```cmake
dswy_add_library(
    NAME rhi
    SOURCES active_device.cpp event_manager.cpp shader_loader.cpp
            web_rhi_bridge.cpp fence_wait_counter.cpp webui/http_server.cpp
    DEPENDS message config file runtime network
)
target_link_libraries(dswy_rhi PUBLIC dswy_message dswy_config dswy_file dswy_runtime dswy_network)
if(WIN32)
    target_link_libraries(dswy_rhi PUBLIC d3d12 dxgi dxguid)
endif()
```

使用方只需链接该 target（include 路径随 target 传播）：

```cmake
add_executable(demo demo.cpp)
target_link_libraries(demo PRIVATE dswy_rhi)
```

最小可用示例**不需要**创建 context / device：`active_device.h` 的查询函数在未初始化时安全返回
`nullptr` 与 `backend_type::none`，因此下面的程序不依赖任何 GPU 或窗口。要真正创建设备，走
[rhi.md](rhi.md) 的 `create_context_with_fallback()`，再由 [context.md](context.md) 的 `get_device()` 取设备。

编译标准 C++20（仓库变量 `DSWY_CXX_STANDARD`）；`dswy_rhi` 的依赖链（message/config/file/runtime/network）
由 CMake 自动带入，Windows 额外需要 `d3d12`/`dxgi`/`dxguid`。

### 5.1.1 测试与验证

```powershell
cmake --build build --config Release --target test_rhi
ctest --test-dir build -C Release -R "test_rhi" --output-on-failure
```

- 聚合目标 `test_rhi` 覆盖 `tests/rhi/` 下全部测试（含 `hook/` 子目录、兼容性测试 `test_rhi_compat`、`test_rhi_compat_perf_legacy_on/off`、跨后端一致性测试 `test_rhi_backend_consistency`）。
- 跨后端一致性测试以初始化配置中的 backend 字段（`--backend=directx12|opengl|vulkan`）选择；本构建预期已构建后端（`DSWY_RHI_HAS_OPENGL` / `DSWY_RHI_HAS_DX12` / `DSWY_RHI_HAS_VULKAN`）必须全部在运行时注册表中并真实初始化跑通，缺失或失败即断言失败，不使用 SKIP。当前可注册后端为 directx12 / opengl / vulkan；WebUI 仅为保留枚举、未接入注册面。
- 输出路径：`build/tests/<Release|Debug>/rhi/`；hook 子分支 `rhi/hook/`。

### 5.2 最小示例

```cpp
#include <rhi/active_device.h>
#include <rhi/types.h>

#include <cstdio>

int main() {
    rhi::device* dev = rhi::get_active_device();
    const rhi::backend_type backend = rhi::get_active_backend_type();

    std::printf("active device      : %s\n", dev != nullptr ? "set" : "null");
    std::printf("active backend type: %d\n", static_cast<int>(backend));
    return 0;
}
```

预期输出（未创建任何 context 时；已实测编译运行）：

```text
active device      : null
active backend type: 0
```

`0` 即 `rhi::backend_type::none`（枚举顺序见 [types.md](types.md)：`none`、`opengl`、`vulkan`、`directx12`、`metal`、`webui`）。
创建并初始化 context 后，`get_active_device()` 返回该 context 的设备，`get_active_backend_type()` 随之变为实际后端值。

### 5.3 易错点

- `src/rhi/CMakeLists.txt` 中 `BUILD_WEBUI` 默认开启，WebUI 头文件会加入 `dswy_rhi` 的私有源列表。
- DirectX 12 相关链接项只在 Windows 下生效；Linux 构型不要照抄该分支。
- 头文件模块不单独产生库目标，链接仍由 `dswy_rhi` 或上层目标决定。
- `get_active_device()` 是**服务定位器**，由各 context 在 `initialize()` 成功后调用 `set_active_device()`
  填充；没有 context 时它返回 `nullptr` 属正常，不是错误。
- 本手册为无示例体例，§5.2 是唯一例外（`STANDARDS.md` §6.2 要求分支 README 含可编译的最小示例）。

## 6. 模块分工速查

| 能力 | 模块 | 入口 API | 详见 |
|---|---|---|---|
| 后端创建与注册 | `backend_registry`、`force_register_all` | `instance()`、`force_register_all()` | [backend_registry.md](backend_registry.md) |
| 设备与资源 | `device`、`resources` | `create_buffer()`、`create_texture()` | [device.md](device.md) |
| 命令与同步 | `command_queue`、`resources` | `submit_and_wait()`、`submit_deferred()` | [command_queue.md](command_queue.md) |
| 着色器 | `shader_loader`、`shader_reflection`、`shader_validator` | `load_shader()`、反射与校验接口 | [shader_loader.md](shader_loader.md) |
| 材质 | `material/*` | `pbr_material`、`material_library` | [material/material.md](material/material.md) |
| 场景 | `scene/*` | `scene`、`camera_node`、`light_node` | [scene/scene.md](scene/scene.md) |
| 后处理 | `postprocess/*` | `effect_chain`、`tone_mapping` | [postprocess/postprocess.md](postprocess/postprocess.md) |
| 调试 | `debug/*` | `profiler`、`statistics`、`resource_viewer` | [debug/profiler.md](debug/profiler.md) |
| WebUI | `webui/*` | `webui_context`、`command_bridge` | [webui/webui_context.md](webui/webui_context.md) |

## 7. 依赖与平台

```text
dswy_rhi
├── dswy_message
├── dswy_config
├── dswy_file
├── dswy_runtime
├── dswy_network
├── Windows: d3d12, dxgi, dxguid
└── WebUI: nlohmann_json（可选，找到时启用 JSON 相关能力）
```

| 平台 | 后端 | 说明 |
|---|---|---|
| Windows | DirectX 12 | 使用 `d3d12`、`dxgi`、`dxguid`，提供原生三队列 |
| Windows / 其他 | OpenGL | 单上下文软队列，`graphics`、`compute`、`copy` 按提交顺序执行 |
| 浏览器侧 | WebUI | 仅为保留枚举（`backend_type::webui`），未接入统一注册面；遗留 webui_context 头与当前 network API 未同步，不参与本构建可注册后端与一致性测试 |

## 8. 手册使用建议

- 先看本 README 的公共约定和构建配置，再按目录进入模块手册。
- 查 API 时只看模块手册的“类型定义”和“API 参考”，签名、默认值和返回值均按源码记录。
- 排错时优先看模块手册“行为详解”，再回到对应 `src/rhi` 实现文件核对返回值。

## 待确认清单

- 源码内 README 与实现的版本信息不完全同步，本手册只记录源码实现可确认的构建与行为事实。
- 部分后端接口只有声明，具体行为需要在对应后端实现目录中核对。
- WebUI 完整后端（`include/rhi/webui/webui_context.h`、`http_server.h`、`websocket_server.h`）仍引用旧版 network API，未接入 `backend_registry`；已移除永久 SKIP 的一致性用例，当前可注册后端为 directx12 / opengl / vulkan。
- 除 §5.2 的最小示例外，本手册不提供完整运行示例（无示例体例）。
- `include/rhi/directx12/dx12_perf_timeline.h` 暂无独立分册页（存量缺口，与 `perf_timeline.md` 的交叉链接以头文件路径代替）。

