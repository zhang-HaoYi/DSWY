// ==============================================================================
// test_gl_bind_state.cpp —— GL 绑定状态镜像 ↔ GL 实际状态 一致性探针（P5）
//
// 背景（计划台账 `### P5`）：
//   镜像 `g_gl_bind_state`（`include/rhi/opengl/gl_bind_state.h`）自述的不变式是
//   「所有经由本后端发出的绑定都登记到镜像」（`:22-23`），而若干**不经 `gl_bind_cached`**
//   的隐式绑定路径（`gl_texture` 构造函数 / `upload_data`）会直接 `glBindTexture` 改掉
//   「当前活跃纹理单元」上的实际绑定却不登记镜像 ⇒ 镜像与实际脱节 ⇒ 后继
//   `gl_bind_cached` 对该单元**误判命中而跳过 bind** ⇒ 着色器读空绑定点且全程 success。
//
// 本文件是**探针**：真值（ground truth）一律取自 GL 查询
// （`glGetIntegerv(GL_ACTIVE_TEXTURE)` / `GL_TEXTURE_BINDING_2D` / `GL_SAMPLER_BINDING`），
// 绝不取自镜像自身；断言形式为「镜像值 vs GL 真值」+ 布尔签名
// （镜像空/非空、`gl_bind_cached` 是否误判命中）。
//
// ⚠️ 口径（不得误读）：
//   1. 用例 ①② 覆盖**活路径**（构造函数 `gl_resources.h` 的隐式绑定；`upload_data`
//      的活调用点见 `src/ui_rhi/glyph_atlas.cpp:145`、`src/ui_rhi/rhi_ui_renderer.cpp:1140`）。
//   2. 用例 ③④ 覆盖 `gl_texture::unbind` / `gl_sampler::unbind` —— 这两个方法是
//      **预防性**登记（全仓零生产调用者），不是修复一个已发生的事故；本文件的这两条
//      用例只证明「登记后镜像与 GL 真值一致」，不得据此宣称曾发生错值事故。
//   3. 行号引用均为「符号式 + 带时点」：本文件写作时点 HEAD = `0b6d0ade`。
//   4. **报计数前必读**：无 GL 可用上下文时 4 条用例是「真空跑 PASS」（`debug::test` 无
//      SKIP 状态）⇒ 只抄 `[  PASSED  ] 4` 会**高估覆盖度**。`main` 末尾追加一行自描述
//      汇总 `[镜像探针] 真空跑 N/4（…）`（N = 未就绪而提前返回的用例数），判覆盖须连它
//      一起读：N=0 才是真跑。
// ==============================================================================

#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

// 顺序约束：① <GL/glew.h>（glew_init.h）必须先于其它 GL 头；
//           ② glew_init.h 自身使用 std::string 却不引入 <string> ⇒ 标准头必须在前。
#include "rhi/opengl/glew_init.h"    // GLEW 先于其它 GL 头
#include "rhi/opengl/gl_device.h"    // gl_context / gl_device / gl_resources / gl_bind_state
#include "rhi/opengl/gl_bind_state.h"

#include "debug/test.hpp"

using namespace rhi;
using namespace rhi::opengl;

namespace {

    // ── 真空跑计数（Important-1）──
    // 无可用 GL 上下文时，每条用例经 gl_ready() 提前返回 ⇒ debug::test 仍把它记为 PASSED，
    // 但这些 PASSED **不构成任何覆盖**。这里按**累积计数**记录「提前返回」的用例数，并在
    // main 末尾打印一行自描述汇总 —— 只抄 `[  PASSED  ]` 计数的人会先读到该行。
    constexpr int k_case_total = 4;   // 本文件用例总数（①②③④）
    int g_vacuous_case_count = 0;     // 因环境未就绪而提前返回的用例数（累积）

    // ── 镜像 key 组成（与 gl_bind_state.h 的 key 空间一致；此处独立复算一次，
    //    使探针不依赖被测方提供的打包助手 —— 助手若与 gl_bind_cached 拼键不一致，
    //    本文件会以「镜像查不到」的形式暴露，而不是被一并改坏而假绿）──
    uint64_t key_of(gl_bind_kind kind, uint64_t index) {
        return (uint64_t(kind) << 56) | index;
    }

