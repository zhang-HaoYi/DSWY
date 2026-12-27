# ==============================================================================
# communication 模块构建配置
# 进程通信模块（包含核心通信、Python集成、aria2 RPC客户端、FFmpeg封装）
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

# ------------------------------------------------------------------------------
# 变量别名向后兼容区
# ------------------------------------------------------------------------------

# ------------------------------------------------------------------------------
# 正文要求合规区
# ------------------------------------------------------------------------------
add_subdirectory(core)      # 核心通信功能
add_subdirectory(python)    # Python集成
add_subdirectory(aria2)     # aria2 RPC客户端
add_subdirectory(ffmpeg)    # FFmpeg封装
add_subdirectory(whisper)   # Whisper语音识别
add_subdirectory(docker)    # Docker IPC子模块
add_subdirectory(adb)       # Android adb 子模块（传输层/协议层/上层门面）
add_subdirectory(git)       # git 通讯子模块（clone/pull 子集，独立目标 dswy_communication_git）
add_subdirectory(llama)     # llama 子模块（llama-server 生命周期 + HTTP 接口，独立目标 dswy_communication_llama）
