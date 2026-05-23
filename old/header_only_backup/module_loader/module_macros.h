#pragma once

#include "module_loader.h"

/**
 * @file module_macros.h
 * @brief 模块注册宏定义
 * 
 * 提供三种注册宏：
 * - MYLIB_MODULE_REGISTER: 基础注册（仅元数据）
 * - MYLIB_MODULE_REGISTER_WITH_CALLBACKS: 带初始化/关闭回调
 * - MYLIB_MODULE_REGISTER_WITH_PRIORITY: 带优先级
 */

// ==================== 基础注册宏 ====================
// 仅注册模块元数据，不含 init/shutdown 回调

#define MYLIB_MODULE_REGISTER(name, version, ...)                           \
    namespace mylib {                                                        \
        static bool _module_reg_##name = []() {                              \
            ::mylib::module_loader::instance().register_module(              \
                ::mylib::module_meta(#name, version, {__VA_ARGS__})          \
            );                                                               \
            return true;                                                     \
        }();                                                                 \
    }

// ==================== 带回调的注册宏 ====================
// 注册模块并绑定 init/shutdown 函数

#define MYLIB_MODULE_REGISTER_WITH_CALLBACKS(name, version, init_fn, shutdown_fn, ...) \
    namespace mylib {                                                        \
        static bool _module_reg_##name = []() {                              \
            ::mylib::module_meta meta;                                       \
            meta.name = #name;                                               \
            meta.version = version;                                          \
            meta.deps = {__VA_ARGS__};                                       \
            meta.init = init_fn;                                             \
            meta.shutdown = shutdown_fn;                                     \
            ::mylib::module_loader::instance().register_module(meta);        \
            return true;                                                     \
        }();                                                                 \
    }

// ==================== 带优先级的注册宏 ====================
// 注册模块并设置加载优先级

#define MYLIB_MODULE_REGISTER_WITH_PRIORITY(name, version, priority, ...)    \
    namespace mylib {                                                        \
        static bool _module_reg_##name = []() {                              \
            ::mylib::module_meta meta;                                       \
            meta.name = #name;                                               \
            meta.version = version;                                          \
            meta.deps = {__VA_ARGS__};                                       \
            meta.priority = priority;                                        \
            ::mylib::module_loader::instance().register_module(meta);        \
            return true;                                                     \
        }();                                                                 \
    }
