// registry.cpp - runtime/registry 翻译单元实现占位
//
// registry 以 header-only 形式提供（inline 函数/变量），本源文件仅为
// 保证编译库目标存在（mylib_add_library 对纯 INTERFACE 库的链接兼容性），
// 不引入任何运行时符号。

#include "runtime/registry/registry.hpp"
#include "runtime/registry/type_registry.hpp"

namespace runtime::registry {
namespace detail {
// 强制本翻译单元被链接（占位标记，无实际语义）
[[maybe_unused]] const int k_registry_translation_unit = 0;
}  // namespace detail
}  // namespace runtime::registry