// ==============================================================================
// test_rhi_int_format.cpp —— RHI 整数纹理格式（r32_uint / r32g32_uint）探针
//
// 背景（T2，2026-12-06）：
//   双目深度 GPU 匹配重写方案（Census + Hamming + SAD 精化）要把 48 bit Census
//   位图存成整数纹理，以 uvec2 承载，即 R32G32_UINT。原 RHI 的 texture_format
//   枚举完全没有整数格式，四张后端映射表（GL 内部格式 / GL 外部格式 / GL 数据类型
//   / VkFormat / DXGI_FORMAT）也无整数项，缺项直接抛 rhi_error。本文件钉住三件事：
//   1. 整数格式能真的创建出纹理，且 GL 内部格式确为 GL_R32UI / GL_RG32UI。
//   2. 整数纹理的 MIN/MAG 过滤被强制为 GL_NEAREST —— 这是本改动的核心风险点：
//      GL 规范规定整数颜色缓冲区的线性过滤行为未定义（GL 3.3 核心规范 3.8.13），
//      采样到的是垃圾值，且无任何报错。既有 gl_texture 构造函数无条件设
//      GL_LINEAR，若不按格式分流，Census 结果会被静默插值成垃圾。
//   3. 非整数格式（对照组 r32g32_float）仍保持 GL_LINEAR，证明改动没有波及既有格式。
//
// 口径（不得误读）：
//   1. 真值一律独立取自 GL 查询（glGetTexParameteriv / glGetTexLevelParameteriv /
//      glGetTexImage），不取自被测方，避免被测方与断言同源而假绿。
//   2. 无可用 GL 上下文时夹具用例真空跑 PASS（debug::test 无 SKIP 状态），main
//      末尾追加自描述汇总行，报覆盖度须连它一起读，N=0 才是真跑。
//   3. 映射表纯函数用例不需要 GL 上下文，任何环境都真跑。
// ==============================================================================

#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

// 顺序约束：glew_init.h 必须在其它 GL 头之前；它自身使用 std::string 却不引入
// <string>，故标准头必须先行。
#include "rhi/opengl/glew_init.h"    // GLEW 先于其它 GL 头
#include "rhi/opengl/gl_device.h"    // gl_context / gl_device / gl_texture
#include "rhi/opengl/gl_bind_state.h"
#include "rhi/opengl/gl_utils.h"

#include "debug/test.hpp"

using namespace rhi;
using namespace rhi::opengl;

namespace {

    // 真空跑计数：无可用 GL 上下文时夹具用例提前返回，debug::test 仍记 PASSED，
    // 但这些 PASSED 不构成覆盖，故累积计数并在 main 末尾自描述。
    constexpr int k_vacuous_case_total = 5;   // 夹具用例总数（映射表用例不在此列）
    int g_vacuous_case_count = 0;

    // 查询用的固定纹理单元：取一个与其它测试都不冲突的单元，避免干扰活跃单元。
    constexpr uint32_t k_query_unit = 11;

    // 独立真值查询：某 2D 纹理的过滤参数（直接问 GL，不问 RHI 对象）
    struct filter_truth {
        GLint min_filter = 0;
        GLint mag_filter = 0;
        bool  valid = false;
    };

    filter_truth query_filter_truth(GLuint texture_id) {
        filter_truth t;
        if (texture_id == 0) {
            return t;
        }
        GLint saved_unit = static_cast<GLint>(GL_TEXTURE0);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &saved_unit);
        glActiveTexture(GL_TEXTURE0 + k_query_unit);
        glBindTexture(GL_TEXTURE_2D, texture_id);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &t.min_filter);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &t.mag_filter);
        t.valid = (glGetError() == GL_NO_ERROR);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(static_cast<GLenum>(saved_unit));
        // 本路径裸绑裸解绑、不经 gl_bind_cached：清镜像以免给同进程后续用例留下
        // 过期条目（与 test_gl_bind_state 的 tear_down 同一处置）。
        reset_gl_bind_state();
        return t;
    }

    // 独立真值查询：某 2D 纹理第 0 层的内部格式
    GLint query_internal_format(GLuint texture_id) {
        GLint internal_format = 0;
        GLint saved_unit = static_cast<GLint>(GL_TEXTURE0);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &saved_unit);
        glActiveTexture(GL_TEXTURE0 + k_query_unit);
        glBindTexture(GL_TEXTURE_2D, texture_id);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &internal_format);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(static_cast<GLenum>(saved_unit));
        reset_gl_bind_state();
        return internal_format;
    }

    GLuint texture_id_of(texture* tex) {
        return static_cast<GLuint>(reinterpret_cast<uintptr_t>(tex->get_native_handle()));
    }

    std::unique_ptr<texture> make_2d_texture(device& dev, texture_format format,
                                             uint32_t w = 8, uint32_t h = 8) {
        return dev.create_texture(
            texture_type::texture_2d,
            format,
            extents3d{w, h, 1},
            1, 1,
            texture_usage::sampled | texture_usage::transfer_dst | texture_usage::transfer_src
        );
    }

} // namespace