    uint64_t texture_index(uint32_t unit, GLenum target) {
        return (uint64_t(target) << 32) | unit;
    }

    // ── 探针结果 ──
    struct bind_probe {
        bool   mirror_has = false;  // 布尔签名：镜像是否有该键（空/非空）
        GLuint mirror     = 0;      // 镜像记录的句柄
        GLuint gl         = 0;      // GL 真值（由 glGetIntegerv 查得）
        bool   gl_query_ok = false; // 真值查询本身是否有效（未覆盖的目标 ⇒ false）

        // 判别口径：镜像**无条目** ⇒ 后继 gl_bind_cached 必然未命中 ⇒ 仍会真 bind
        // （安全方向，不构成脱节）；有**条目**时其值必须逐位等于 GL 真值。
        bool ok() const { return gl_query_ok && (!mirror_has || mirror == gl); }
    };

    bind_probe make_probe(gl_bind_kind kind, uint64_t index, GLuint gl_truth, bool query_ok) {
        bind_probe p;
        p.gl = gl_truth;
        p.gl_query_ok = query_ok;
        auto& bound = g_gl_bind_state.bound;
        auto it = bound.find(key_of(kind, index));
        if (it != bound.end()) {
            p.mirror_has = true;
            p.mirror = it->second;
        }
        return p;
    }

    void report_probe(const char* tag, uint32_t unit, GLenum target,
                      const bind_probe& p, int hit) {
        std::cout << "[镜像探针] " << tag
                  << ": unit=" << unit
                  << " target=0x" << std::hex << target << std::dec
                  << " mirror_has=" << (p.mirror_has ? 1 : 0)
                  << " mirror=" << p.mirror
                  << " gl=" << p.gl
                  << " mirror_consistent=" << (p.ok() ? 1 : 0)
                  << " gl_bind_cached_hit=" << hit
                  << std::endl;
    }

    // ── GL 真值查询 ──
    uint32_t gl_current_unit() {
        GLint active = static_cast<GLint>(GL_TEXTURE0);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        return static_cast<uint32_t>(active - static_cast<GLint>(GL_TEXTURE0));
    }

    // 某纹理单元上某目标的**实际**绑定（真值来源 = GL 查询，非镜像）
    // 返回值 k_invalid_binding 表示该目标未被本探针覆盖 ⇒ 断言必须失败而非静默 0
    constexpr GLuint k_invalid_binding = 0xFFFFFFFFu;

    GLuint gl_texture_binding_of_unit(uint32_t unit, GLenum target) {
        glActiveTexture(GL_TEXTURE0 + unit);
        GLint v = 0;
        switch (target) {
            case GL_TEXTURE_2D:       glGetIntegerv(GL_TEXTURE_BINDING_2D, &v); break;
            case GL_TEXTURE_3D:       glGetIntegerv(GL_TEXTURE_BINDING_3D, &v); break;
            case GL_TEXTURE_CUBE_MAP: glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP, &v); break;
            default: return k_invalid_binding;
        }
        return static_cast<GLuint>(v);
    }

    GLuint gl_sampler_binding_of_unit(uint32_t unit) {
        glActiveTexture(GL_TEXTURE0 + unit);
        GLint v = 0;
        glGetIntegerv(GL_SAMPLER_BINDING, &v);
        return static_cast<GLuint>(v);
    }

    GLuint texture_id_of(texture* tex) {
        return static_cast<GLuint>(reinterpret_cast<uintptr_t>(tex->get_native_handle()));
    }

    // 本文件统一的 2D RGBA8 纹理形态（与活调用点 glyph_atlas / rhi_ui_renderer 同形）
    std::unique_ptr<texture> make_2d_texture(device& dev, uint32_t w = 8, uint32_t h = 8) {
        return dev.create_texture(
            texture_type::texture_2d,
            texture_format::r8g8b8a8_unorm,
            extents3d{w, h, 1},
            1, 1,
            texture_usage::sampled | texture_usage::transfer_dst
        );
    }

} // namespace

