// gl_buffer_pool.h - OpenGL 显存缓冲池实现
//
// 设计要点：
//   - 2 幂分桶：按请求字节数向上取整到最近的 2 幂（最小 1KB）作为桶大小，
//     每个桶维护一条空闲 free list，同尺寸请求稳定复用，跨尺寸不互借
//   - 延迟退役：release 不立即销毁，而是进入 pending 队列并标记当前提交序号；
//     retire_until(submit_seq) 确认该序号及以前的提交已由 GPU 完成后才把
//     缓冲退回空闲表（可复用），物理回收通过 glDeleteBuffers 在超驻留上限时触发
//   - 代次标记：每个池化缓冲带代次计数，每次复用 +1，与延迟退役共同防止
//     "GPU 未读完即复用"；代次可通过 get_generation 查询用于诊断与测试
//   - 生命周期：归还路径挂在 shared_ptr<rhi::buffer> 自定义删除器上——
//     gpu_tensor 析构（最后引用释放）即自动回池，无需显式调用 release
//
// 依赖 GL 上下文：gl_buffer 构造/析构使用 glGenBuffers/glBufferData/glDeleteBuffers，
// 必须在 GL 上下文激活期间使用（与 gpu_device_manager 生命周期一致）。

#pragma once

#include "../buffer_pool.h"
#include "gl_resources.h"
#include <deque>
#include <unordered_map>
#include <vector>
#include <cstdint>

