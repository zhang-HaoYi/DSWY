// test_gemm_im2col.cpp - 测试高性能GEMM和im2col算法
// 验证功能和性能，对比新旧实现的正确性和速度

#include "AI/network/core/gemm.h"
#include "AI/network/core/im2col.h"
#include "AI/network/layers/conv_layer.h"
#include "AI/network/layers/dense_layer.h"
#include "debug/test_framework.hpp"
#include <chrono>
#include <random>
#include <iostream>
#include <iomanip>

using namespace AI::network;

// ========== GEMM功能测试 ==========

TEST_CASE(gemm_basic) {
    std::cout << "