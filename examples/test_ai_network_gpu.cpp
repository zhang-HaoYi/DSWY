// test_ai_network_gpu.cpp - AI 网络 GPU 后端测试
// 测试 GPU 加速的神经网络计算

#include <iostream>
#include <vector>
#include <cmath>

#include "AI/network/gpu/gpu_backend.h"
#include "message/print.hpp"

using namespace AI::network::gpu;

// 测试 GPU 后端初始化
void test_gpu_init() {
    std::cout << "\n=== 测试 GPU 后端初始化 ===" << std::endl;
    
    auto& manager = gpu_compute_manager::instance();
    
    if (manager.is_initialized()) {
        std::cout << "GPU 后端已初始化" << std::endl;
    } else {
        std::cout << "正在初始化 GPU 后端..." << std::endl;
        
        if (manager.initialize()) {
            std::cout << "GPU 后端初始化成功!" << std::endl;
        } else {
            std::cout << "GPU 后端初始化失败（可能没有可用的 GPU）" << std::endl;
            return;
        }
    }
    
    std::cout << "\n" << manager.get_info() << std::endl;
}

// 测试缓冲区创建
void test_buffer_creation() {
    std::cout << "\n=== 测试缓冲区创建 ===" << std::endl;
    
    auto& manager = gpu_compute_manager::instance();
    if (!manager.is_initialized()) {
        std::cout << "GPU 后端未初始化，跳过测试" << std::endl;
        return;
    }
    
    auto& backend = manager.get_backend();
    
    // 创建缓冲区
    size_t size = 1024;
    auto buffer = backend.create_buffer(size);
    
    std::cout << "创建缓冲区: " << size << " 元素" << std::endl;
    std::cout << "缓冲区大小: " << buffer.size_bytes() << " 字节" << std::endl;
    std::cout << "Host 数据大小: " << buffer.host_data.size() << std::endl;
    
    if (buffer.buffer) {
        std::cout << "GPU 缓冲区创建成功!" << std::endl;
    } else {
        std::cout << "GPU 缓冲区创建失败!" << std::endl;
    }
}

// 测试数据传输
void test_data_transfer() {
    std::cout << "\n=== 测试数据传输 ===" << std::endl;
    
    auto& manager = gpu_compute_manager::instance();
    if (!manager.is_initialized()) {
        std::cout << "GPU 后端未初始化，跳过测试" << std::endl;
        return;
    }
    
    auto& backend = manager.get_backend();
    
    // 创建并填充缓冲区
    size_t size = 256;
    auto buffer = backend.create_buffer(size);
    
    for (size_t i = 0; i < size; ++i) {
        buffer.host_data[i] = static_cast<float>(i) / 100.0f;
    }
    
    std::cout << "上传数据到 GPU..." << std::endl;
    if (backend.upload_to_gpu(buffer)) {
        std::cout << "上传成功!" << std::endl;
    } else {
        std::cout << "上传失败!" << std::endl;
        return;
    }
    
    // 清空 host 数据
    std::fill(buffer.host_data.begin(), buffer.host_data.end(), 0.0f);
    
    std::cout << "从 GPU 下载数据..." << std::endl;
    if (backend.download_from_gpu(buffer)) {
        std::cout << "下载成功!" << std::endl;
        std::cout << "验证数据: 前 5 个元素 = ";
        for (int i = 0; i < 5; ++i) {
            std::cout << buffer.host_data[i] << " ";
        }
        std::cout << std::endl;
    } else {
        std::cout << "下载失败!" << std::endl;
    }
}

// 测试矩阵乘法
void test_matmul() {
    std::cout << "\n=== 测试矩阵乘法 ===" << std::endl;
    
    auto& manager = gpu_compute_manager::instance();
    if (!manager.is_initialized()) {
        std::cout << "GPU 后端未初始化，跳过测试" << std::endl;
        return;
    }
    
    auto& backend = manager.get_backend();
    
    int M = 4, N = 4, K = 4;
    
    // 创建矩阵 A (M x K)
    auto A = backend.create_buffer(M * K);
    for (int i = 0; i < M * K; ++i) {
        A.host_data[i] = static_cast<float>(i + 1);
    }
    
    // 创建矩阵 B (K x N)
    auto B = backend.create_buffer(K * N);
    for (int i = 0; i < K * N; ++i) {
        B.host_data[i] = static_cast<float>(i + 1) * 0.1f;
    }
    
    // 创建结果矩阵 C (M x N)
    auto C = backend.create_buffer(M * N);
    
    std::cout << "矩阵 A (" << M << "x" << K << "):" << std::endl;
    for (int i = 0; i < M; ++i) {
        for (int j = 0; j < K; ++j) {
            std::cout << A.host_data[i * K + j] << " ";
        }
        std::cout << std::endl;
    }
    
    std::cout << "\n矩阵 B (" << K << "x" << N << "):" << std::endl;
    for (int i = 0; i < K; ++i) {
        for (int j = 0; j < N; ++j) {
            std::cout << B.host_data[i * N + j] << " ";
        }
        std::cout << std::endl;
    }
    
    std::cout << "\n执行 GPU 矩阵乘法..." << std::endl;
    if (backend.run_matmul(M, N, K, A, B, C)) {
        std::cout << "矩阵乘法成功!" << std::endl;
        std::cout << "\n结果矩阵 C (" << M << "x" << N << "):" << std::endl;
        for (int i = 0; i < M; ++i) {
            for (int j = 0; j < N; ++j) {
                std::cout << C.host_data[i * N + j] << " ";
            }
            std::cout << std::endl;
        }
    } else {
        std::cout << "矩阵乘法失败!" << std::endl;
    }
}

