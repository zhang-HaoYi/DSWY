// ==============================================================================
// test_gl_device_lds.cpp —— GL 后端 device_info 的共享内存（LDS）上限字段探针
//
// 背景（T1 阻断项，2026-12-06）：
//   双目深度 GPU 匹配重写方案（Census + Hamming + SAD 精化）要求 compute shader
//   在单个 workgroup 内缓存 7x7 Census 位图，需要 25,888 B 共享内存。设计报告
//   怀疑 Windows AMD OpenGL 驱动只上报 GL_MAX_COMPUTE_SHARED_MEMORY_SIZE = 32768
//   （Mesa 才报 65536），若实测更小则必须降级到 5x5（15,424 B）。该上限必须来自
//   真机查询，不能靠猜，故 device_info 增加 max_compute_shared_memory_size 字段，
//   本文件钉住 GL 后端确实查询并上报该值。
//
// 口径（不得误读）：
//   1. 真值一律独立取自 GL 查询 GL_MAX_COMPUTE_SHARED_MEMORY_SIZE（常量 0x8262），
//      不取自 device_info 自身，避免被测方与断言同源而假绿。
//   2. 无可用 GL 上下文时用例真空跑 PASS（debug::test 无 SKIP 状态），main 末尾
//      追加自描述汇总行 [LDS 探针] 真空跑 N/2，报覆盖度须连它一起读，N=0 才是真跑。
//   3. 本文件只验证「GL 后端把驱动真实上限上报到 device_info」，不断言具体数值：
//      数值随机器与驱动而变（本机实测 AMD Radeon 610M 为 65536 B，见
//      examples/Robot Control/logs/run7_t1_lds_probe.log）。
// ==============================================================================

#include <cstdint>
#include <iostream>
#include <memory>
#include <string>

// 顺序约束：glew_init.h 必须在其它 GL 头之前；它自身使用 std::string 却不引入
// <string>，故标准头必须先行。
#include "rhi/opengl/glew_init.h"    // GLEW 先于其它 GL 头
#include "rhi/opengl/gl_device.h"    // gl_context / gl_device / device_info

#include "debug/test.hpp"

using namespace rhi;
using namespace rhi::opengl;

namespace {

    // 真空跑计数：无可用 GL 上下文时用例提前返回，debug::test 仍记 PASSED，
    // 但这些 PASSED 不构成覆盖，故累积计数并在 main 末尾自描述。
    constexpr int k_case_total = 2;
    int g_vacuous_case_count = 0;

    // 独立重查驱动真实上限（不经 rhi 封装）：失败返回 -1
    GLint query_driver_lds_limit() {
        GLint limit = -1;
        glGetIntegerv(GL_MAX_COMPUTE_SHARED_MEMORY_SIZE, &limit);
        return limit;
    }

} // namespace

// ==============================================================================
// 夹具：真实 GL 上下文 + 真实 gl_device
// ==============================================================================
class gl_device_lds_fixture : public ::debug::test::test_fixture {
protected:
    void set_up() override {
        context_ = std::make_unique<gl_context>();
        ready_ = false;
        try {
            ready_ = context_->initialize();
            if (ready_) {
                device_ = context_->get_device();
                ready_ = (device_ != nullptr);
            }
        } catch (const std::exception& e) {
            std::cout << "[LDS 探针] GL 上下文初始化抛出异常: " << e.what() << std::endl;
            ready_ = false;
        }
        if (!ready_) {
            std::cout << "[LDS 探针] 未初始化，跳过（真空跑）" << std::endl;
        }
    }

    void tear_down() override {
        device_.reset();
        if (context_) {
            context_->shutdown();
            context_.reset();
        }
    }

    // 环境未就绪时打印可 grep 的标记并返回 false（用例真空跑 PASS，报计数须说明）
    bool gl_ready(const char* case_name) {
        if (!ready_) {
            ++g_vacuous_case_count;
            std::cout << "[LDS 探针] " << case_name << " 未初始化，跳过（真空跑）"
                      << std::endl;
            return false;
        }
        return true;
    }

    std::unique_ptr<gl_context> context_;
    std::unique_ptr<device>     device_;
    bool                        ready_ = false;
};

// ==============================================================================
// 用例1：device_info 的 LDS 字段有值，且与独立 GL 重查一致
// ==============================================================================
DEBUG_TEST_F(gl_device_lds_fixture, device_info_reports_shared_memory_size) {
    if (!gl_ready("device_info_reports_shared_memory_size")) return;

    const device_info info = device_->get_device_info();

    // 独立重查真值
    const GLint driver_limit = query_driver_lds_limit();
    DEBUG_EXPECT_GT(driver_limit, 0);

    std::cout << "[LDS 探针] renderer=" << info.device_name
              << " driver_limit=" << driver_limit
              << " device_info_limit=" << info.max_compute_shared_memory_size
              << std::endl;

    // 字段已上报（非 0 = 未知占位）
    DEBUG_EXPECT_GT(info.max_compute_shared_memory_size, 0u);

    // 与驱动真值逐位一致（不引入任何换算）
    DEBUG_EXPECT_EQ(info.max_compute_shared_memory_size,
                    static_cast<uint32_t>(driver_limit));
}

// ==============================================================================
// 用例2：数值域合理 + 足以支撑 5x5 方案，并记录 7x7 方案的可行性
// ==============================================================================
DEBUG_TEST_F(gl_device_lds_fixture, shared_memory_size_supports_census_window) {
    if (!gl_ready("shared_memory_size_supports_census_window")) return;

    const device_info info = device_->get_device_info();
    const uint32_t lds = info.max_compute_shared_memory_size;

    // 5x5 Census（24 bit 位图）方案需要 15,424 B；GL 规范下限即 32,768 B，
    // 故只要字段有值就必须能承载 5x5。
    constexpr uint32_t k_census_5x5_bytes = 15424;
    DEBUG_EXPECT_GE(lds, k_census_5x5_bytes);

    // 7x7 方案需要 25,888 B：达到则 7x7 可行，否则调用方按 5x5 降级。
    // 两种结果都是合法环境，故此处只打印判定，不断言具体分支。
    constexpr uint32_t k_census_7x7_bytes = 25888;
    std::cout << "[LDS 探针] lds=" << lds
              << " 5x5(15424B)=" << ((lds >= k_census_5x5_bytes) ? "可行" : "不可行")
              << " 7x7(25888B)=" << ((lds >= k_census_7x7_bytes) ? "可行" : "需降级 5x5")
              << std::endl;

    // 上限口径自洽：不得小于 GL 规范下限 32768（低于则驱动查询异常，须人工复核）
    DEBUG_EXPECT_GE(lds, 32768u);
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    const int rc = ::debug::test::run_all_tests();

    // 真空跑自描述汇总：N>0 表示本机无可用 GL 上下文，上述 PASSED 不计覆盖
    std::cout << "[LDS 探针] 真空跑 " << g_vacuous_case_count << "/" << k_case_total
              << "（N>0 表示本机无可用 GL 上下文，PASSED 不计覆盖；N=0 表示探针真跑）"
              << std::endl;
    return rc;
}
