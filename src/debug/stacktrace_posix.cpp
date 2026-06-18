#include <debug/stacktrace.hpp>

#include <cstring>

#ifdef __linux__
#  include <execinfo.h>
#  include <cxxabi.h>
#  include <dlfcn.h>
#elif defined(__APPLE__)
#  include <execinfo.h>
#  include <cxxabi.h>
#  include <dlfcn.h>
#endif

namespace debug {

void capture_stack_frames(std::vector<stack_frame>& out_frames,
                          int skip_frames, int max_frames) {
#ifdef NDEBUG
    // Release 模式：空实现
    (void)skip_frames;
    (void)max_frames;
    out_frames.clear();
    return;
#endif
    // Debug 模式：真实捕获
    void* addresses[128];
    if (max_frames > 128) max_frames = 128;

    int count = ::backtrace(addresses, max_frames);
    if (count <= 0) {
        out_frames.clear();
        return;
    }

    // skip_frames + 1 跳过本函数
    int start = skip_frames + 1;
    if (start >= count) {
        out_frames.clear();
        return;
    }

    out_frames.clear();
    out_frames.reserve(static_cast<std::size_t>(count - start));
    for (int i = start; i < count; ++i) {
        stack_frame frame;
        frame.address = addresses[i];
        out_frames.push_back(frame);
    }
}

} // namespace debug
