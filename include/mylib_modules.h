#pragma once

/**
 * @file mylib_modules.h
 * @brief mylib 项目模块注册中心
 * 
 * 使用 module_loader 统一管理各模块的初始化和关闭
 * 模块依赖关系：
 *   message (基础模块，无依赖)
 *     ↓
 *   config, file, thread (依赖 message)
 *     ↓
 *   network, communication (依赖 message, thread)
 *     ↓
 *   rhi, AI, CV_frame, UI (依赖上述模块)
 */

#include "module_loader/module_loader.hpp"

// ==================== 基础模块 ====================

// message 模块 - 最基础的日志输出模块，无依赖
// 使用 inline 全局变量，无需显式初始化/关闭
namespace mylib {
namespace modules {
    inline void register_message_module() {
        module_meta meta;
        meta.name = "message";
        meta.version = "1.0.0";
        meta.priority = 1000;  // 最高优先级，最先加载
        module_loader::instance().register_module(meta);
    }
}
}

// ==================== 核心工具模块 ====================

// config 模块 - 配置管理，依赖 message
namespace mylib {
namespace modules {
    inline void register_config_module() {
        module_meta meta;
        meta.name = "config";
        meta.version = "1.0.0";
        meta.priority = 900;
        meta.deps = {"message"};
        module_loader::instance().register_module(meta);
    }
}
}

// file 模块 - 文件操作，依赖 message
namespace mylib {
namespace modules {
    inline void register_file_module() {
        module_meta meta;
        meta.name = "file";
        meta.version = "1.0.0";
        meta.priority = 900;
        meta.deps = {"message"};
        module_loader::instance().register_module(meta);
    }
}
}

// thread 模块 - 线程池，依赖 message
// 注意：thread 模块需要显式初始化，在源文件中单独处理
namespace mylib {
namespace modules {
    inline void register_thread_module() {
        module_meta meta;
        meta.name = "thread";
        meta.version = "1.0.0";
        meta.priority = 850;
        meta.deps = {"message"};
        // init/shutdown 在源文件中单独处理
        module_loader::instance().register_module(meta);
    }
}
}

// ==================== 网络通信模块 ====================

// network 模块 - 网络通信，依赖 message
namespace mylib {
namespace modules {
    inline void register_network_module() {
        module_meta meta;
        meta.name = "network";
        meta.version = "1.0.0";
        meta.priority = 800;
        meta.deps = {"message"};
        module_loader::instance().register_module(meta);
    }
}
}

// communication 模块 - 进程通信，依赖 message
namespace mylib {
namespace modules {
    inline void register_communication_module() {
        module_meta meta;
        meta.name = "communication";
        meta.version = "1.0.0";
        meta.priority = 800;
        meta.deps = {"message"};
        module_loader::instance().register_module(meta);
    }
}
}

// ==================== AI/CV 模块 ====================

// AI 模块 - AI 功能，依赖 message, config
namespace mylib {
namespace modules {
    inline void register_ai_module() {
        module_meta meta;
        meta.name = "AI";
        meta.version = "1.0.0";
        meta.priority = 700;
        meta.deps = {"message", "config"};
        module_loader::instance().register_module(meta);
    }
}
}

// AI Agent 模块 - 配置驱动、后端无关的 agent 组装，依赖 message, config, file
namespace mylib {
namespace modules {
    inline void register_ai_agent_module() {
        module_meta meta;
        meta.name = "AI.agent";
        meta.version = "1.0.0";
        meta.priority = 700;
        meta.deps = {"message", "config", "file"};
        module_loader::instance().register_module(meta);
    }
}
}

// CV 模块 - 计算机视觉，依赖 message, config, file
namespace mylib {
namespace modules {
    inline void register_cv_module() {
        module_meta meta;
        meta.name = "CV";
        meta.version = "1.0.0";
        meta.priority = 700;
        meta.deps = {"message", "config", "file"};
        module_loader::instance().register_module(meta);
    }
}
}

// ==================== RHI 模块 ====================

// RHI 模块 - 渲染硬件接口，依赖 message, config
namespace mylib {
namespace modules {
    inline void register_rhi_module() {
        module_meta meta;
        meta.name = "rhi";
        meta.version = "1.0.0";
        meta.priority = 600;
        meta.deps = {"message", "config"};
        module_loader::instance().register_module(meta);
    }
}
}

// ==================== Audio 模块 ====================