// ==============================================================================
// 夹具：真实 GL 上下文 + 真实 gl_device
// ==============================================================================
class gl_bind_state_fixture : public ::debug::test::test_fixture {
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
            std::cout << "[镜像探针] GL 上下文初始化抛出异常: " << e.what() << std::endl;
            ready_ = false;
        }
        if (!ready_) {
            std::cout << "[镜像探针] 未初始化，跳过（真空跑）" << std::endl;
            return;
        }
        // 起点确定：镜像清空（gl_context::initialize 内部已清一次，此处显式重申，
        // 使用例起点不依赖上层实现细节）
        reset_gl_bind_state();
    }

    void tear_down() override {
        // 设备（持有 gl_context*）必须先于上下文销毁；纹理/采样器均为用例内局部对象，
        // 在其 test_body 结束时已析构（此时上下文仍然有效）。
        device_.reset();
        if (context_) {
            context_->shutdown();
            context_.reset();
        }
        // 上下文销毁后清镜像：跨用例的旧句柄残留不得影响下一用例
        reset_gl_bind_state();
    }

    // 环境未就绪时打印可 grep 的标记并返回 false（用例真空跑 PASS，须在报计数时说明）
    bool gl_ready(const char* case_name) {
        if (!ready_) {
            ++g_vacuous_case_count;   // 累积计数：供 main 末尾的自描述汇总行使用
            std::cout << "[镜像探针] " << case_name
                      << " 未初始化，跳过（真空跑）" << std::endl;
            return false;
        }
        return true;
    }

    std::unique_ptr<gl_context> context_;
    std::unique_ptr<device>     device_;
    bool                        ready_ = false;
};

// ==============================================================================
// ① 活路径：gl_texture 构造函数（gl_resources.h 的裸绑/裸解绑）
// ==============================================================================
DEBUG_TEST_F(gl_bind_state_fixture, texture_ctor_does_not_desync_mirror) {
    if (!gl_ready("texture_ctor_does_not_desync_mirror")) return;

    const uint32_t unit = 3;              // 非 0 单元，避免与「默认活跃单元 0」混淆
    glActiveTexture(GL_TEXTURE0 + unit);

    // 基线纹理：它自己的构造函数同样走隐式路径（此刻镜像尚未建立，不影响本用例）
    auto tex_a = make_2d_texture(*device_);
    DEBUG_EXPECT_TRUE(tex_a != nullptr);
    if (!tex_a) return;
    const GLuint a = texture_id_of(tex_a.get());
    DEBUG_EXPECT_TRUE(a != 0);

    reset_gl_bind_state();                // 起点：镜像空
    const uint64_t idx = texture_index(unit, GL_TEXTURE_2D);

    // 经 gl_bind_cached 正常登记 + 真绑（与 gl_command.h / gl_descriptor_set.h 同构）
    DEBUG_EXPECT_FALSE(gl_bind_cached(gl_bind_kind_texture, idx, a));
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, a);

    // 起点探针：镜像 = A，GL 真值 = A
    bind_probe base = make_probe(gl_bind_kind_texture, idx,
                                 gl_texture_binding_of_unit(unit, GL_TEXTURE_2D), true);
    report_probe("ctor/base", unit, GL_TEXTURE_2D, base, -1);
    DEBUG_EXPECT_TRUE(base.mirror_has);
    DEBUG_EXPECT_EQ(base.mirror, a);
    DEBUG_EXPECT_EQ(base.gl, a);

    // ── 触发被检路径：create_texture ⇒ gl_texture 构造函数（裸绑 + 裸解绑为 0）──
    auto tex_b = make_2d_texture(*device_);
    DEBUG_EXPECT_TRUE(tex_b != nullptr);
    if (!tex_b) return;
    const GLuint b = texture_id_of(tex_b.get());
    DEBUG_EXPECT_TRUE(b != 0);
    DEBUG_EXPECT_TRUE(b != a);
    // 前提：构造函数不改变活跃单元（否则本用例构造无效）
    DEBUG_EXPECT_EQ(gl_current_unit(), unit);

    // ── 探针：镜像 vs GL 真值 ──
    const GLuint gl_after = gl_texture_binding_of_unit(unit, GL_TEXTURE_2D);
    DEBUG_EXPECT_EQ(gl_after, static_cast<GLuint>(0));   // 前提：构造函数末尾解绑为 0
    bind_probe p = make_probe(gl_bind_kind_texture, idx, gl_after, true);

    // ── 误判签名：镜像若仍记 A，同键同句柄的登记会被误判命中 ⇒ 跳过 bind ──
    const bool hit = gl_bind_cached(gl_bind_kind_texture, idx, a);
    report_probe("ctor", unit, GL_TEXTURE_2D, p, hit ? 1 : 0);

    DEBUG_EXPECT_TRUE(p.ok());                 // 载重断言：镜像必须与 GL 真值一致
    DEBUG_EXPECT_FALSE(hit);                   // 载重断言：不得误判命中
}

