# mylib 源码构建配置
# 按依赖顺序组织模块

include(${PROJECT_SOURCE_DIR}/cmake/MylibUtils.cmake)

# 第一批：基础模块（无依赖或低依赖）
add_subdirectory(message)
add_subdirectory(id)
add_subdirectory(config)
add_subdirectory(file)
add_subdirectory(argparse)

# 第二批：系统模块
add_subdirectory(thread)
add_subdirectory(network)
add_subdirectory(communication)

# 第三批：业务模块
add_subdirectory(python)
add_subdirectory(adb)
add_subdirectory(office)
add_subdirectory(aria2)

# 第四批：大型模块
add_subdirectory(AI)
add_subdirectory(ai_network)  # AI 网络编译库
add_subdirectory(ai_network_gpu)  # AI 网络 GPU 后端
add_subdirectory(CV_frame)
add_subdirectory(cv_frame_gpu)  # CV_frame GPU 后端（依赖 RHI）
add_subdirectory(rhi)
add_subdirectory(rhi_dx12)  # DirectX12 后端（Windows 专用）
add_subdirectory(rhi_opengl) # OpenGL 后端（跨平台）
add_subdirectory(UI)
add_subdirectory(ui_sdl2)   # UI SDL2 后端（跨平台）
add_subdirectory(ui_rhi)    # UI RHI 后端（依赖 RHI）

# 第五批：模块加载器
add_subdirectory(module_loader)