// 测试逐元素运算
void test_elementwise() {
    std::cout << "\n=== 测试逐元素运算 ===" << std::endl;
    
    auto& manager = gpu_compute_manager::instance();
    if (!manager.is_initialized()) {
        std::cout << "GPU 后端未初始化，跳过测试" << std::endl;
        return;
    }
    
    auto& backend = manager.get_backend();
    
    size_t size = 8;
    
    auto A = backend.create_buffer(size);
    auto B = backend.create_buffer(size);
    auto C = backend.create_buffer(size);
    
    for (size_t i = 0; i < size; ++i) {
        A.host_data[i] = static_cast<float>(i + 1);
        B.host_data[i] = static_cast<float>(i + 1) * 0.5f;
    }
    
    std::cout << "A: ";
    for (size_t i = 0; i < size; ++i) std::cout << A.host_data[i] << " ";
    std::cout << std::endl;
    
    std::cout << "B: ";
    for (size_t i = 0; i < size; ++i) std::cout << B.host_data[i] << " ";
    std::cout << std::endl;
    
    // 加法
    if (backend.run_elementwise_add(size, A, B, C)) {
        std::cout << "A + B: ";
        for (size_t i = 0; i < size; ++i) std::cout << C.host_data[i] << " ";
        std::cout << std::endl;
    }
    
    // 乘法
    if (backend.run_elementwise_mul(size, A, B, C)) {
        std::cout << "A * B: ";
        for (size_t i = 0; i < size; ++i) std::cout << C.host_data[i] << " ";
        std::cout << std::endl;
    }
}

// 测试激活函数
void test_activation() {
    std::cout << "\n=== 测试激活函数 ===" << std::endl;
    
    auto& manager = gpu_compute_manager::instance();
    if (!manager.is_initialized()) {
        std::cout << "GPU 后端未初始化，跳过测试" << std::endl;
        return;
    }
    
    auto& backend = manager.get_backend();
    
    size_t size = 10;
    
    auto input = backend.create_buffer(size);
    auto output = backend.create_buffer(size);
    
    // 输入值范围 [-2, 2]
    for (size_t i = 0; i < size; ++i) {
        input.host_data[i] = -2.0f + static_cast<float>(i) * 0.4f;
    }
    
    std::cout << "输入: ";
    for (size_t i = 0; i < size; ++i) std::cout << input.host_data[i] << " ";
    std::cout << std::endl;
    
    // ReLU (act_type = 0)
    if (backend.run_activation(size, input, output, 0)) {
        std::cout << "ReLU: ";
        for (size_t i = 0; i < size; ++i) std::cout << output.host_data[i] << " ";
        std::cout << std::endl;
    }
    
    // Sigmoid (act_type = 2)
    if (backend.run_activation(size, input, output, 2)) {
        std::cout << "Sigmoid: ";
        for (size_t i = 0; i < size; ++i) std::cout << output.host_data[i] << " ";
        std::cout << std::endl;
    }
    
    // Tanh (act_type = 3)
    if (backend.run_activation(size, input, output, 3)) {
        std::cout << "Tanh: ";
        for (size_t i = 0; i < size; ++i) std::cout << output.host_data[i] << " ";
        std::cout << std::endl;
    }
}

// 测试性能基准
void test_benchmark() {
    std::cout << "\n=== 测试性能基准 ===" << std::endl;
    
    auto& manager = gpu_compute_manager::instance();
    if (!manager.is_initialized()) {
        std::cout << "GPU 后端未初始化，跳过测试" << std::endl;
        return;
    }
    
    std::cout << "运行矩阵乘法基准测试 (512x512)..." << std::endl;
    float time_ms = manager.benchmark(512, 5);
    
    if (time_ms > 0) {
        std::cout << "平均时间: " << time_ms << " ms" << std::endl;
        std::cout << "吞吐量: " << (2.0 * 512 * 512 * 512 / time_ms / 1e6) << " GFLOPS" << std::endl;
    } else {
        std::cout << "基准测试失败!" << std::endl;
    }
}

int main() {
    print(MES::_inf, "AI 网络 GPU 后端测试");
    
    test_gpu_init();
    test_buffer_creation();
    test_data_transfer();
    test_matmul();
    test_elementwise();
    test_activation();
    test_benchmark();
    
    // 关闭 GPU 后端
    auto& manager = gpu_compute_manager::instance();
    if (manager.is_initialized()) {
        manager.shutdown();
    }
    
    print(MES::_inf, "所有测试完成!");
    
    return 0;
}
