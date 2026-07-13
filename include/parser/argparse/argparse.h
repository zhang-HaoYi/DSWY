#pragma once

/// @file argparse.h
/// @brief 命令行参数解析器（迁移转发头文件）
///
/// 本文件将 parser::argparse 子模块转发到原始 include/argparse/argparse.hpp。
/// 后续可在此基础上逐步迁移到 parser 模块的统一接口。

// 转发到原始 argparse 头文件
#include "../../argparse/argparse.hpp"

// 将 argparse 命名空间映射到 parser::argparse 下（可选）
namespace parser {
    using argument_parser = ::ArgumentParser;
    using argument = ::Argument;
} // namespace parser