// ==============================================================================
// 用例1：四张映射表（GL 内部格式 / GL 外部格式 / GL 数据类型）对整数格式齐备
//   纯函数用例，不需要 GL 上下文 —— 缺项会直接抛 rhi_error，这里同时钉住不抛。
//   外部格式必须返回 GL_RED_INTEGER / GL_RG_INTEGER（不是 GL_RED / GL_RG），
//   这是本改动最容易错的一处：写错则 GL 按归一化浮点解读整数纹理。
// ==============================================================================
DEBUG_TEST(gl_utils_int_format_map, integer_formats_map_to_integer_enums) {
    // 内部格式
    DEBUG_EXPECT_EQ(gl_utils::to_gl_internal_format(texture_format::r32_uint),
                    static_cast<GLenum>(GL_R32UI));
    DEBUG_EXPECT_EQ(gl_utils::to_gl_internal_format(texture_format::r32g32_uint),
                    static_cast<GLenum>(GL_RG32UI));

    // 外部格式：整数格式必须是 *_INTEGER
    DEBUG_EXPECT_EQ(gl_utils::to_gl_format(texture_format::r32_uint),
                    static_cast<GLenum>(GL_RED_INTEGER));
    DEBUG_EXPECT_EQ(gl_utils::to_gl_format(texture_format::r32g32_uint),
                    static_cast<GLenum>(GL_RG_INTEGER));

    // 数据类型
    DEBUG_EXPECT_EQ(gl_utils::to_gl_type(texture_format::r32_uint),
                    static_cast<GLenum>(GL_UNSIGNED_INT));
    DEBUG_EXPECT_EQ(gl_utils::to_gl_type(texture_format::r32g32_uint),
                    static_cast<GLenum>(GL_UNSIGNED_INT));

    // is_integer_format 判定：两个整数格式为真，既有浮点/归一化格式为假
    DEBUG_EXPECT_TRUE(gl_utils::is_integer_format(texture_format::r32_uint));
    DEBUG_EXPECT_TRUE(gl_utils::is_integer_format(texture_format::r32g32_uint));
    DEBUG_EXPECT_FALSE(gl_utils::is_integer_format(texture_format::r32g32_float));
    DEBUG_EXPECT_FALSE(gl_utils::is_integer_format(texture_format::r8g8b8a8_unorm));
    DEBUG_EXPECT_FALSE(gl_utils::is_integer_format(texture_format::d32_float));
}

