#pragma once

// 向后兼容转发头文件
// 旧代码：#include "thread/pool.hpp"
// 新代码：#include "thread/pool_forward.hpp" 或 #include "runtime/runtime.hpp"

#include "thread/pool.hpp"

// 现有的 thread::thread_pool 类保持不变
// 用户可以直接使用它，或迁移到 runtime 模块
// 无需修改现有代码
