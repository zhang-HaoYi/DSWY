#include <debug/stacktrace.hpp>

#include <windows.h>

namespace debug {

void capture_stack_frames(std::vector<stack_frame>& out_frames,
                          int skip_frames, int max_frames) {
#ifdef NDEBUG
    // Release 模式：空实现，不产生任何帧
    (void)skip_frames;
    (void)max_frames;
    out_frames.clear();
    return;
#endif
    // Debug 模式：真实捕获
    void* addresses[64];
    if (max_frames > 64) max_frames = 64;

    // skip_frames + 1 跳过本函数自身的帧
    USHORT count = CaptureStackBackTrace(
        static_cast<DWORD>(skip_frames + 1),
        static_cast<DWORD>(max_frames),
        addresses, nullptr);

    out_frames.clear();
    out_frames.reserve(count);
    for (USHORT i = 0; i < count; ++i) {
        stack_frame frame;
        frame.address = addresses[i];
        out_frames.push_back(frame);
    }
}

} // namespace debug