// ==============================================================================
// ② 活路径：gl_texture::upload_data（gl_resources.h 的裸绑/裸解绑）
// ==============================================================================
DEBUG_TEST_F(gl_bind_state_fixture, texture_upload_data_does_not_desync_mirror) {
    if (!gl_ready("texture_upload_data_does_not_desync_mirror")) return;

    const uint32_t unit = 5;
    glActiveTexture(GL_TEXTURE0 + unit);

    auto tex_a = make_2d_texture(*device_);
    auto tex_b = make_2d_texture(*device_);
    DEBUG_EXPECT_TRUE(tex_a != nullptr && tex_b != nullptr);
    if (!tex_a || !tex_b) return;
    const GLuint a = texture_id_of(tex_a.get());
    const GLuint b = texture_id_of(tex_b.get());
    DEBUG_EXPECT_TRUE(a != 0 && b != 0 && a != b);

    reset_gl_bind_state();
    const uint64_t idx = texture_index(unit, GL_TEXTURE_2D);
    DEBUG_EXPECT_FALSE(gl_bind_cached(gl_bind_kind_texture, idx, a));
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, a);

    bind_probe base = make_probe(gl_bind_kind_texture, idx,
                                 gl_texture_binding_of_unit(unit, GL_TEXTURE_2D), true);
    report_probe("upload/base", unit, GL_TEXTURE_2D, base, -1);
    DEBUG_EXPECT_TRUE(base.mirror_has);
    DEBUG_EXPECT_EQ(base.mirror, a);

    // ── 触发被检路径：另一纹理的 upload_data（裸绑 tex_b → 上传 → 裸解绑为 0）──
    std::vector<unsigned char> pixels(8 * 8 * 4, 0x7f);
    tex_b->upload_data(pixels.data());
    DEBUG_EXPECT_EQ(gl_current_unit(), unit);

    const GLuint gl_after = gl_texture_binding_of_unit(unit, GL_TEXTURE_2D);
    DEBUG_EXPECT_EQ(gl_after, static_cast<GLuint>(0));
    bind_probe p = make_probe(gl_bind_kind_texture, idx, gl_after, true);
    const bool hit = gl_bind_cached(gl_bind_kind_texture, idx, a);
    report_probe("upload", unit, GL_TEXTURE_2D, p, hit ? 1 : 0);

    DEBUG_EXPECT_TRUE(p.ok());
    DEBUG_EXPECT_FALSE(hit);
}

// ==============================================================================
// ③ 预防性：gl_texture::unbind 向镜像登记「未绑定」
//    （该方法当前全仓零生产调用者 ⇒ 登记是为满足镜像不变式，非修复已发事故）
// ==============================================================================
DEBUG_TEST_F(gl_bind_state_fixture, texture_unbind_registers_unbound_to_mirror) {
    if (!gl_ready("texture_unbind_registers_unbound_to_mirror")) return;

    const uint32_t unit = 7;
    glActiveTexture(GL_TEXTURE0 + unit);

    auto tex_a = make_2d_texture(*device_);
    DEBUG_EXPECT_TRUE(tex_a != nullptr);
    if (!tex_a) return;
    auto* gl_tex = dynamic_cast<gl_texture*>(tex_a.get());
    DEBUG_EXPECT_TRUE(gl_tex != nullptr);
    if (!gl_tex) return;
    const GLuint a = texture_id_of(tex_a.get());

    reset_gl_bind_state();
    const uint64_t idx = texture_index(unit, GL_TEXTURE_2D);
    DEBUG_EXPECT_FALSE(gl_bind_cached(gl_bind_kind_texture, idx, a));
    gl_tex->bind(unit);                       // 真绑（与 gl_command.h:359 同构：登记后调 bind）

    bind_probe base = make_probe(gl_bind_kind_texture, idx,
                                 gl_texture_binding_of_unit(unit, GL_TEXTURE_2D), true);
    report_probe("unbind/base", unit, GL_TEXTURE_2D, base, -1);
    DEBUG_EXPECT_TRUE(base.mirror_has);
    DEBUG_EXPECT_EQ(base.mirror, a);
    DEBUG_EXPECT_EQ(base.gl, a);

    // ── 触发被检路径：unbind ⇒ 登记「未绑定」（handle 0）──
    gl_tex->unbind(unit);

    const GLuint gl_after = gl_texture_binding_of_unit(unit, GL_TEXTURE_2D);
    bind_probe p = make_probe(gl_bind_kind_texture, idx, gl_after, true);
    const bool hit = gl_bind_cached(gl_bind_kind_texture, idx, a);
    report_probe("unbind", unit, GL_TEXTURE_2D, p, hit ? 1 : 0);

    DEBUG_EXPECT_EQ(gl_after, static_cast<GLuint>(0));
    DEBUG_EXPECT_TRUE(p.mirror_has);            // 登记为 0（而非仅擦除）⇒ 条目非空
    DEBUG_EXPECT_EQ(p.mirror, static_cast<GLuint>(0));
    DEBUG_EXPECT_TRUE(p.ok());
    DEBUG_EXPECT_FALSE(hit);
}