namespace rhi {
namespace opengl {

// OpenGL 显存缓冲池
class gl_buffer_pool : public rhi::buffer_pool,
                       public std::enable_shared_from_this<gl_buffer_pool> {
public:
    explicit gl_buffer_pool(size_t max_free_per_bucket = 8)
        : m_max_free_per_bucket(max_free_per_bucket) {}

    ~gl_buffer_pool() override {
        // 池销毁：物理回收全部未归还缓冲（glDeleteBuffers 由 gl_buffer 析构完成）
        for (auto& [key, list] : m_free) {
            for (rhi::buffer* b : list) delete b;
        }
        for (auto& e : m_pending) {
            delete e.buf;
        }
        m_free.clear();
        m_pending.clear();
    }

    // ---- rhi::buffer_pool 接口实现 ----

    AI::network::gpu::gpu_tensor acquire(size_t size_bytes) override {
        AI::network::gpu::gpu_tensor t;
        t.element_count = size_bytes / sizeof(float);
        t.host_data.resize(t.element_count, 0.0f);

        rhi::buffer* raw = obtain_raw(size_bytes);
        if (!raw) {
            // 显存分配失败（GL_OUT_OF_MEMORY）：返回空 buffer 并显式告警，不得静默继续
            print(MES::_war, "<GL_Buffer_Pool> acquire 失败：{} 字节显存分配 OOM，返回空 buffer",
                  size_bytes);
            return t;
        }
        // 自定义删除器：最后引用析构时归还池（进 pending），而非 glDeleteBuffers
        // 捕获 shared_ptr 保证池生命周期不短于任何在途缓冲
        std::shared_ptr<gl_buffer_pool> self = shared_from_this();
        t.buffer = std::shared_ptr<rhi::buffer>(raw, [self](rhi::buffer* b) {
            self->retire_raw(b);
        });
        return t;
    }

    void release(AI::network::gpu::gpu_tensor buf) override {
        // 显式归还：与 gpu_tensor 析构触发的删除器语义一致
        // （若仍有其他副本共享 buffer，仅在最后引用释放时真正回池）
        if (buf.buffer) {
            buf.buffer.reset();
        }
    }

    void retire_until(uint64_t submit_seq) override {
        while (!m_pending.empty() && m_pending.front().release_seq <= submit_seq) {
            rhi::buffer* buf = m_pending.front().buf;
            m_pending.pop_front();

            size_t key = bucket_key(buf->get_size());
            auto& free_list = m_free[key];
            if (free_list.size() >= m_max_free_per_bucket) {
                // 桶空闲超上限：glDeleteBuffers 物理回收，控制显存驻留
                m_generation.erase(buf);
                delete buf;
            } else {
                free_list.push_back(buf);
            }
        }
    }

    uint64_t current_submit_seq() const override { return m_submit_seq; }

    // 清空池内全部缓冲并复位统计（测试隔离 / 重建用）
    // 注：仍在用户侧存活的缓冲不受影响（其删除器持有池 shared_ptr，归还时正常入队）
    void reset() {
        for (auto& [key, list] : m_free) {
            for (rhi::buffer* b : list) delete b;
        }
        for (auto& e : m_pending) {
            delete e.buf;
        }
        m_free.clear();
        m_pending.clear();
        m_generation.clear();
        m_created_count = 0;
        m_reused_count = 0;
        m_submit_seq = 0;
    }

    // ---- 诊断/测试访问器 ----

    // 累计新建的 GL 缓冲对象数（池空时通过 glGenBuffers+glBufferData 创建）
    size_t created_count() const { return m_created_count; }
    // 累计命中空闲表复用的次数
    size_t reused_count() const { return m_reused_count; }
    // 当前空闲表缓冲总数（可复用）
    size_t free_count() const {
        size_t n = 0;
        for (auto& [key, list] : m_free) n += list.size();
        return n;
    }
    // 当前 pending 延迟退役队列长度（未确认，不可复用）
    size_t pending_count() const { return m_pending.size(); }
    // 查询缓冲代次（未池化的缓冲返回 0）
    uint32_t get_generation(const rhi::buffer* buf) const {
        auto it = m_generation.find(buf);
        return it == m_generation.end() ? 0u : it->second;
    }

private:
    // 2 幂分桶：返回 >= size_bytes 的最小 2 幂（最小桶 1KB）
    static size_t bucket_key(size_t size_bytes) {
        size_t key = 1024;
        while (key < size_bytes) key <<= 1;
        return key;
    }

    // 池内取缓冲：空闲表命中则复用（代次 +1），否则新建 gl_buffer
    rhi::buffer* obtain_raw(size_t size_bytes) {
        size_t key = bucket_key(size_bytes);
        auto& free_list = m_free[key];
        if (!free_list.empty()) {
            rhi::buffer* buf = free_list.back();
            free_list.pop_back();
            ++m_generation[buf];
            ++m_reused_count;
            return buf;
        }
        // 池空：glGenBuffers + glBufferData 新建
        // T3：分配失败显式检测——glBufferData 返回 GL_OUT_OF_MEMORY 时打印显式错误
        // 日志并返回 nullptr（acquire 侧转为空 buffer + 告警），不得静默继续
        while (glGetError() != GL_NO_ERROR) {}  // 清空历史错误队列
        auto* buf = new gl_buffer(key, rhi::buffer_type::storage,
                                  rhi::buffer_usage::storage_buffer,
                                  rhi::memory_property::host_visible);
        if (glGetError() == GL_OUT_OF_MEMORY) {
            print(MES::_err, "<GL_Buffer_Pool> glBufferData 显存分配失败: GL_OUT_OF_MEMORY "
                  "(请求 {} 字节, 桶 {} 字节)", size_bytes, key);
            delete buf;
            return nullptr;
        }
        m_generation[buf] = 1;
        ++m_created_count;
        return buf;
    }

    // 归还底层缓冲到 pending 延迟退役队列（标记当前提交序号）
    void retire_raw(rhi::buffer* raw) {
        m_pending.push_back({raw, m_submit_seq});
    }

    // pending 延迟退役队列：release_seq 为归还时的提交序号
    struct pending_entry {
        rhi::buffer* buf;
        uint64_t release_seq;
    };

    // 分桶空闲表：key = 桶大小字节（2 幂）
    std::unordered_map<size_t, std::vector<rhi::buffer*>> m_free;
    std::deque<pending_entry> m_pending;
    // 代次标记：防止 GPU 未读完即复用
    std::unordered_map<const rhi::buffer*, uint32_t> m_generation;

    size_t m_created_count = 0;
    size_t m_reused_count = 0;
    // 每个桶最多驻留的空闲缓冲数，超出部分在 retire_until 时物理回收
    size_t m_max_free_per_bucket = 8;
};

} // namespace opengl
} // namespace rhi
