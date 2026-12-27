#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// gl_bind_state.h - OpenGL 绑定状态镜像（后端内部缓存，不暴露上层接口）
//
// 本文件从 gl_descriptor_set.h 抽出：镜像的「登记点」在 bind 路径
// （gl_descriptor_set.h / gl_command.h），而镜像的「失效点」在对象销毁路径
// （gl_resources.h 的 ~gl_buffer / ~gl_texture / ~gl_sampler）。gl_descriptor_set.h
// 已 include gl_resources.h，若由 gl_resources.h 反向 include gl_descriptor_set.h
// 会构成循环依赖；抽成独立头文件后两侧均可 include 而无环。

#include "glew_init.h"
#include <cstdint>
#include <unordered_map>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

    // ==================== GL 绑定状态镜像 ====================
    // GL 的绑定是上下文状态：glBindBufferBase/glBindTexture/glBindSampler/glBindImageTexture
    // 的设置跨 dispatch 保留（glFinish 后仍有效）。维护一份"实际已绑定"的镜像表，
    // 相同 (绑定点 → 句柄) 再次 bind 时直接跳过，减少每 dispatch 的重复驱动调用。
    // 正确性保证：所有经由本后端发出的绑定都登记到镜像；仅当镜像中该绑定点已是同一
    // 句柄时才跳过。
    //
    // 镜像失效规则（三条，缺一不可）：
    //   ① 上下文（重新）创建后必须调用 reset_gl_bind_state() 清空镜像，否则旧上下文
    //      的句柄残留可能导致"该绑而未绑"的误跳。
    //   ② GL 对象被 glDelete* 真正销毁时必须调用 gl_bind_state_erase_handle() 清除该
    //      句柄的全部条目：GL 规范规定删除对象会同时解除它在所有绑定点的绑定，而对象
    //      名字（GLuint）会被后续 glGen* 复用。若不清除，复用同名的新对象绑到同一绑定
    //      点时会被误判为"已绑定"而跳过 bind，但该绑定点实际为空（旧对象删除时已解除
    //      绑定）⇒ 着色器读该绑定点得 0 / 写入被丢弃，且全程报 success（静默错值）。
    //      注意不能以"命中时校验句柄仍有效（glIsBuffer 等）"替代本条：句柄被复用后
    //      新对象确实存在，校验照样通过，误跳依旧发生。
    //   ③ 不经 gl_bind_cached 的隐式绑定路径需自行修正镜像。本规则的适用范围是
    //      封闭清单（仅此二者，不得推广为通则）：gl_texture 构造函数 /
    //      gl_texture::upload_data（二者直接 glBindTexture）。
    //      这些路径改的是"当前活跃纹理单元"，故在"绑"端
    //      gl_bind_state_erase_key(kind_texture, (target<<32)|当前单元)、在"解绑"端
    //      gl_bind_state_set(同键, 0)。两端都做所保证的只是"不遗留过期句柄"（最坏多
    //      执行一次真 bind —— 即下方 gl_bind_state_erase_key 注释的"状态未知"），不是
    //      "该条目始终反映实际状态"：绑端擦除至解绑端登记 0 之间、以及该区间内抛异常时
    //      （如构造函数里的 gl_utils::to_gl_internal_format），该条目不存在（既不等于
    //      实际句柄、也不等于 0）—— 其语义即 gl_bind_state_erase_key 注释所述的"状态未知"。
    //      裸 unbind 方法（gl_texture::unbind / gl_sampler::unbind）同理自行登记
    //      "未绑定"（handle 0）。缺了它，镜像会停留在旧句柄 ⇒ 后继 gl_bind_cached 对该
    //      绑定点误判命中而跳过 bind（同族静默错值）。
    //       未覆盖面（本规则不涵盖；上方 :22-23 的不变式「所有经由本后端发出的绑定都
    //      登记到镜像」在其上仍不成立）：至少包括 gl_texture::readback_pixels /
    //      gl_texture::generate_mipmaps / gl_command_buffer::copy_buffer_to_texture /
    //      gl_compute_pipeline_enhanced::bind_storage_buffer 与 ::bind_image_texture
    //      （gl_multi_gpu.h）/ include/rhi/postprocess/ 下的 bloom（extract_bright /
    //      blur_bright / composite）、color_correction（apply）、fullscreen_quad
    //      （render_with_texture）、render_target（create）、tone_mapping（apply）——
    //      它们仍是裸绑未登记（后端外的 TU，如 src/CV/gpu/ 与 src/UI/rhi/，亦有同类裸绑，
    //      本清单不保证穷举）。上述路径当前全仓零生产调用者 ⇒ 潜伏项：一旦其 key 空间
    //      与 compute 链交叉即同族静默错值。
    //       同族反向缺口（本规则正文亦不涵盖）—— 反向：登记早于可能抛异常的实参求值：
    //      gl_descriptor_set.h 的 storage_image 分支（符号式：gl_descriptor_set::bind
    //      内的 case descriptor_type::storage_image；时点 3838dd99 = :155-164）
    //      先以 gl_bind_cached(...)（:158）写入句柄，后才对该句柄求值
    //      glBindImageTexture 的实参 gl_utils::to_gl_internal_format(...)（gl_utils.h
    //      的 format_map.end() 分支会 throw rhi_error；时点 3838dd99 = :49-51）
    //      ⇒ 一旦抛出，glBindImageTexture 从未执行而镜像里已留下一个从未真正绑定过
    //      的非零句柄 ⇒ 后继 gl_bind_cached 对该绑定点误判命中而跳过 bind（kind_image
    //      = 4，与 compute 链共享 key 空间）。规则③正文只覆盖「绑而不登记」一个方向，
    //      本条即其反向（「登记而未曾绑」）。
    //      现状：GL 侧仍为潜伏 —— 该分支唯一生产者是 compute_shader.h 的
    //      bind_storage_image（→ bind_texture(…, descriptor_type::storage_image)），其
    //      全仓唯一调用点在 DX12 分支（src/CV/gpu/gpu_backend.cpp 的
    //      upscale_dx12_impl，时点 3838dd99 = :344/:345）⇒ GL 后端的
    //      gl_descriptor_set::bind 这一分支当前零生产调用者（判定为潜伏而非无害）。
    enum gl_bind_kind : uint8_t {
        gl_bind_kind_uniform_buffer = 0,  // GL_UNIFORM_BUFFER 绑定点
        gl_bind_kind_storage_buffer = 1,  // GL_SHADER_STORAGE_BUFFER 绑定点
        gl_bind_kind_texture        = 2,  // 纹理单元（key 额外编码 GL 纹理目标，2D/3D 同单元可并存）
        gl_bind_kind_sampler        = 3,  // 采样器单元
        gl_bind_kind_image          = 4,  // 图像单元（glBindImageTexture）
    };

    // 绑定状态镜像表（进程级单例；同一 GL 上下文内状态一致）
    struct gl_bind_state {
        // key = (kind << 56) | (detail << 32) | index；detail 用于编码纹理目标，其余为 0
        std::unordered_map<uint64_t, GLuint> bound;
        void reset() { bound.clear(); }
    };

    inline gl_bind_state g_gl_bind_state;

    // 清空绑定镜像：GL 上下文（重新）创建后调用，防止旧上下文句柄残留导致误跳
    inline void reset_gl_bind_state() {
        g_gl_bind_state.reset();
    }

    // 按句柄清除绑定镜像：GL 对象（buffer/texture/sampler）被 glDelete* 真正销毁时，
    // 在其析构中与 glDelete 调用相邻处调用，删除镜像中所有 value == handle 的条目
    // （不论 kind 与 index）。GL 的 buffer/texture/sampler 名字空间彼此独立，同一数值
    // 可同时是某 buffer 与某 texture 的 id，因此按句柄全 kind 清除是安全的：最坏结果
    // 只是下次绑定未命中而多执行一次 bind，绝不会出现"该绑而未绑"。
    // 注意：池化缓冲归还缓冲池（延迟退役）时并不 glDelete，句柄仍有效、镜像仍然正确，
    // 不需要清除；只有 gl_buffer 真正析构（池超限物理回收、池销毁、非池化析构）才清。
    inline void gl_bind_state_erase_handle(GLuint handle) {
        auto& bound = g_gl_bind_state.bound;
        for (auto it = bound.begin(); it != bound.end(); ) {
            if (it->second == handle) {
                it = bound.erase(it);
            } else {
                ++it;
            }
        }
    }

    // 组合镜像键：kind 占最高字节、index 占其余（纹理的 index 由调用方把 GL 纹理目标
    // 编码进高 32 位）。拼键只此一处：登记（gl_bind_cached）/ 修正（gl_bind_state_set）/
    // 按键擦除（gl_bind_state_erase_key）共用同一式子，避免三处各自拼键造成 key 空间
    // 漂移（漂移即"该绑而未绑"的误跳，属静默错值）。
    inline uint64_t gl_bind_key(uint8_t kind, uint64_t index) {
        return (uint64_t(kind) << 56) | index;
    }

    // 查询并登记绑定：镜像命中（该绑定点已绑同一句柄）返回 true，调用方跳过真正的
    // bind 调用；未命中则先登记镜像再返回 false，调用方执行 bind 后状态与镜像一致
    inline bool gl_bind_cached(uint8_t kind, uint64_t index, GLuint handle) {
        const uint64_t key = gl_bind_key(kind, index);
        auto it = g_gl_bind_state.bound.find(key);
        if (it != g_gl_bind_state.bound.end() && it->second == handle) {
            return true;
        }
        g_gl_bind_state.bound[key] = handle;
        return false;
    }

    // 直接写入镜像条目（不做命中判定）。供不经 gl_bind_cached 的隐式绑定路径修正
    // 镜像用：这类路径（即 gl_texture 构造函数 / gl_texture::upload_data —— 与规则③的
    // 封闭清单同集合，不得据此推广）直接 glBindTexture 改变了
    // 某个纹理单元的实际状态，必须把该绑定点登记为实际句柄（解绑后为 0），否则镜像
    // 会停留在旧句柄上 ⇒ 后继 gl_bind_cached 对该绑定点误判命中而跳过 bind ⇒ 着色器
    // 读到空绑定点且全程报 success（静默错值）。
    inline void gl_bind_state_set(uint8_t kind, uint64_t index, GLuint handle) {
        g_gl_bind_state.bound[gl_bind_key(kind, index)] = handle;
    }

    // 按键擦除单个镜像条目：语义为"本绑定点当前状态未知（非镜像所记）"，后继
    // gl_bind_cached 必然未命中而多执行一次真 bind —— 只多绑、不误跳（安全方向）。
    // 用于隐式绑定路径的"绑"端：此刻该绑定点已被本对象占用，旧镜像值必然过期。
    inline void gl_bind_state_erase_key(uint8_t kind, uint64_t index) {
        g_gl_bind_state.bound.erase(gl_bind_key(kind, index));
    }

    // 读取当前活跃纹理单元编号（相对 GL_TEXTURE0 的偏移）。隐式绑定路径（gl_texture
    // 构造函数 / gl_texture::upload_data —— 即规则③封闭清单的两项，不接受 unit 参数、
    // 直接调 glBindTexture 的路径）改的正是
    // 「当前活跃单元」，故需先读出它才能精准修正对应的镜像条目 —— 只修正单条目，
    // 而非 reset_gl_bind_state()：后者会让 T15 镜像缓存全量失效，而这些路径恰在
    // UI 建纹理 / 上传贴图的热路径上（正确但无必要的性能退化）。
    inline uint32_t gl_current_texture_unit() {
        GLint active = static_cast<GLint>(GL_TEXTURE0);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        const GLint unit = active - static_cast<GLint>(GL_TEXTURE0);
        return unit > 0 ? static_cast<uint32_t>(unit) : 0u;
    }

} // namespace opengl
} // namespace rhi
