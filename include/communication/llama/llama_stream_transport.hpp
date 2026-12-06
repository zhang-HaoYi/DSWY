#ifndef MYLIB_COMMUNICATION_LLAMA_LLAMA_STREAM_TRANSPORT_HPP
#define MYLIB_COMMUNICATION_LLAMA_LLAMA_STREAM_TRANSPORT_HPP

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "communication/llama/llama_transport.hpp"
#include "config.hpp"

namespace comm {
namespace llama {

// 流式 HTTP 响应事件：data 行解析后的结果，或传输结束 / 错误通知。
struct StreamEvent {
    enum class Type {
        data,
        done,
        error,
    };

    Type type = Type::data;
    std::string data;
};

// 流式 HTTP 传输回调：每收到一个完整 SSE 事件回调一次。
// 事件边界为流末（end 事件）或错误（error 事件），回调后传输结束。
using StreamCallback = std::function<void(const StreamEvent&)>;

// 通用流式 HTTP 传输接口。
// 与收齐式 HttpTransport 并列：send() 在读取响应体期间逐块解析并按 SSE 事件回调，
// 不在内存中堆叠完整响应体。
class MYLIB_API StreamTransport {
public:
    virtual ~StreamTransport() = default;

    // 发送流式请求并按事件回调。返回成功仅表示请求已被接受并开始流式处理，
    // 流末 / 错误均通过回调的 done / error 事件通知。
    virtual llama_result<void> send_stream(const HttpRequest& request, StreamCallback callback) = 0;
};

// 构造基于 socket 的通用流式 HTTP 传输实现。
// 该实现直接走 socket 读取响应体，绕开 http_client 的 chunked 4096 静默截断缺陷；
// 流式传输不依赖 EOF 判定结束，仅依据 SSE 事件边界（流末 data:[DONE] 或 HTTP 层结束）。
MYLIB_API std::shared_ptr<StreamTransport> make_stream_socket_transport();

}  // namespace llama
}  // namespace comm

#endif  // MYLIB_COMMUNICATION_LLAMA_LLAMA_STREAM_TRANSPORT_HPP
