#ifndef DSWY_COMMUNICATION_LLAMA_DETAIL_STREAM_CODEC_HPP
#define DSWY_COMMUNICATION_LLAMA_DETAIL_STREAM_CODEC_HPP
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif
#ifndef MYLIB_COMMUNICATION_LLAMA_DETAIL_STREAM_CODEC_HPP
#  define MYLIB_COMMUNICATION_LLAMA_DETAIL_STREAM_CODEC_HPP
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace comm {
namespace llama {
namespace detail {

// 增量 chunked 解码器：按读取块喂入字节，输出解码后的字节。
// 不缓存完整响应体；解码状态在多次 feed 调用间保持。
// 结构非法时 ok=false，合法但等待更多字节时 waiting=true。
class DSWY_API ChunkedDecoder {
public:
    bool feed(std::string_view bytes, std::string& out, bool& waiting, bool& finished);

private:
    enum class Phase { size, data, data_crlf, trailer };

    Phase phase_ = Phase::size;
    std::size_t remaining_ = 0;
    std::string buffer_;
};

// SSE 事件：data 字段的多行按规范以换行拼接；event/id/retry 字段忽略。
struct SseEvent {
    std::string data;
};

// 增量 SSE 解析器：按换行拆分输入，收集一个空行之前的 data 行。
// 每个完整事件通过 on_event 回调返回；末尾未闭合事件留在内部缓冲。
class DSWY_API SseParser {
public:
    using EventHandler = void (*)(const SseEvent& event, void* context);

    void feed(std::string_view bytes, EventHandler on_event, void* context);

    // 流结束但未以空行收尾时，冲刷尚未派发的最后一个事件。
    void flush(EventHandler on_event, void* context);

private:
    void dispatch_line(const std::string& line, EventHandler on_event, void* context);

    std::string buffer_;
    std::vector<std::string> data_lines_;
};

}  // namespace detail
}  // namespace llama
}  // namespace comm

#endif  // MYLIB_COMMUNICATION_LLAMA_DETAIL_STREAM_CODEC_HPP