// Audio 模块 - 音频系统，依赖 message, rhi
// 支持与 SDL2 和 GLFW 窗口框架兼容
namespace mylib {
namespace modules {
    inline void register_audio_module() {
        module_meta meta;
        meta.name = "audio";
        meta.version = "1.0.0";
        meta.priority = 550;
        meta.deps = {"message", "rhi"};
        module_loader::instance().register_module(meta);
    }
}
}

// ==================== UI 模块 ====================

// UI 模块 - 用户界面，依赖 message, config, rhi
namespace mylib {
namespace modules {
    inline void register_ui_module() {
        module_meta meta;
        meta.name = "UI";
        meta.version = "1.0.0";
        meta.priority = 500;
        meta.deps = {"message", "config", "rhi"};
        module_loader::instance().register_module(meta);
    }
}
}

// ==================== 辅助模块 ====================

// argparse 模块 - 命令行参数解析，无依赖
namespace mylib {
namespace modules {
    inline void register_argparse_module() {
        module_meta meta;
        meta.name = "argparse";
        meta.version = "1.0.0";
        meta.priority = 950;
        module_loader::instance().register_module(meta);
    }
}
}

// aria2 模块 - 下载工具，依赖 message, network
namespace mylib {
namespace modules {
    inline void register_aria2_module() {
        module_meta meta;
        meta.name = "aria2";
        meta.version = "1.0.0";
        meta.priority = 700;
        meta.deps = {"message", "network"};
        module_loader::instance().register_module(meta);
    }
}
}

// python 模块 - Python 集成，依赖 message, config, file
namespace mylib {
namespace modules {
    inline void register_python_module() {
        module_meta meta;
        meta.name = "python";
        meta.version = "1.0.0";
        meta.priority = 700;
        meta.deps = {"message", "config", "file"};
        module_loader::instance().register_module(meta);
    }
}
}

// adb 模块 - 安卓调试（communication/adb 子模块），依赖 communication（runtime 为 CMake 链接依赖，非逻辑模块）
namespace mylib {
namespace modules {
    inline void register_adb_module() {
        module_meta meta;
        meta.name = "adb";
        meta.version = "2.0.0";
        meta.priority = 600;
        meta.deps = {"communication"};
        module_loader::instance().register_module(meta);
    }
}
}

// office 模块 - 办公文档处理，依赖 message, file
namespace mylib {
namespace modules {
    inline void register_office_module() {
        module_meta meta;
        meta.name = "office";
        meta.version = "1.0.0";
        meta.priority = 600;
        meta.deps = {"message", "file"};
        module_loader::instance().register_module(meta);
    }
}
}

// id 模块 - ID 生成器，无依赖
namespace mylib {
namespace modules {
    inline void register_id_module() {
        module_meta meta;
        meta.name = "id";
        meta.version = "1.0.0";
        meta.priority = 950;
        module_loader::instance().register_module(meta);
    }
}
}

// ==================== 注册所有模块 ====================

namespace mylib {
namespace modules {

/**
 * @brief 注册所有 mylib 模块
 * 
 * 按优先级从高到低注册，确保依赖关系正确
 */
inline void register_all_modules() {
    // 基础模块
    register_message_module();
    
    // 核心工具模块
    register_config_module();
    register_file_module();
    register_thread_module();
    
    // 网络通信模块
    register_network_module();
    register_communication_module();
    
    // AI/CV 模块
    register_ai_module();
    register_ai_agent_module();
    register_cv_module();
    
    // RHI 模块
    register_rhi_module();
    
    // Audio 模块
    register_audio_module();
    
    // UI 模块
    register_ui_module();
    
    // 辅助模块
    register_argparse_module();
    register_aria2_module();
    register_python_module();
    register_adb_module();
    register_office_module();
    register_id_module();
}

/**
 * @brief 初始化所有已注册模块
 */
inline void init_all_modules() {
    module_loader::instance().load_all();
}

/**
 * @brief 关闭所有已加载模块
 */
inline void shutdown_all_modules() {
    module_loader::instance().unload_all();
}

/**
 * @brief 获取模块状态摘要
 * @return 模块状态信息字符串
 */
inline std::string get_modules_status() {
    auto& loader = module_loader::instance();
    auto registered = loader.get_registered_modules();
    auto loaded = loader.get_loaded_modules();
    
    std::string result = "模块状态:\n";
    result += "  已注册: " + std::to_string(registered.size()) + " 个\n";
    result += "  已加载: " + std::to_string(loaded.size()) + " 个\n";
    result += "  已加载模块: ";
    for (size_t i = 0; i < loaded.size(); ++i) {
        result += loaded[i];
        if (i < loaded.size() - 1) result += ", ";
    }
    return result;
}

} // namespace modules
} // namespace mylib
