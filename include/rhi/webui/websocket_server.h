#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../../config.hpp"
#include "../../network/tcp_server.hpp"
#include "../../message/print.hpp"
#include <functional>
#include <map>
#include <vector>
#include <string>
#include <thread>
#include <atomic>
#include <mutex>
#include <cstdint>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace webui {

struct WebSocketFrame {
    bool fin;
    uint8_t opcode;
    bool mask;
    uint64_t payload_length;
    std::vector<uint8_t> masking_key;
    std::vector<uint8_t> payload;
};

enum class OpCode : uint8_t {
    Continuation = 0x0,
    Text = 0x1,
    Binary = 0x2,
    Close = 0x8,
    Ping = 0x9,
    Pong = 0xA
};

class DSWY_API WebSocketServer {
public:
    using MessageCallback = std::function<void(int client_id, const std::string& message)>;
    using BinaryCallback = std::function<void(int client_id, const std::vector<uint8_t>& data)>;
    using ConnectionCallback = std::function<void(int client_id)>;
    using DisconnectionCallback = std::function<void(int client_id)>;

    WebSocketServer(uint16_t port = 8080);
    ~WebSocketServer();

    bool start();
    void stop();
    bool is_running() const;

    void send_text(int client_id, const std::string& message);
    void send_binary(int client_id, const std::vector<uint8_t>& data);
    void broadcast_text(const std::string& message);
    void broadcast_binary(const std::vector<uint8_t>& data);

    void set_message_callback(MessageCallback callback);
    void set_binary_callback(BinaryCallback callback);
    void set_connection_callback(ConnectionCallback callback);
    void set_disconnection_callback(DisconnectionCallback callback);

    std::vector<int> get_connected_clients() const;
    size_t get_client_count() const;

private:
    void handle_client(int client_id, network::tcp_client* client);
    bool perform_handshake(network::tcp_client* client);
    WebSocketFrame parse_frame(const uint8_t* data, size_t length, size_t& bytes_consumed);
    std::vector<uint8_t> build_frame(OpCode opcode, const std::vector<uint8_t>& payload, bool mask = false);
    std::string compute_accept_key(const std::string& client_key);

    uint16_t port_;
    std::atomic<bool> running_;
    std::unique_ptr<network::tcp_server> server_;
    std::map<int, std::unique_ptr<network::tcp_client>> clients_;
    mutable std::mutex clients_mutex_;
    std::atomic<int> next_client_id_;

    MessageCallback message_callback_;
    BinaryCallback binary_callback_;
    ConnectionCallback connection_callback_;
    DisconnectionCallback disconnection_callback_;
};

inline WebSocketServer::WebSocketServer(uint16_t port)
    : port_(port)
    , running_(false)
    , next_client_id_(1) {
    print(MES::_log, "<WebSocketServer> WebSocket服务器创建，端口: " + std::to_string(port));
}

inline WebSocketServer::~WebSocketServer() {
    stop();
}

inline bool WebSocketServer::start() {
    if (running_) {
        print(MES::_war, "<WebSocketServer> 服务器已在运行");
        return true;
    }

    server_ = std::make_unique<network::tcp_server>();
    
    server_->set_on_client_connected([this](network::handle_type client_socket, const network::address& addr) {
        auto client = std::make_unique<network::tcp_client>(client_socket, addr);
        int client_id = next_client_id_++;
        
        std::lock_guard<std::mutex> lock(clients_mutex_);
        clients_[client_id] = std::move(client);
        
        print(MES::_inf, "<WebSocketServer> 客户端连接: " + std::to_string(client_id));
        
        if (connection_callback_) {
            connection_callback_(client_id);
        }
        
        auto* raw_client = clients_[client_id].get();
        std::thread(&WebSocketServer::handle_client, this, client_id, raw_client).detach();
    });

    auto result = server_->listen(port_);
    if (!result.success) {
        print(MES::_err, "<WebSocketServer> 启动失败: " + result.error_message);
        return false;
    }

    running_ = true;
    print(MES::_inf, "<WebSocketServer> 服务器启动成功，监听端口: " + std::to_string(port_));
    return true;
}