// ==============================================================================
// ④ 预防性：gl_sampler::unbind 向镜像登记「未绑定」
// ==============================================================================
DEBUG_TEST_F(gl_bind_state_fixture, sampler_unbind_registers_unbound_to_mirror) {
    if (!gl_ready("sampler_unbind_registers_unbound_to_mirror")) return;

    const uint32_t unit = 2;
    glActiveTexture(GL_TEXTURE0 + unit);

    auto samp = device_->create_sampler(filter_mode::linear, filter_mode::linear,
                                        address_mode::clamp_to_edge,
                                        address_mode::clamp_to_edge,
                                        address_mode::clamp_to_edge,
                                        compare_op::never);
    DEBUG_EXPECT_TRUE(samp != nullptr);
    if (!samp) return;
    auto* gl_samp = dynamic_cast<gl_sampler*>(samp.get());
    DEBUG_EXPECT_TRUE(gl_samp != nullptr);
    if (!gl_samp) return;
    const GLuint s = gl_samp->get_gl_sampler();
    DEBUG_EXPECT_TRUE(s != 0);

    reset_gl_bind_state();
    DEBUG_EXPECT_FALSE(gl_bind_cached(gl_bind_kind_sampler, unit, s));
    gl_samp->bind(unit);

    bind_probe base = make_probe(gl_bind_kind_sampler, unit, gl_sampler_binding_of_unit(unit), true);
    report_probe("sampler-unbind/base", unit, 0, base, -1);
    DEBUG_EXPECT_TRUE(base.mirror_has);
    DEBUG_EXPECT_EQ(base.mirror, s);
    DEBUG_EXPECT_EQ(base.gl, s);

    // ── 触发被检路径：unbind ⇒ 登记「未绑定」（handle 0）──
    gl_samp->unbind(unit);

    const GLuint gl_after = gl_sampler_binding_of_unit(unit);
    bind_probe p = make_probe(gl_bind_kind_sampler, unit, gl_after, true);
    const bool hit = gl_bind_cached(gl_bind_kind_sampler, unit, s);
    report_probe("sampler-unbind", unit, 0, p, hit ? 1 : 0);

    DEBUG_EXPECT_EQ(gl_after, static_cast<GLuint>(0));
    DEBUG_EXPECT_TRUE(p.mirror_has);
    DEBUG_EXPECT_EQ(p.mirror, static_cast<GLuint>(0));
    DEBUG_EXPECT_TRUE(p.ok());
    DEBUG_EXPECT_FALSE(hit);
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    const int rc = ::debug::test::run_all_tests();

    // ── 真空跑自描述汇总（Important-1）──
    // 不改变任何用例的 PASS/FAIL 语义，也不改变既有 stdout 行的格式（纯追加一行）。
    // N = 因环境未就绪而提前返回的用例数（见夹具的 gl_ready）。
    std::cout << "[镜像探针] 真空跑 " << g_vacuous_case_count << "/" << k_case_total
              << "（N>0 ⇒ 本机无可用 GL 上下文，上述 PASSED 不计覆盖；N=0 ⇒ 探针真跑）"
              << std::endl;
    return rc;
}
