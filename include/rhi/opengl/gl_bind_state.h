#pragma once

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

namespace rhi {
namespace opengl {

    // ==================== GL 绑定状态镜像 ====================
    // GL 的绑定是上下文状态：glBindBufferBase/glBindTexture/glBindSampler/glBindImageTexture
    // 的设置跨 dispatch 保留（glFinish 后仍有效）。维护一份"实际已绑定"的镜像表，
    // 相同 (绑定点 → 句柄) 再次 bind 时直接跳过，减少每 dispatch 的重复驱动调用。
    // 正确性保证：所有经由本后端发出的绑定都登记到镜像；仅当镜像中该绑定点已是同一
    // 句柄时才跳过。
    //
    // 镜像失效规则（两条，缺一不可）：
    //   ① 上下文（重新）创建后必须调用 reset_gl_bind_state() 清空镜像，否则旧上下文
    //      的句柄残留可能导致"该绑而未绑"的误跳。
    //   ② GL 对象被 glDelete* 真正销毁时必须调用 gl_bind_state_erase_handle() 清除该
    //      句柄的全部条目：GL 规范规定删除对象会同时解除它在所有绑定点的绑定，而对象
    //      名字（GLuint）会被后续 glGen* 复用。若不清除，复用同名的新对象绑到同一绑定
    //      点时会被误判为"已绑定"而跳过 bind，但该绑定点实际为空（旧对象删除时已解除
    //      绑定）⇒ 着色器读该绑定点得 0 / 写入被丢弃，且全程报 success（静默错值）。
    //      注意不能以"命中时校验句柄仍有效（glIsBuffer 等）"替代本条：句柄被复用后
    //      新对象确实存在，校验照样通过，误跳依旧发生。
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

    // 查询并登记绑定：镜像命中（该绑定点已绑同一句柄）返回 true，调用方跳过真正的
    // bind 调用；未命中则先登记镜像再返回 false，调用方执行 bind 后状态与镜像一致
    inline bool gl_bind_cached(uint8_t kind, uint64_t index, GLuint handle) {
        const uint64_t key = (uint64_t(kind) << 56) | index;
        auto it = g_gl_bind_state.bound.find(key);
        if (it != g_gl_bind_state.bound.end() && it->second == handle) {
            return true;
        }
        g_gl_bind_state.bound[key] = handle;
        return false;
    }

} // namespace opengl
} // namespace rhi