inline void WebSocketServer::stop() {
    if (!running_) return;

    running_ = false;
    
    {
        std::lock_guard<std::mutex> lock(clients_mutex_);
        for (auto& pair : clients_) {
            if (pair.second) {
                pair.second->disconnect();
            }
        }
        clients_.clear();
    }
    
    if (server_) {
        server_->stop();
        server_.reset();
    }
    
    print(MES::_inf, "<WebSocketServer> 服务器已停止");
}

inline bool WebSocketServer::is_running() const {
    return running_;
}

inline void WebSocketServer::handle_client(int client_id, network::tcp_client* client) {
    if (!perform_handshake(client)) {
        print(MES::_err, "<WebSocketServer> WebSocket握手失败: " + std::to_string(client_id));
        
        std::lock_guard<std::mutex> lock(clients_mutex_);
        clients_.erase(client_id);
        
        if (disconnection_callback_) {
            disconnection_callback_(client_id);
        }
        return;
    }

    print(MES::_inf, "<WebSocketServer> WebSocket连接建立: " + std::to_string(client_id));

    std::vector<uint8_t> buffer(4096);
    std::vector<uint8_t> accumulated_data;

    print(MES::_log, "<WebSocketServer> 开始监听客户端消息: " + std::to_string(client_id));

    while (running_ && client && client->is_connected()) {
        size_t bytes_received = 0;
        auto result = client->receive_data(buffer.data(), buffer.size(), bytes_received);
        
        print(MES::_log, "<WebSocketServer> 接收结果: success=" + std::string(result.success ? "true" : "false") + 
              ", bytes=" + std::to_string(bytes_received));
        
        if (!result.success || bytes_received == 0) {
            print(MES::_log, "<WebSocketServer> 连接关闭或接收失败");
            break;
        }

        accumulated_data.insert(accumulated_data.end(), buffer.begin(), buffer.begin() + bytes_received);

        size_t offset = 0;
        while (offset < accumulated_data.size()) {
            size_t bytes_consumed = 0;
            auto frame = parse_frame(accumulated_data.data() + offset, accumulated_data.size() - offset, bytes_consumed);
            
            if (bytes_consumed == 0) {
                break;
            }

            offset += bytes_consumed;

            switch (static_cast<OpCode>(frame.opcode)) {
                case OpCode::Text: {
                    std::string message(frame.payload.begin(), frame.payload.end());
                    print(MES::_log, "<WebSocketServer> 收到文本消息: " + message);
                    if (message_callback_) {
                        message_callback_(client_id, message);
                    }
                    break;
                }
                case OpCode::Binary: {
                    print(MES::_log, "<WebSocketServer> 收到二进制数据，大小: " + std::to_string(frame.payload.size()));
                    if (binary_callback_) {
                        binary_callback_(client_id, frame.payload);
                    }
                    break;
                }
                case OpCode::Ping: {
                    auto pong_frame = build_frame(OpCode::Pong, frame.payload);
                    client->send_data(pong_frame.data(), pong_frame.size());
                    break;
                }
                case OpCode::Close: {
                    auto close_frame = build_frame(OpCode::Close, {});
                    client->send_data(close_frame.data(), close_frame.size());
                    client->disconnect();
                    break;
                }
                default:
                    break;
            }
        }

        if (offset > 0 && offset < accumulated_data.size()) {
            accumulated_data.erase(accumulated_data.begin(), accumulated_data.begin() + offset);
        } else if (offset == accumulated_data.size()) {
            accumulated_data.clear();
        }
    }

    print(MES::_inf, "<WebSocketServer> 客户端断开连接: " + std::to_string(client_id));
    
    {
        std::lock_guard<std::mutex> lock(clients_mutex_);
        clients_.erase(client_id);
    }
    
    if (disconnection_callback_) {
        disconnection_callback_(client_id);
    }
}