// ==============================================================================
// 夹具：真实 GL 上下文 + 真实 gl_device
// ==============================================================================
class gl_int_format_fixture : public ::debug::test::test_fixture {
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
            std::cout << "[整数格式探针] GL 上下文初始化抛出异常: " << e.what() << std::endl;
            ready_ = false;
        }
        if (!ready_) {
            std::cout << "[整数格式探针] 未初始化，跳过（真空跑）" << std::endl;
        }
    }

    void tear_down() override {
        device_.reset();
        if (context_) {
            context_->shutdown();
            context_.reset();
        }
        reset_gl_bind_state();
    }

    // 环境未就绪时打印可 grep 的标记并返回 false（用例真空跑 PASS，报计数须说明）
    bool gl_ready(const char* case_name) {
        if (!ready_) {
            ++g_vacuous_case_count;
            std::cout << "[整数格式探针] " << case_name << " 未初始化，跳过（真空跑）"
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
// 用例2：r32g32_uint 纹理创建成功，内部格式为 GL_RG32UI，过滤被强制为 NEAREST
// ==============================================================================
DEBUG_TEST_F(gl_int_format_fixture, r32g32_uint_texture_created_with_nearest_filter) {
    if (!gl_ready("r32g32_uint_texture_created_with_nearest_filter")) return;

    std::unique_ptr<texture> tex;
    try {
        tex = make_2d_texture(*device_, texture_format::r32g32_uint);
    } catch (const std::exception& e) {
        std::cout << "[整数格式探针] r32g32_uint 创建抛出异常: " << e.what() << std::endl;
    }
    DEBUG_EXPECT_TRUE(tex != nullptr);
    if (!tex) return;

    const GLuint id = texture_id_of(tex.get());
    DEBUG_EXPECT_TRUE(id != 0);

    const GLint internal_format = query_internal_format(id);
    const filter_truth f = query_filter_truth(id);

    std::cout << "[整数格式探针] r32g32_uint internal_format=0x" << std::hex
              << internal_format << std::dec
              << " min_filter=0x" << std::hex << f.min_filter
              << " mag_filter=0x" << std::hex << f.mag_filter << std::dec
              << std::endl;

    // 载重断言1：内部格式确为 GL_RG32UI（不是被静默降级成别的格式）
    DEBUG_EXPECT_EQ(internal_format, static_cast<GLint>(GL_RG32UI));

    // 载重断言2：MIN/MAG 都必须是 GL_NEAREST（线性过滤在整数格式上行为未定义）
    DEBUG_EXPECT_TRUE(f.valid);
    DEBUG_EXPECT_EQ(f.min_filter, static_cast<GLint>(GL_NEAREST));
    DEBUG_EXPECT_EQ(f.mag_filter, static_cast<GLint>(GL_NEAREST));
}

// ==============================================================================
// 用例3：r32_uint 纹理创建成功，内部格式为 GL_R32UI，过滤被强制为 NEAREST
// ==============================================================================
DEBUG_TEST_F(gl_int_format_fixture, r32_uint_texture_created_with_nearest_filter) {
    if (!gl_ready("r32_uint_texture_created_with_nearest_filter")) return;

    std::unique_ptr<texture> tex;
    try {
        tex = make_2d_texture(*device_, texture_format::r32_uint);
    } catch (const std::exception& e) {
        std::cout << "[整数格式探针] r32_uint 创建抛出异常: " << e.what() << std::endl;
    }
    DEBUG_EXPECT_TRUE(tex != nullptr);
    if (!tex) return;

    const GLuint id = texture_id_of(tex.get());
    DEBUG_EXPECT_TRUE(id != 0);

    const GLint internal_format = query_internal_format(id);
    const filter_truth f = query_filter_truth(id);

    std::cout << "[整数格式探针] r32_uint internal_format=0x" << std::hex
              << internal_format << std::dec
              << " min_filter=0x" << std::hex << f.min_filter
              << " mag_filter=0x" << std::hex << f.mag_filter << std::dec
              << std::endl;

    DEBUG_EXPECT_EQ(internal_format, static_cast<GLint>(GL_R32UI));
    DEBUG_EXPECT_TRUE(f.valid);
    DEBUG_EXPECT_EQ(f.min_filter, static_cast<GLint>(GL_NEAREST));
    DEBUG_EXPECT_EQ(f.mag_filter, static_cast<GLint>(GL_NEAREST));
}

// ==============================================================================
// 用例4：对照组 —— 非整数格式 r32g32_float 仍保持 GL_LINEAR
//   钉住「只新增、不改既有格式行为」：若把过滤分流写成了无条件 NEAREST，
//   本用例会红。
// ==============================================================================
DEBUG_TEST_F(gl_int_format_fixture, float_format_keeps_linear_filter) {
    if (!gl_ready("float_format_keeps_linear_filter")) return;

    std::unique_ptr<texture> tex;
    try {
        tex = make_2d_texture(*device_, texture_format::r32g32_float);
    } catch (const std::exception& e) {
        std::cout << "[整数格式探针] r32g32_float 创建抛出异常: " << e.what() << std::endl;
    }
    DEBUG_EXPECT_TRUE(tex != nullptr);
    if (!tex) return;

    const GLuint id = texture_id_of(tex.get());
    const filter_truth f = query_filter_truth(id);

    std::cout << "[整数格式探针] r32g32_float min_filter=0x" << std::hex << f.min_filter
              << " mag_filter=0x" << std::hex << f.mag_filter << std::dec << std::endl;

    DEBUG_EXPECT_TRUE(f.valid);
    DEBUG_EXPECT_EQ(f.min_filter, static_cast<GLint>(GL_LINEAR));
    DEBUG_EXPECT_EQ(f.mag_filter, static_cast<GLint>(GL_LINEAR));
}

// ==============================================================================
// 用例5：整数纹理上传 + 读回逐位一致（Census 48 bit 场景的端到端最小闭环）
//   只有外部格式/数据类型映射正确，上传与读回才不会错位或被浮点归一化。
// ==============================================================================
DEBUG_TEST_F(gl_int_format_fixture, integer_texture_upload_readback_roundtrip) {
    if (!gl_ready("integer_texture_upload_readback_roundtrip")) return;

    constexpr uint32_t k_width = 4;
    constexpr uint32_t k_height = 2;

    std::unique_ptr<texture> tex;
    try {
        tex = make_2d_texture(*device_, texture_format::r32g32_uint, k_width, k_height);
    } catch (const std::exception& e) {
        std::cout << "[整数格式探针] 往返用例创建抛出异常: " << e.what() << std::endl;
    }
    DEBUG_EXPECT_TRUE(tex != nullptr);
    if (!tex) return;

    // 构造可辨识的 48 bit 位图：高 32 位与低 16 位取不同图样，避免错位后仍相等
    std::vector<uint32_t> source(k_width * k_height * 2, 0u);
    for (uint32_t i = 0; i < k_width * k_height; ++i) {
        source[i * 2 + 0] = 0xA5A50000u | i;          // 低 32 位
        source[i * 2 + 1] = 0x00001234u + i * 0x0100u; // 高 16 位有效
    }

    tex->upload_data(source.data());

    std::vector<uint32_t> readback(k_width * k_height * 2, 0u);
    const bool ok = tex->readback_pixels(readback.data(), texture_format::r32g32_uint,
                                         0, 0, k_width, k_height);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;

    int mismatch = 0;
    for (size_t i = 0; i < source.size(); ++i) {
        if (source[i] != readback[i]) {
            ++mismatch;
        }
    }
    std::cout << "[整数格式探针] 往返 " << source.size()
              << " 个 uint32，mismatch=" << mismatch << std::endl;
    DEBUG_EXPECT_EQ(mismatch, 0);
}

// ==============================================================================
// 用例6：设备能力白名单上报两个整数格式为支持
// ==============================================================================
DEBUG_TEST_F(gl_int_format_fixture, device_caps_report_integer_formats) {
    if (!gl_ready("device_caps_report_integer_formats")) return;

    const bool r32_uint_ok = device_->supports_texture_format(texture_format::r32_uint);
    const bool r32g32_uint_ok = device_->supports_texture_format(texture_format::r32g32_uint);

    std::cout << "[整数格式探针] supports r32_uint=" << (r32_uint_ok ? 1 : 0)
              << " r32g32_uint=" << (r32g32_uint_ok ? 1 : 0) << std::endl;

    DEBUG_EXPECT_TRUE(r32_uint_ok);
    DEBUG_EXPECT_TRUE(r32g32_uint_ok);
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    const int rc = ::debug::test::run_all_tests();

    // 真空跑自描述汇总：N>0 表示本机无可用 GL 上下文，上述 PASSED 不计覆盖
    std::cout << "[整数格式探针] 真空跑 " << g_vacuous_case_count << "/"
              << k_vacuous_case_total
              << "（N>0 表示本机无可用 GL 上下文，夹具用例 PASSED 不计覆盖；"
                 "映射表用例不依赖上下文，恒真跑）" << std::endl;
    return rc;
}
