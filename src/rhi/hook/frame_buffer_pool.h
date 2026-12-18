#pragma once

// frame_buffer_pool.h - rhi::hook 内部：帧缓冲租借（runtime MemoryToken + BufferPool）
//
// 纪律（方案 T2 / C14）：
//   · 缓冲来自 runtime::memory::MemoryToken + BufferPool，进程级惰性单例；
//   · 回调只在租借期内持有裸指针，产出立刻拷入调用方持有的 std::vector
//     （所有权对象），离开函数后无任何裸指针跨线程逃逸；
//   · 不自行 init/shut_down 线程池，不在本层提交异步任务（抓帧在 present
//     调用点同步完成，异步分发留给上层联合库）。

#include "runtime/memory/buffer_pool.hpp"
#include "runtime/memory/memory_token.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace rhi {
namespace hook {
namespace detail {

    /// 帧缓冲配置：池块大小按常见 1080p RGBA8 取整，预算给若干块 + 大帧余量。
    inline constexpr size_t kHookFrameBlockBytes = 1920u * 1080u * 4u;
    inline constexpr size_t kHookFrameBudgetBytes = 64u * 1024u * 1024u;
    inline constexpr size_t kHookFramePoolBlocks = 2u;

    /// 进程级缓冲上下文（inline 函数局部静态，跨 TU 同址、无初始化顺序问题）。
    inline runtime::memory::MemoryToken& hook_frame_token() {
        static runtime::memory::MemoryToken token("rhi_hook_frame", kHookFrameBudgetBytes);
        return token;
    }

    inline runtime::memory::BufferPool& hook_frame_pool() {
        static runtime::memory::BufferPool pool(
            hook_frame_token(), kHookFrameBlockBytes, kHookFramePoolBlocks);
        return pool;
    }

    /// 一次租借：优先取池块，超出块大小时退回 MemoryToken 直接分配。
    /// 析构即归还，绝不跨线程持有裸指针。
    class frame_buffer_lease {
    public:
        explicit frame_buffer_lease(size_t need_bytes)
            : need_bytes_(need_bytes) {
            if (need_bytes_ == 0) {
                return;
            }
            if (need_bytes_ <= kHookFrameBlockBytes) {
                block_ = hook_frame_pool().get_buffer();
                from_pool_ = block_ != nullptr;
            }
            if (!block_) {
                // 大帧 / 池耗尽：降级到令牌直接分配，仍由本对象归还。
                block_ = hook_frame_token().allocate(need_bytes_);
                from_token_ = block_ != nullptr;
            }
        }

        ~frame_buffer_lease() {
            if (!block_) return;
            if (from_pool_) {
                hook_frame_pool().release_buffer(block_);
            } else if (from_token_) {
                hook_frame_token().deallocate(block_, need_bytes_);
            }
        }

        frame_buffer_lease(const frame_buffer_lease&) = delete;
        frame_buffer_lease& operator=(const frame_buffer_lease&) = delete;

        void* data() const { return block_; }
        explicit operator bool() const { return block_ != nullptr; }

    private:
        size_t need_bytes_ = 0;
        void* block_ = nullptr;
        bool from_pool_ = false;
        bool from_token_ = false;
    };

} // namespace detail
} // namespace hook
} // namespace rhi