inline bool WebSocketServer::perform_handshake(network::tcp_client* client) {
    std::vector<uint8_t> buffer(2048);
    size_t bytes_received = 0;
    
    auto result = client->receive_data(buffer.data(), buffer.size(), bytes_received);
    if (!result.success || bytes_received == 0) {
        print(MES::_err, "<WebSocketServer> 接收数据失败");
        return false;
    }

    std::string request(reinterpret_cast<char*>(buffer.data()), bytes_received);
    print(MES::_log, "<WebSocketServer> 收到握手请求 (" + std::to_string(bytes_received) + " bytes)");
    size_t preview_len = (request.length() > 200) ? 200 : request.length();
    print(MES::_log, "请求内容:\n" + request.substr(0, preview_len));
    
    if (request.find("Upgrade: websocket") == std::string::npos && 
        request.find("upgrade: websocket") == std::string::npos) {
        print(MES::_err, "<WebSocketServer> 不是WebSocket升级请求");
        return false;
    }

    size_t key_pos = request.find("Sec-WebSocket-Key: ");
    if (key_pos == std::string::npos) {
        key_pos = request.find("Sec-WebSocket-Key:");
        if (key_pos == std::string::npos) {
            print(MES::_err, "<WebSocketServer> 未找到Sec-WebSocket-Key");
            return false;
        }
        key_pos += 18;
    } else {
        key_pos += 19;
    }
    
    size_t key_end = request.find("\r\n", key_pos);
    if (key_end == std::string::npos) {
        print(MES::_err, "<WebSocketServer> WebSocket Key格式错误");
        return false;
    }
    
    std::string client_key = request.substr(key_pos, key_end - key_pos);
    // 去除前后空格
    size_t start = client_key.find_first_not_of(" \t");
    size_t end = client_key.find_last_not_of(" \t\r\n");
    if (start != std::string::npos && end != std::string::npos) {
        client_key = client_key.substr(start, end - start + 1);
    }
    
    print(MES::_log, "<WebSocketServer> Client Key: " + client_key);

    std::string accept_key = compute_accept_key(client_key);
    print(MES::_log, "<WebSocketServer> Accept Key: " + accept_key);

    std::string response = 
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: " + accept_key + "\r\n"
        "Sec-WebSocket-Version: 13\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "\r\n";

    print(MES::_log, "<WebSocketServer> 发送握手响应");
    print(MES::_log, "响应内容:\n" + response.substr(0, response.length() > 200 ? 200 : response.length()));
    
    auto send_result = client->send_data(reinterpret_cast<const uint8_t*>(response.c_str()), response.size());
    if (!send_result.success) {
        print(MES::_err, "<WebSocketServer> 发送响应失败");
        return false;
    }
    
    print(MES::_inf, "<WebSocketServer> WebSocket握手成功");
    return true;
}

inline WebSocketFrame WebSocketServer::parse_frame(const uint8_t* data, size_t length, size_t& bytes_consumed) {
    WebSocketFrame frame;
    bytes_consumed = 0;

    if (length < 2) {
        return frame;
    }

    frame.fin = (data[0] & 0x80) != 0;
    frame.opcode = data[0] & 0x0F;
    frame.mask = (data[1] & 0x80) != 0;
    
    uint8_t payload_len = data[1] & 0x7F;
    size_t header_size = 2;

    if (payload_len == 126) {
        if (length < 4) return frame;
        frame.payload_length = (static_cast<uint16_t>(data[2]) << 8) | data[3];
        header_size = 4;
    } else if (payload_len == 127) {
        if (length < 10) return frame;
        frame.payload_length = 0;
        for (int i = 0; i < 8; ++i) {
            frame.payload_length = (frame.payload_length << 8) | data[2 + i];
        }
        header_size = 10;
    } else {
        frame.payload_length = payload_len;
    }

    if (frame.mask) {
        if (length < header_size + 4) return frame;
        frame.masking_key.assign(data + header_size, data + header_size + 4);
        header_size += 4;
    }

    if (length < header_size + frame.payload_length) {
        return frame;
    }

    frame.payload.assign(data + header_size, data + header_size + frame.payload_length);
    
    if (frame.mask) {
        for (size_t i = 0; i < frame.payload.size(); ++i) {
            frame.payload[i] ^= frame.masking_key[i % 4];
        }
    }

    bytes_consumed = header_size + frame.payload_length;
    return frame;
}

inline std::vector<uint8_t> WebSocketServer::build_frame(OpCode opcode, const std::vector<uint8_t>& payload, [[maybe_unused]] bool mask) {
    std::vector<uint8_t> frame;
    
    frame.push_back(0x80 | static_cast<uint8_t>(opcode));
    
    if (payload.size() <= 125) {
        frame.push_back(static_cast<uint8_t>(payload.size()));
    } else if (payload.size() <= 65535) {
        frame.push_back(126);
        frame.push_back(static_cast<uint8_t>((payload.size() >> 8) & 0xFF));
        frame.push_back(static_cast<uint8_t>(payload.size() & 0xFF));
    } else {
        frame.push_back(127);
        for (int i = 7; i >= 0; --i) {
            frame.push_back(static_cast<uint8_t>((payload.size() >> (i * 8)) & 0xFF));
        }
    }
    
    frame.insert(frame.end(), payload.begin(), payload.end());
    
    return frame;
}

inline std::string WebSocketServer::compute_accept_key(const std::string& client_key) {
    std::string combined = client_key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    
    // SHA-1实现
    uint32_t h0 = 0x67452301;
    uint32_t h1 = 0xEFCDAB89;
    uint32_t h2 = 0x98BADCFE;
    uint32_t h3 = 0x10325476;
    uint32_t h4 = 0xC3D2E1F0;
    
    std::vector<uint8_t> message(combined.begin(), combined.end());
    uint64_t original_len = message.size() * 8;
    
    message.push_back(0x80);
    while ((message.size() % 64) != 56) {
        message.push_back(0x00);
    }
    
    for (int i = 7; i >= 0; --i) {
        message.push_back(static_cast<uint8_t>((original_len >> (i * 8)) & 0xFF));
    }
    
    for (size_t chunk = 0; chunk < message.size(); chunk += 64) {
        uint32_t w[80];
        
        for (size_t i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(message[chunk + i * 4]) << 24) |
                   (static_cast<uint32_t>(message[chunk + i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(message[chunk + i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(message[chunk + i * 4 + 3]);
        }
        
        for (size_t i = 16; i < 80; ++i) {
            uint32_t temp = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16];
            w[i] = (temp << 1) | (temp >> 31);
        }
        
        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        
        for (size_t i = 0; i < 80; ++i) {
            uint32_t f, k;
            
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDC;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6;
            }
            
            uint32_t temp = ((a << 5) | (a >> 27)) + f + e + k + w[i];
            e = d;
            d = c;
            c = (b << 30) | (b >> 2);
            b = a;
            a = temp;
        }
        
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }
    
    unsigned char hash[20];
    hash[0] = (h0 >> 24) & 0xFF;
    hash[1] = (h0 >> 16) & 0xFF;
    hash[2] = (h0 >> 8) & 0xFF;
    hash[3] = h0 & 0xFF;
    hash[4] = (h1 >> 24) & 0xFF;
    hash[5] = (h1 >> 16) & 0xFF;
    hash[6] = (h1 >> 8) & 0xFF;
    hash[7] = h1 & 0xFF;
    hash[8] = (h2 >> 24) & 0xFF;
    hash[9] = (h2 >> 16) & 0xFF;
    hash[10] = (h2 >> 8) & 0xFF;
    hash[11] = h2 & 0xFF;
    hash[12] = (h3 >> 24) & 0xFF;
    hash[13] = (h3 >> 16) & 0xFF;
    hash[14] = (h3 >> 8) & 0xFF;
    hash[15] = h3 & 0xFF;
    hash[16] = (h4 >> 24) & 0xFF;
    hash[17] = (h4 >> 16) & 0xFF;
    hash[18] = (h4 >> 8) & 0xFF;
    hash[19] = h4 & 0xFF;

    // Base64编码
    static const char base64_chars[] = 
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    
    std::string result;
    result.reserve(28);
    
    for (size_t i = 0; i < 20; i += 3) {
        unsigned int n = (hash[i] << 16) | 
                        ((i + 1 < 20) ? (hash[i + 1] << 8) : 0) | 
                        ((i + 2 < 20) ? hash[i + 2] : 0);
        
        result.push_back(base64_chars[(n >> 18) & 0x3F]);
        result.push_back(base64_chars[(n >> 12) & 0x3F]);
        result.push_back((i + 1 < 20) ? base64_chars[(n >> 6) & 0x3F] : '=');
        result.push_back((i + 2 < 20) ? base64_chars[n & 0x3F] : '=');
    }
    
    return result;
}

inline void WebSocketServer::send_text(int client_id, const std::string& message) {
    std::lock_guard<std::mutex> lock(clients_mutex_);
    
    auto it = clients_.find(client_id);
    if (it != clients_.end() && it->second && it->second->is_connected()) {
        std::vector<uint8_t> payload(message.begin(), message.end());
        auto frame = build_frame(OpCode::Text, payload);
        it->second->send_data(frame.data(), frame.size());
    }
}

inline void WebSocketServer::send_binary(int client_id, const std::vector<uint8_t>& data) {
    std::lock_guard<std::mutex> lock(clients_mutex_);
    
    auto it = clients_.find(client_id);
    if (it != clients_.end() && it->second && it->second->is_connected()) {
        auto frame = build_frame(OpCode::Binary, data);
        it->second->send_data(frame.data(), frame.size());
    }
}

inline void WebSocketServer::broadcast_text(const std::string& message) {
    std::lock_guard<std::mutex> lock(clients_mutex_);
    
    std::vector<uint8_t> payload(message.begin(), message.end());
    auto frame = build_frame(OpCode::Text, payload);
    
    for (auto& pair : clients_) {
        if (pair.second && pair.second->is_connected()) {
            pair.second->send_data(frame.data(), frame.size());
        }
    }
}

inline void WebSocketServer::broadcast_binary(const std::vector<uint8_t>& data) {
    std::lock_guard<std::mutex> lock(clients_mutex_);
    
    auto frame = build_frame(OpCode::Binary, data);
    
    for (auto& pair : clients_) {
        if (pair.second && pair.second->is_connected()) {
            pair.second->send_data(frame.data(), frame.size());
        }
    }
}

inline void WebSocketServer::set_message_callback(MessageCallback callback) {
    message_callback_ = std::move(callback);
}

inline void WebSocketServer::set_binary_callback(BinaryCallback callback) {
    binary_callback_ = std::move(callback);
}

inline void WebSocketServer::set_connection_callback(ConnectionCallback callback) {
    connection_callback_ = std::move(callback);
}

inline void WebSocketServer::set_disconnection_callback(DisconnectionCallback callback) {
    disconnection_callback_ = std::move(callback);
}

inline std::vector<int> WebSocketServer::get_connected_clients() const {
    std::lock_guard<std::mutex> lock(clients_mutex_);
    
    std::vector<int> client_ids;
    for (const auto& pair : clients_) {
        if (pair.second && pair.second->is_connected()) {
            client_ids.push_back(pair.first);
        }
    }
    return client_ids;
}

inline size_t WebSocketServer::get_client_count() const {
    std::lock_guard<std::mutex> lock(clients_mutex_);
    return clients_.size();
}

}
}
