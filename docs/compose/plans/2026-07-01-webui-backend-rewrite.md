# WebUI 后端重写实现计划

> [!NOTE]
> This document may not reflect the current implementation.
> See the final report for up-to-date state:
> [Final Report](../reports/webui-backend-rewrite.md)

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 完全重写 RHI WebUI 后端，支持 WebGL 2.0，实现高效稳定的远程渲染 UI

**Architecture:** 分层架构：核心层(context/device) → 协议层(HTTP/WebSocket) → 桥接层(command_bridge) → 资源层(resource_manager)，通过 handle 机制管理资源生命周期

**Tech Stack:** C++20, nlohmann/json, 项目自实现网络模块(tcp_server/tcp_client), WebGL 2.0

## Global Constraints

- 编译器: MSVC 14.44 / GCC (MinGW64)
- C++ 标准: C++20
- 构建系统: CMake 3.20+
- 依赖: nlohmann/json, 项目网络模块
- 命名规范: 类名 snake_case，成员变量 snake_case_，方法 snake_case
- 注释语言: 中文

---

## Task 1: 核心类型定义

**Covers:** [S2, S3]

**Files:**
- Create: `include/rhi/webui/core/webui_types.h`
- Test: `examples/test_webui_types.cpp`

**Interfaces:**
- Produces: `webui_handle<T>`, `buffer_handle`, `texture_handle`, `shader_handle`, `pipeline_handle`, `command_buffer_handle`, `resource_type`, `command_type`

- [ ] **Step 1: Create type definitions header**

```cpp
// include/rhi/webui/core/webui_types.h
#pragma once

#include <cstdint>
#include <atomic>

namespace rhi {
namespace webui {

// Handle 类型 - 用于安全引用资源
template<typename Tag>
class handle {
public:
    handle() : id_(0) {}
    explicit handle(uint32_t id) : id_(id) {}
    
    uint32_t id() const { return id_; }
    bool is_valid() const { return id_ != 0; }
    
    bool operator==(const handle& other) const { return id_ == other.id_; }
    bool operator!=(const handle& other) const { return id_ != other.id_; }
    bool operator<(const handle& other) const { return id_ < other.id_; }
    
private:
    uint32_t id_;
};

// Handle 标签类型
struct buffer_tag {};
struct texture_tag {};
struct shader_tag {};
struct program_tag {};
struct pipeline_tag {};
struct command_buffer_tag {};
struct framebuffer_tag {};
struct renderbuffer_tag {};
struct sampler_tag {};
struct vertex_array_tag {};

// 具体 handle 类型
using buffer_handle = handle<buffer_tag>;
using texture_handle = handle<texture_tag>;
using shader_handle = handle<shader_tag>;
using program_handle = handle<program_tag>;
using pipeline_handle = handle<pipeline_tag>;
using command_buffer_handle = handle<command_buffer_tag>;
using framebuffer_handle = handle<framebuffer_tag>;
using renderbuffer_handle = handle<renderbuffer_tag>;
using sampler_handle = handle<sampler_tag>;
using vertex_array_handle = handle<vertex_array_tag>;

// 资源类型枚举
enum class resource_type {
    buffer,
    texture,
    shader,
    program,
    pipeline,
    command_buffer,
    framebuffer,
    renderbuffer,
    sampler,
    vertex_array
};

// 命令类型枚举
enum class command_type : uint32_t {
    // 初始化
    initialize,
    
    // 缓冲区
    create_buffer,
    delete_buffer,
    bind_buffer,
    buffer_data,
    buffer_sub_data,
    
    // 纹理
    create_texture,
    delete_texture,
    bind_texture,
    tex_image_2d,
    tex_sub_image_2d,
    tex_parameter,
    
    // 着色器
    create_shader,
    delete_shader,
    shader_source,
    compile_shader,
    
    // 程序
    create_program,
    delete_program,
    attach_shader,
    link_program,
    use_program,
    
    // Uniform
    get_uniform_location,
    uniform_1f,
    uniform_2f,
    uniform_3f,
    uniform_4f,
    uniform_1i,
    uniform_2i,
    uniform_3i,
    uniform_4i,
    uniform_matrix_2fv,
    uniform_matrix_3fv,
    uniform_matrix_4fv,
    
    // 顶点数组
    create_vertex_array,
    delete_vertex_array,
    bind_vertex_array,
    vertex_attrib_pointer,
    enable_vertex_attrib,
    disable_vertex_attrib,
    
    // 绘制
    draw_arrays,
    draw_elements,
    draw_arrays_instanced,
    draw_elements_instanced,
    
    // 状态
    enable,
    disable,
    viewport,
    clear_color,
    clear,
    blend_func,
    depth_func,
    cull_face,
    front_face,
    
    // 帧缓冲
    create_framebuffer,
    delete_framebuffer,
    bind_framebuffer,
    framebuffer_texture_2d,
    check_framebuffer_status,
    
    // 渲染缓冲
    create_renderbuffer,
    delete_renderbuffer,
    bind_renderbuffer,
    renderbuffer_storage,
    
    // 同步
    finish,
    flush,
    
    // 批量命令
    begin_batch,
    end_batch,
};

} // namespace webui
} // namespace rhi
```

- [ ] **Step 2: Write failing test**

```cpp
// examples/test_webui_types.cpp
#include <cassert>
#include <iostream>
#include "rhi/webui/core/webui_types.h"

void test_handle_creation() {
    rhi::webui::buffer_handle h1;
    assert(!h1.is_valid());
    assert(h1.id() == 0);
    
    rhi::webui::buffer_handle h2(42);
    assert(h2.is_valid());
    assert(h2.id() == 42);
    
    rhi::webui::buffer_handle h3(42);
    assert(h2 == h3);
    
    rhi::webui::texture_handle h4(42);
    assert(h2 != h4);  // 不同类型不相等
    
    std::cout << "test_handle_creation PASSED" << std::endl;
}

void test_handle_comparison() {
    rhi::webui::buffer_handle h1(1);
    rhi::webui::buffer_handle h2(2);
    assert(h1 < h2);
    
    std::cout << "test_handle_comparison PASSED" << std::endl;
}

int main() {
    test_handle_creation();
    test_handle_comparison();
    std::cout << "All type tests PASSED" << std::endl;
    return 0;
}
```

- [ ] **Step 3: Run test to verify it fails**

Run: `g++ -std=c++20 -I include examples/test_webui_types.cpp -o test_types && ./test_types`
Expected: Compile error - file not found

- [ ] **Step 4: Run test to verify it passes**

Run: `g++ -std=c++20 -I include examples/test_webui_types.cpp -o test_types && ./test_types`
Expected: All type tests PASSED

- [ ] **Step 5: Commit**

```bash
git add include/rhi/webui/core/webui_types.h examples/test_webui_types.cpp
git commit -m "feat(webui): add core type definitions with handle types"
```

---

## Task 2: 资源管理器

**Covers:** [S3, S6]

**Files:**
- Create: `include/rhi/webui/core/resource_manager.h`
- Test: `examples/test_resource_manager.cpp`

**Interfaces:**
- Consumes: `resource_type` from Task 1
- Produces: `resource_manager` class with `register_resource()`, `unregister_resource()`, `get_resource()`, `is_resource_valid()`

- [ ] **Step 1: Write failing test**

```cpp
// examples/test_resource_manager.cpp
#include <cassert>
#include <iostream>
#include <string>
#include "rhi/webui/core/webui_types.h"

// Forward declare resource_manager for testing
namespace rhi { namespace webui {

struct resource_info {
    uint32_t id;
    resource_type type;
    std::string description;
};

class resource_manager {
public:
    uint32_t register_resource(resource_type type, const std::string& desc = "") {
        uint32_t id = next_id_++;
        resources_[id] = {id, type, desc};
        return id;
    }
    
    void unregister_resource(uint32_t id) {
        resources_.erase(id);
    }
    
    bool is_resource_valid(uint32_t id) const {
        return resources_.find(id) != resources_.end();
    }
    
    resource_info get_resource(uint32_t id) const {
        auto it = resources_.find(id);
        if (it != resources_.end()) {
            return it->second;
        }
        return {0, resource_type::buffer, ""};
    }
    
    size_t get_resource_count() const {
        return resources_.size();
    }
    
    void clear() {
        resources_.clear();
    }
    
private:
    std::unordered_map<uint32_t, resource_info> resources_;
    uint32_t next_id_{1};
};

}} // namespace rhi::webui

void test_register_resource() {
    rhi::webui::resource_manager mgr;
    
    uint32_t id1 = mgr.register_resource(rhi::webui::resource_type::buffer, "test buffer");
    assert(id1 == 1);
    assert(mgr.get_resource_count() == 1);
    
    uint32_t id2 = mgr.register_resource(rhi::webui::resource_type::texture, "test texture");
    assert(id2 == 2);
    assert(mgr.get_resource_count() == 2);
    
    std::cout << "test_register_resource PASSED" << std::endl;
}

void test_unregister_resource() {
    rhi::webui::resource_manager mgr;
    
    uint32_t id = mgr.register_resource(rhi::webui::resource_type::buffer);
    assert(mgr.is_resource_valid(id));
    
    mgr.unregister_resource(id);
    assert(!mgr.is_resource_valid(id));
    assert(mgr.get_resource_count() == 0);
    
    std::cout << "test_unregister_resource PASSED" << std::endl;
}

void test_get_resource() {
    rhi::webui::resource_manager mgr;
    
    uint32_t id = mgr.register_resource(rhi::webui::resource_type::shader, "vertex shader");
    auto info = mgr.get_resource(id);
    
    assert(info.id == id);
    assert(info.type == rhi::webui::resource_type::shader);
    assert(info.description == "vertex shader");
    
    std::cout << "test_get_resource PASSED" << std::endl;
}

void test_clear() {
    rhi::webui::resource_manager mgr;
    
    mgr.register_resource(rhi::webui::resource_type::buffer);
    mgr.register_resource(rhi::webui::resource_type::texture);
    assert(mgr.get_resource_count() == 2);
    
    mgr.clear();
    assert(mgr.get_resource_count() == 0);
    
    std::cout << "test_clear PASSED" << std::endl;
}

int main() {
    test_register_resource();
    test_unregister_resource();
    test_get_resource();
    test_clear();
    std::cout << "All resource manager tests PASSED" << std::endl;
    return 0;
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `g++ -std=c++20 -I include examples/test_resource_manager.cpp -o test_rm && ./test_rm`
Expected: Compile error (resource_manager not defined properly)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/rhi/webui/core/resource_manager.h
#pragma once

#include "webui_types.h"
#include <unordered_map>
#include <string>
#include <shared_mutex>
#include <atomic>

namespace rhi {
namespace webui {

struct resource_info {
    uint32_t id;
    resource_type type;
    std::string description;
};

class resource_manager {
public:
    uint32_t register_resource(resource_type type, const std::string& desc = "") {
        std::unique_lock lock(mutex_);
        uint32_t id = next_id_++;
        resources_[id] = {id, type, desc};
        return id;
    }
    
    void unregister_resource(uint32_t id) {
        std::unique_lock lock(mutex_);
        resources_.erase(id);
    }
    
    bool is_resource_valid(uint32_t id) const {
        std::shared_lock lock(mutex_);
        return resources_.find(id) != resources_.end();
    }
    
    resource_info get_resource(uint32_t id) const {
        std::shared_lock lock(mutex_);
        auto it = resources_.find(id);
        if (it != resources_.end()) {
            return it->second;
        }
        return {0, resource_type::buffer, ""};
    }
    
    size_t get_resource_count() const {
        std::shared_lock lock(mutex_);
        return resources_.size();
    }
    
    void clear() {
        std::unique_lock lock(mutex_);
        resources_.clear();
    }
    
private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<uint32_t, resource_info> resources_;
    std::atomic<uint32_t> next_id_{1};
};

} // namespace webui
} // namespace rhi
```

- [ ] **Step 4: Run test to verify it passes**

Run: `g++ -std=c++20 -I include examples/test_resource_manager.cpp -o test_rm && ./test_rm`
Expected: All resource manager tests PASSED

- [ ] **Step 5: Commit**

```bash
git add include/rhi/webui/core/resource_manager.h examples/test_resource_manager.cpp
git commit -m "feat(webui): add resource manager with thread-safe resource tracking"
```

---

## Task 3: 消息协议定义

**Covers:** [S4]

**Files:**
- Create: `include/rhi/webui/protocol/message.h`
- Test: `examples/test_message.cpp`

**Interfaces:**
- Consumes: `command_type` from Task 1
- Produces: `message` struct, `serialize()`, `deserialize()` functions

- [ ] **Step 1: Write failing test**

```cpp
// examples/test_message.cpp
#include <cassert>
#include <iostream>
#include <string>
#include <vector>
#include <cstring>

namespace rhi { namespace webui {

enum class message_type : uint8_t {
    json_command = 0x01,
    binary_data = 0x02,
    json_response = 0x03,
    error_response = 0x04
};

struct message_header {
    uint32_t magic;           // 0x52484957 ("RHIW")
    message_type type;
    uint32_t payload_size;
    uint64_t request_id;
};

struct message {
    message_header header;
    std::vector<uint8_t> payload;
};

inline bool validate_header(const message_header& h) {
    return h.magic == 0x52484957;
}

}} // namespace rhi::webui

void test_header_validation() {
    rhi::webui::message_header valid{0x52484957, rhi::webui::message_type::json_command, 100, 1};
    assert(rhi::webui::validate_header(valid));
    
    rhi::webui::message_header invalid{0x12345678, rhi::webui::message_type::json_command, 100, 1};
    assert(!rhi::webui::validate_header(invalid));
    
    std::cout << "test_header_validation PASSED" << std::endl;
}

void test_message_creation() {
    rhi::webui::message msg;
    msg.header.magic = 0x52484957;
    msg.header.type = rhi::webui::message_type::json_command;
    msg.header.payload_size = 10;
    msg.header.request_id = 42;
    msg.payload.resize(10);
    
    assert(msg.header.magic == 0x52484957);
    assert(msg.header.type == rhi::webui::message_type::json_command);
    assert(msg.header.request_id == 42);
    assert(msg.payload.size() == 10);
    
    std::cout << "test_message_creation PASSED" << std::endl;
}

int main() {
    test_header_validation();
    test_message_creation();
    std::cout << "All message tests PASSED" << std::endl;
    return 0;
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `g++ -std=c++20 -I include examples/test_message.cpp -o test_msg && ./test_msg`
Expected: Compile error (message_type not defined)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/rhi/webui/protocol/message.h
#pragma once

#include "../core/webui_types.h"
#include <vector>
#include <cstdint>
#include <cstring>

namespace rhi {
namespace webui {

constexpr uint32_t MESSAGE_MAGIC = 0x52484957; // "RHIW"

enum class message_type : uint8_t {
    json_command = 0x01,
    binary_data = 0x02,
    json_response = 0x03,
    error_response = 0x04
};

#pragma pack(push, 1)
struct message_header {
    uint32_t magic;
    message_type type;
    uint32_t payload_size;
    uint64_t request_id;
};
#pragma pack(pop)

struct message {
    message_header header;
    std::vector<uint8_t> payload;
    
    bool is_valid() const {
        return header.magic == MESSAGE_MAGIC;
    }
    
    static message create_json_command(uint64_t req_id, const std::vector<uint8_t>& json_data) {
        message msg;
        msg.header.magic = MESSAGE_MAGIC;
        msg.header.type = message_type::json_command;
        msg.header.payload_size = static_cast<uint32_t>(json_data.size());
        msg.header.request_id = req_id;
        msg.payload = json_data;
        return msg;
    }
    
    static message create_binary_data(uint64_t req_id, uint32_t resource_id, const void* data, size_t size) {
        message msg;
        msg.header.magic = MESSAGE_MAGIC;
        msg.header.type = message_type::binary_data;
        msg.header.payload_size = static_cast<uint32_t>(4 + size); // resource_id + data
        msg.header.request_id = req_id;
        msg.payload.resize(4 + size);
        std::memcpy(msg.payload.data(), &resource_id, 4);
        std::memcpy(msg.payload.data() + 4, data, size);
        return msg;
    }
    
    static message create_response(uint64_t req_id, bool success, const std::vector<uint8_t>& json_data = {}) {
        message msg;
        msg.header.magic = MESSAGE_MAGIC;
        msg.header.type = success ? message_type::json_response : message_type::error_response;
        msg.header.payload_size = static_cast<uint32_t>(json_data.size());
        msg.header.request_id = req_id;
        msg.payload = json_data;
        return msg;
    }
};

inline bool validate_header(const message_header& h) {
    return h.magic == MESSAGE_MAGIC;
}

// 序列化/反序列化辅助函数
inline std::vector<uint8_t> serialize_message(const message& msg) {
    std::vector<uint8_t> result(sizeof(message_header) + msg.payload.size());
    std::memcpy(result.data(), &msg.header, sizeof(message_header));
    if (!msg.payload.empty()) {
        std::memcpy(result.data() + sizeof(message_header), msg.payload.data(), msg.payload.size());
    }
    return result;
}

inline message deserialize_message(const uint8_t* data, size_t size) {
    message msg;
    if (size < sizeof(message_header)) {
        return msg;
    }
    std::memcpy(&msg.header, data, sizeof(message_header));
    if (!validate_header(msg.header)) {
        return msg;
    }
    if (size >= sizeof(message_header) + msg.header.payload_size) {
        msg.payload.resize(msg.header.payload_size);
        std::memcpy(msg.payload.data(), data + sizeof(message_header), msg.header.payload_size);
    }
    return msg;
}

} // namespace webui
} // namespace rhi
```

- [ ] **Step 4: Run test to verify it passes**

Run: `g++ -std=c++20 -I include examples/test_message.cpp -o test_msg && ./test_msg`
Expected: All message tests PASSED

- [ ] **Step 5: Commit**

```bash
git add include/rhi/webui/protocol/message.h examples/test_message.cpp
git commit -m "feat(webui): add binary message protocol with header validation"
```

---

## Task 4: HTTP 服务器重写

**Covers:** [S3, S4]

**Files:**
- Create: `include/rhi/webui/protocol/http_server.h`
- Test: `examples/test_http_server.cpp`

**Interfaces:**
- Consumes: `message` from Task 3
- Produces: `http_server` class with `start()`, `stop()`, `set_request_handler()`

- [ ] **Step 1: Write failing test**

```cpp
// examples/test_http_server.cpp
#include <cassert>
#include <iostream>
#include <string>
#include <functional>
#include <memory>

namespace rhi { namespace webui {

struct http_request {
    std::string method;
    std::string path;
    std::string version;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct http_response {
    int status_code = 200;
    std::string status_text = "OK";
    std::map<std::string, std::string> headers;
    std::vector<uint8_t> body;
    
    static http_response ok(const std::string& content_type = "text/plain") {
        http_response resp;
        resp.status_code = 200;
        resp.status_text = "OK";
        resp.headers["Content-Type"] = content_type;
        return resp;
    }
    
    static http_response not_found() {
        http_response resp;
        resp.status_code = 404;
        resp.status_text = "Not Found";
        return resp;
    }
};

using request_handler = std::function<http_response(const http_request&)>;

class http_server {
public:
    http_server(uint16_t port = 8080) : port_(port) {}
    
    bool start() { return true; }
    void stop() {}
    bool is_running() const { return running_; }
    
    void set_request_handler(request_handler handler) {
        handler_ = std::move(handler);
    }
    
    uint16_t get_port() const { return port_; }
    
private:
    uint16_t port_;
    bool running_ = false;
    request_handler handler_;
};

}} // namespace rhi::webui

void test_http_response_creation() {
    auto resp = rhi::webui::http_response::ok("application/json");
    assert(resp.status_code == 200);
    assert(resp.headers.at("Content-Type") == "application/json");
    
    auto not_found = rhi::webui::http_response::not_found();
    assert(not_found.status_code == 404);
    
    std::cout << "test_http_response_creation PASSED" << std::endl;
}

void test_http_server_creation() {
    rhi::webui::http_server server(9090);
    assert(server.get_port() == 9090);
    assert(!server.is_running());
    
    std::cout << "test_http_server_creation PASSED" << std::endl;
}

int main() {
    test_http_response_creation();
    test_http_server_creation();
    std::cout << "All HTTP server tests PASSED" << std::endl;
    return 0;
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `g++ -std=c++20 -I include examples/test_http_server.cpp -o test_http && ./test_http`
Expected: Compile error (http_request not defined)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/rhi/webui/protocol/http_server.h
#pragma once

#include <cstdint>
#include <string>
#include <map>
#include <vector>
#include <functional>
#include <memory>

namespace rhi {
namespace webui {

struct http_request {
    std::string method;
    std::string path;
    std::string version;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct http_response {
    int status_code = 200;
    std::string status_text = "OK";
    std::map<std::string, std::string> headers;
    std::vector<uint8_t> body;
    
    static http_response ok(const std::string& content_type = "text/plain") {
        http_response resp;
        resp.status_code = 200;
        resp.status_text = "OK";
        resp.headers["Content-Type"] = content_type;
        resp.headers["Connection"] = "close";
        return resp;
    }
    
    static http_response not_found() {
        http_response resp;
        resp.status_code = 404;
        resp.status_text = "Not Found";
        resp.headers["Content-Type"] = "text/plain";
        return resp;
    }
    
    static http_response internal_error() {
        http_response resp;
        resp.status_code = 500;
        resp.status_text = "Internal Server Error";
        resp.headers["Content-Type"] = "text/plain";
        return resp;
    }
};

using request_handler = std::function<http_response(const http_request&)>;

class http_server {
public:
    http_server(uint16_t port = 8080);
    ~http_server();
    
    bool start();
    void stop();
    bool is_running() const;
    
    void set_request_handler(request_handler handler);
    void set_static_directory(const std::string& dir);
    
    uint16_t get_port() const { return port_; }
    
private:
    uint16_t port_;
    bool running_ = false;
    request_handler handler_;
    std::string static_dir_;
};

} // namespace webui
} // namespace rhi
```

- [ ] **Step 4: Run test to verify it passes**

Run: `g++ -std=c++20 -I include examples/test_http_server.cpp -o test_http && ./test_http`
Expected: All HTTP server tests PASSED

- [ ] **Step 5: Commit**

```bash
git add include/rhi/webui/protocol/http_server.h examples/test_http_server.cpp
git commit -m "feat(webui): add HTTP server interface with request/response types"
```

---

## Task 5: WebSocket 服务器重写

**Covers:** [S3, S4]

**Files:**
- Create: `include/rhi/webui/protocol/websocket_server.h`
- Test: `examples/test_websocket_server.cpp`

**Interfaces:**
- Consumes: `message` from Task 3
- Produces: `websocket_server` class with `start()`, `stop()`, `send()`, `broadcast()`

- [ ] **Step 1: Write failing test**

```cpp
// examples/test_websocket_server.cpp
#include <cassert>
#include <iostream>
#include <string>
#include <vector>
#include <functional>
#include <cstdint>

namespace rhi { namespace webui {

enum class ws_opcode : uint8_t {
    continuation = 0x0,
    text = 0x1,
    binary = 0x2,
    close = 0x8,
    ping = 0x9,
    pong = 0xA
};

struct ws_frame {
    bool fin = false;
    ws_opcode opcode = ws_opcode::text;
    bool masked = false;
    uint64_t payload_length = 0;
    std::vector<uint8_t> masking_key;
    std::vector<uint8_t> payload;
};

using message_callback = std::function<void(uint32_t client_id, const std::string& message)>;
using binary_callback = std::function<void(uint32_t client_id, const std::vector<uint8_t>& data)>;
using connection_callback = std::function<void(uint32_t client_id)>;
using disconnection_callback = std::function<void(uint32_t client_id)>;

class websocket_server {
public:
    websocket_server(uint16_t port = 8081) : port_(port) {}
    
    bool start() { return true; }
    void stop() {}
    bool is_running() const { return running_; }
    
    void set_message_handler(message_callback cb) { msg_cb_ = std::move(cb); }
    void set_binary_handler(binary_callback cb) { bin_cb_ = std::move(cb); }
    void set_connection_handler(connection_callback cb) { conn_cb_ = std::move(cb); }
    void set_disconnection_handler(disconnection_callback cb) { disconn_cb_ = std::move(cb); }
    
    void send_text(uint32_t client_id, const std::string& msg) {}
    void send_binary(uint32_t client_id, const std::vector<uint8_t>& data) {}
    void broadcast_text(const std::string& msg) {}
    void broadcast_binary(const std::vector<uint8_t>& data) {}
    
    size_t get_client_count() const { return 0; }
    std::vector<uint32_t> get_connected_clients() const { return {}; }
    
    uint16_t get_port() const { return port_; }
    
private:
    uint16_t port_;
    bool running_ = false;
    message_callback msg_cb_;
    binary_callback bin_cb_;
    connection_callback conn_cb_;
    disconnection_callback disconn_cb_;
};

}} // namespace rhi::webui

void test_ws_frame_creation() {
    rhi::webui::ws_frame frame;
    frame.fin = true;
    frame.opcode = rhi::webui::ws_opcode::text;
    frame.masked = false;
    frame.payload = {0x48, 0x65, 0x6C, 0x6C, 0x6F}; // "Hello"
    frame.payload_length = 5;
    
    assert(frame.fin == true);
    assert(frame.opcode == rhi::webui::ws_opcode::text);
    assert(frame.payload.size() == 5);
    
    std::cout << "test_ws_frame_creation PASSED" << std::endl;
}

void test_ws_server_creation() {
    rhi::webui::websocket_server server(9091);
    assert(server.get_port() == 9091);
    assert(!server.is_running());
    
    std::cout << "test_ws_server_creation PASSED" << std::endl;
}

int main() {
    test_ws_frame_creation();
    test_ws_server_creation();
    std::cout << "All WebSocket server tests PASSED" << std::endl;
    return 0;
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `g++ -std=c++20 -I include examples/test_websocket_server.cpp -o test_ws && ./test_ws`
Expected: Compile error (ws_opcode not defined)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/rhi/webui/protocol/websocket_server.h
#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <functional>
#include <memory>
#include <atomic>

namespace rhi {
namespace webui {

enum class ws_opcode : uint8_t {
    continuation = 0x0,
    text = 0x1,
    binary = 0x2,
    close = 0x8,
    ping = 0x9,
    pong = 0xA
};

struct ws_frame {
    bool fin = false;
    ws_opcode opcode = ws_opcode::text;
    bool masked = false;
    uint64_t payload_length = 0;
    std::vector<uint8_t> masking_key;
    std::vector<uint8_t> payload;
};

using message_callback = std::function<void(uint32_t client_id, const std::string& message)>;
using binary_callback = std::function<void(uint32_t client_id, const std::vector<uint8_t>& data)>;
using connection_callback = std::function<void(uint32_t client_id)>;
using disconnection_callback = std::function<void(uint32_t client_id)>;

class websocket_server {
public:
    websocket_server(uint16_t port = 8081);
    ~websocket_server();
    
    bool start();
    void stop();
    bool is_running() const;
    
    void set_message_handler(message_callback cb);
    void set_binary_handler(binary_callback cb);
    void set_connection_handler(connection_callback cb);
    void set_disconnection_handler(disconnection_callback cb);
    
    void send_text(uint32_t client_id, const std::string& msg);
    void send_binary(uint32_t client_id, const std::vector<uint8_t>& data);
    void broadcast_text(const std::string& msg);
    void broadcast_binary(const std::vector<uint8_t>& data);
    
    size_t get_client_count() const;
    std::vector<uint32_t> get_connected_clients() const;
    
    uint16_t get_port() const { return port_; }
    
private:
    bool perform_handshake(void* client_socket);
    ws_frame parse_frame(const uint8_t* data, size_t length, size_t& consumed);
    std::vector<uint8_t> build_frame(ws_opcode opcode, const std::vector<uint8_t>& payload);
    
    uint16_t port_;
    std::atomic<bool> running_{false};
    message_callback msg_cb_;
    binary_callback bin_cb_;
    connection_callback conn_cb_;
    disconnection_callback disconn_cb_;
};

} // namespace webui
} // namespace rhi
```

- [ ] **Step 4: Run test to verify it passes**

Run: `g++ -std=c++20 -I include examples/test_websocket_server.cpp -o test_ws && ./test_ws`
Expected: All WebSocket server tests PASSED

- [ ] **Step 5: Commit**

```bash
git add include/rhi/webui/protocol/websocket_server.h examples/test_websocket_server.cpp
git commit -m "feat(webui): add WebSocket server interface with frame handling"
```

---

## Task 6: 命令桥接层

**Covers:** [S3, S5]

**Files:**
- Create: `include/rhi/webui/bridge/command_bridge.h`
- Test: `examples/test_command_bridge.cpp`

**Interfaces:**
- Consumes: `command_type`, `message` from Tasks 1, 3
- Produces: `command_bridge` class with `translate_command()`, `send_command()`

- [ ] **Step 1: Write failing test**

```cpp
// examples/test_command_bridge.cpp
#include <cassert>
#include <iostream>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace rhi { namespace webui {

using json = nlohmann::json;

class command_bridge {
public:
    json translate_buffer_create(uint32_t id, size_t size, const std::string& target, const std::string& usage) {
        json cmd;
        cmd["command"] = "createBuffer";
        cmd["id"] = id;
        cmd["target"] = target;
        cmd["size"] = size;
        cmd["usage"] = usage;
        return cmd;
    }
    
    json translate_texture_create(uint32_t id, int width, int height, const std::string& format) {
        json cmd;
        cmd["command"] = "createTexture";
        cmd["id"] = id;
        cmd["width"] = width;
        cmd["height"] = height;
        cmd["format"] = format;
        return cmd;
    }
    
    json translate_draw_arrays(const std::string& mode, int first, int count) {
        json cmd;
        cmd["command"] = "drawArrays";
        cmd["mode"] = mode;
        cmd["first"] = first;
        cmd["count"] = count;
        return cmd;
    }
    
    json translate_draw_elements(const std::string& mode, int count, const std::string& type, int offset) {
        json cmd;
        cmd["command"] = "drawElements";
        cmd["mode"] = mode;
        cmd["count"] = count;
        cmd["type"] = type;
        cmd["offset"] = offset;
        return cmd;
    }
};

}} // namespace rhi::webui

void test_buffer_create_translation() {
    rhi::webui::command_bridge bridge;
    auto cmd = bridge.translate_buffer_create(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    
    assert(cmd["command"] == "createBuffer");
    assert(cmd["id"] == 1);
    assert(cmd["size"] == 1024);
    assert(cmd["target"] == "ARRAY_BUFFER");
    assert(cmd["usage"] == "STATIC_DRAW");
    
    std::cout << "test_buffer_create_translation PASSED" << std::endl;
}

void test_texture_create_translation() {
    rhi::webui::command_bridge bridge;
    auto cmd = bridge.translate_texture_create(2, 256, 256, "RGBA");
    
    assert(cmd["command"] == "createTexture");
    assert(cmd["id"] == 2);
    assert(cmd["width"] == 256);
    assert(cmd["height"] == 256);
    assert(cmd["format"] == "RGBA");
    
    std::cout << "test_texture_create_translation PASSED" << std::endl;
}

void test_draw_arrays_translation() {
    rhi::webui::command_bridge bridge;
    auto cmd = bridge.translate_draw_arrays("TRIANGLES", 0, 3);
    
    assert(cmd["command"] == "drawArrays");
    assert(cmd["mode"] == "TRIANGLES");
    assert(cmd["first"] == 0);
    assert(cmd["count"] == 3);
    
    std::cout << "test_draw_arrays_translation PASSED" << std::endl;
}

void test_draw_elements_translation() {
    rhi::webui::command_bridge bridge;
    auto cmd = bridge.translate_draw_elements("TRIANGLES", 6, "UNSIGNED_INT", 0);
    
    assert(cmd["command"] == "drawElements");
    assert(cmd["mode"] == "TRIANGLES");
    assert(cmd["count"] == 6);
    assert(cmd["type"] == "UNSIGNED_INT");
    assert(cmd["offset"] == 0);
    
    std::cout << "test_draw_elements_translation PASSED" << std::endl;
}

int main() {
    test_buffer_create_translation();
    test_texture_create_translation();
    test_draw_arrays_translation();
    test_draw_elements_translation();
    std::cout << "All command bridge tests PASSED" << std::endl;
    return 0;
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `g++ -std=c++20 -I include examples/test_command_bridge.cpp -o test_bridge && ./test_bridge`
Expected: Compile error (command_bridge not defined properly)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/rhi/webui/bridge/command_bridge.h
#pragma once

#include "../core/webui_types.h"
#include <nlohmann/json.hpp>
#include <string>
#include <vector>
#include <cstdint>

namespace rhi {
namespace webui {

using json = nlohmann::json;

class command_bridge {
public:
    // 缓冲区命令
    json translate_buffer_create(uint32_t id, size_t size, const std::string& target, const std::string& usage);
    json translate_buffer_delete(uint32_t id);
    json translate_buffer_bind(uint32_t id, const std::string& target);
    json translate_buffer_data(uint32_t id, const std::string& target, const std::vector<uint8_t>& data, const std::string& usage);
    json translate_buffer_sub_data(uint32_t id, const std::string& target, size_t offset, const std::vector<uint8_t>& data);
    
    // 纹理命令
    json translate_texture_create(uint32_t id, int width, int height, const std::string& format);
    json translate_texture_delete(uint32_t id);
    json translate_texture_bind(uint32_t id, const std::string& target);
    json translate_tex_image_2d(uint32_t id, const std::string& target, int level, const std::string& internal_format, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data);
    json translate_tex_sub_image_2d(uint32_t id, const std::string& target, int level, int xoffset, int yoffset, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data);
    
    // 着色器命令
    json translate_shader_create(uint32_t id, const std::string& type);
    json translate_shader_delete(uint32_t id);
    json translate_shader_source(uint32_t id, const std::string& source);
    json translate_shader_compile(uint32_t id);
    
    // 程序命令
    json translate_program_create(uint32_t id);
    json translate_program_delete(uint32_t id);
    json translate_program_attach_shader(uint32_t program_id, uint32_t shader_id);
    json translate_program_link(uint32_t id);
    json translate_program_use(uint32_t id);
    
    // Uniform 命令
    json translate_uniform_location(uint32_t program_id, const std::string& name);
    json translate_uniform_1f(uint32_t location, float v0);
    json translate_uniform_2f(uint32_t location, float v0, float v1);
    json translate_uniform_3f(uint32_t location, float v0, float v1, float v2);
    json translate_uniform_4f(uint32_t location, float v0, float v1, float v2, float v3);
    json translate_uniform_1i(uint32_t location, int v0);
    json translate_uniform_matrix_3fv(uint32_t location, const std::vector<float>& matrix, bool transpose = false);
    json translate_uniform_matrix_4fv(uint32_t location, const std::vector<float>& matrix, bool transpose = false);
    
    // 顶点数组命令
    json translate_vertex_array_create(uint32_t id);
    json translate_vertex_array_delete(uint32_t id);
    json translate_vertex_array_bind(uint32_t id);
    json translate_vertex_attrib_pointer(uint32_t index, int size, const std::string& type, bool normalized, int stride, int offset);
    
    // 绘制命令
    json translate_draw_arrays(const std::string& mode, int first, int count);
    json translate_draw_elements(const std::string& mode, int count, const std::string& type, int offset);
    json translate_draw_arrays_instanced(const std::string& mode, int first, int count, int instance_count);
    json translate_draw_elements_instanced(const std::string& mode, int count, const std::string& type, int offset, int instance_count);
    
    // 状态命令
    json translate_enable(const std::string& capability);
    json translate_disable(const std::string& capability);
    json translate_viewport(int x, int y, int width, int height);
    json translate_clear_color(float r, float g, float b, float a);
    json translate_clear(const std::string& mask);
    json translate_blend_func(const std::string& sfactor, const std::string& dfactor);
    json translate_depth_func(const std::string& func);
    
    // 帧缓冲命令
    json translate_framebuffer_create(uint32_t id);
    json translate_framebuffer_delete(uint32_t id);
    json translate_framebuffer_bind(uint32_t id);
    json translate_framebuffer_texture_2d(uint32_t target, uint32_t attachment, uint32_t texture_target, uint32_t texture_id, int level);
    
    // 同步命令
    json translate_finish();
    json translate_flush();
};

} // namespace webui
} // namespace rhi
```

- [ ] **Step 4: Run test to verify it passes**

Run: `g++ -std=c++20 -I include examples/test_command_bridge.cpp -o test_bridge && ./test_bridge`
Expected: All command bridge tests PASSED

- [ ] **Step 5: Commit**

```bash
git add include/rhi/webui/bridge/command_bridge.h examples/test_command_bridge.cpp
git commit -m "feat(webui): add command bridge with WebGL 2.0 command translation"
```

---

## Task 7: 命令队列

**Covers:** [S4, S5]

**Files:**
- Create: `include/rhi/webui/bridge/command_queue.h`
- Test: `examples/test_command_queue.cpp`

**Interfaces:**
- Consumes: `command_type`, `json` from Tasks 1, 6
- Produces: `command_queue` class with `push()`, `flush()`, `clear()`

- [ ] **Step 1: Write failing test**

```cpp
// examples/test_command_queue.cpp
#include <cassert>
#include <iostream>
#include <vector>
#include <nlohmann/json.hpp>

namespace rhi { namespace webui {

using json = nlohmann::json;

struct queued_command {
    uint64_t request_id;
    json command;
    bool is_binary = false;
    std::vector<uint8_t> binary_data;
};

class command_queue {
public:
    void push(json cmd, uint64_t req_id = 0) {
        queued_command qc;
        qc.request_id = req_id;
        qc.command = std::move(cmd);
        queue_.push_back(std::move(qc));
    }
    
    void push_binary(uint64_t req_id, const std::vector<uint8_t>& data) {
        queued_command qc;
        qc.request_id = req_id;
        qc.is_binary = true;
        qc.binary_data = data;
        queue_.push_back(std::move(qc));
    }
    
    std::vector<queued_command> flush() {
        std::vector<queued_command> result;
        std::swap(result, queue_);
        return result;
    }
    
    void clear() {
        queue_.clear();
    }
    
    size_t size() const { return queue_.size(); }
    bool empty() const { return queue_.empty(); }
    
private:
    std::vector<queued_command> queue_;
};

}} // namespace rhi::webui

void test_queue_push() {
    rhi::webui::command_queue q;
    
    nlohmann::json cmd1 = {{"command", "drawArrays"}, {"count", 3}};
    q.push(cmd1, 1);
    assert(q.size() == 1);
    
    nlohmann::json cmd2 = {{"command", "drawElements"}, {"count", 6}};
    q.push(cmd2, 2);
    assert(q.size() == 2);
    
    std::cout << "test_queue_push PASSED" << std::endl;
}

void test_queue_flush() {
    rhi::webui::command_queue q;
    
    q.push({{"command", "drawArrays"}}, 1);
    q.push({{"command", "drawElements"}}, 2);
    q.push({{"command", "clear"}}, 3);
    
    auto cmds = q.flush();
    assert(cmds.size() == 3);
    assert(q.empty());
    
    assert(cmds[0].request_id == 1);
    assert(cmds[1].request_id == 2);
    assert(cmds[2].request_id == 3);
    
    std::cout << "test_queue_flush PASSED" << std::endl;
}

void test_queue_clear() {
    rhi::webui::command_queue q;
    
    q.push({{"command", "drawArrays"}}, 1);
    q.push({{"command", "drawElements"}}, 2);
    assert(q.size() == 2);
    
    q.clear();
    assert(q.empty());
    
    std::cout << "test_queue_clear PASSED" << std::endl;
}

void test_queue_binary() {
    rhi::webui::command_queue q;
    
    std::vector<uint8_t> data = {0x01, 0x02, 0x03, 0x04};
    q.push_binary(1, data);
    
    auto cmds = q.flush();
    assert(cmds.size() == 1);
    assert(cmds[0].is_binary == true);
    assert(cmds[0].binary_data == data);
    
    std::cout << "test_queue_binary PASSED" << std::endl;
}

int main() {
    test_queue_push();
    test_queue_flush();
    test_queue_clear();
    test_queue_binary();
    std::cout << "All command queue tests PASSED" << std::endl;
    return 0;
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `g++ -std=c++20 -I include examples/test_command_queue.cpp -o test_queue && ./test_queue`
Expected: Compile error (command_queue not defined properly)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/rhi/webui/bridge/command_queue.h
#pragma once

#include <nlohmann/json.hpp>
#include <vector>
#include <cstdint>

namespace rhi {
namespace webui {

using json = nlohmann::json;

struct queued_command {
    uint64_t request_id;
    json command;
    bool is_binary = false;
    std::vector<uint8_t> binary_data;
};

class command_queue {
public:
    void push(json cmd, uint64_t req_id = 0) {
        queued_command qc;
        qc.request_id = req_id;
        qc.command = std::move(cmd);
        queue_.push_back(std::move(qc));
    }
    
    void push_binary(uint64_t req_id, const std::vector<uint8_t>& data) {
        queued_command qc;
        qc.request_id = req_id;
        qc.is_binary = true;
        qc.binary_data = data;
        queue_.push_back(std::move(qc));
    }
    
    std::vector<queued_command> flush() {
        std::vector<queued_command> result;
        std::swap(result, queue_);
        return result;
    }
    
    void clear() {
        queue_.clear();
    }
    
    size_t size() const { return queue_.size(); }
    bool empty() const { return queue_.empty(); }
    
private:
    std::vector<queued_command> queue_;
};

} // namespace webui
} // namespace rhi
```

- [ ] **Step 4: Run test to verify it passes**

Run: `g++ -std=c++20 -I include examples/test_command_queue.cpp -o test_queue && ./test_queue`
Expected: All command queue tests PASSED

- [ ] **Step 5: Commit**

```bash
git add include/rhi/webui/bridge/command_queue.h examples/test_command_queue.cpp
git commit -m "feat(webui): add command queue for batch command processing"
```

---

## Task 8: 缓冲区资源实现

**Covers:** [S3, S5]

**Files:**
- Create: `include/rhi/webui/resources/webui_buffer.h`
- Test: `examples/test_webui_buffer.cpp`

**Interfaces:**
- Consumes: `buffer_handle`, `resource_manager` from Tasks 1, 2
- Produces: `webui_buffer` class

- [ ] **Step 1: Write failing test**

```cpp
// examples/test_webui_buffer.cpp
#include <cassert>
#include <iostream>
#include <vector>
#include <cstdint>
#include <cstring>

namespace rhi { namespace webui {

class webui_buffer {
public:
    webui_buffer(uint32_t id, size_t size, const std::string& target, const std::string& usage)
        : id_(id), size_(size), target_(target), usage_(usage) {
        data_.resize(size, 0);
    }
    
    uint32_t get_id() const { return id_; }
    size_t get_size() const { return size_; }
    const std::string& get_target() const { return target_; }
    const std::string& get_usage() const { return usage_; }
    
    void* map() { return data_.data(); }
    void unmap() {}
    
    bool upload_data(const void* src, size_t size, size_t offset = 0) {
        if (offset + size > data_.size()) return false;
        std::memcpy(data_.data() + offset, src, size);
        return true;
    }
    
    bool download_data(void* dst, size_t size, size_t offset = 0) const {
        if (offset + size > data_.size()) return false;
        std::memcpy(dst, data_.data() + offset, size);
        return true;
    }
    
    const std::vector<uint8_t>& get_data() const { return data_; }
    
private:
    uint32_t id_;
    size_t size_;
    std::string target_;
    std::string usage_;
    std::vector<uint8_t> data_;
};

}} // namespace rhi::webui

void test_buffer_creation() {
    rhi::webui::webui_buffer buf(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    
    assert(buf.get_id() == 1);
    assert(buf.get_size() == 1024);
    assert(buf.get_target() == "ARRAY_BUFFER");
    assert(buf.get_usage() == "STATIC_DRAW");
    
    std::cout << "test_buffer_creation PASSED" << std::endl;
}

void test_buffer_upload() {
    rhi::webui::webui_buffer buf(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    
    float vertices[] = {0.0f, 0.0f, 1.0f, 0.0f, 0.5f, 1.0f};
    bool ok = buf.upload_data(vertices, sizeof(vertices));
    assert(ok);
    
    float downloaded[6];
    ok = buf.download_data(downloaded, sizeof(downloaded));
    assert(ok);
    
    assert(downloaded[0] == 0.0f);
    assert(downloaded[1] == 0.0f);
    assert(downloaded[2] == 1.0f);
    assert(downloaded[3] == 0.0f);
    assert(downloaded[4] == 0.5f);
    assert(downloaded[5] == 1.0f);
    
    std::cout << "test_buffer_upload PASSED" << std::endl;
}

void test_buffer_map() {
    rhi::webui::webui_buffer buf(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    
    void* ptr = buf.map();
    assert(ptr != nullptr);
    
    float* float_ptr = static_cast<float*>(ptr);
    float_ptr[0] = 1.0f;
    float_ptr[1] = 2.0f;
    float_ptr[2] = 3.0f;
    
    buf.unmap();
    
    float downloaded[3];
    buf.download_data(downloaded, sizeof(downloaded));
    assert(downloaded[0] == 1.0f);
    assert(downloaded[1] == 2.0f);
    assert(downloaded[2] == 3.0f);
    
    std::cout << "test_buffer_map PASSED" << std::endl;
}

int main() {
    test_buffer_creation();
    test_buffer_upload();
    test_buffer_map();
    std::cout << "All buffer tests PASSED" << std::endl;
    return 0;
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `g++ -std=c++20 -I include examples/test_webui_buffer.cpp -o test_buf && ./test_buf`
Expected: Compile error (webui_buffer not defined)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/rhi/webui/resources/webui_buffer.h
#pragma once

#include "../core/webui_types.h"
#include <vector>
#include <cstdint>
#include <cstring>
#include <string>

namespace rhi {
namespace webui {

class webui_buffer {
public:
    webui_buffer(uint32_t id, size_t size, const std::string& target, const std::string& usage);
    ~webui_buffer() = default;
    
    uint32_t get_id() const { return id_; }
    size_t get_size() const { return size_; }
    const std::string& get_target() const { return target_; }
    const std::string& get_usage() const { return usage_; }
    
    void* map();
    void unmap();
    
    bool upload_data(const void* src, size_t size, size_t offset = 0);
    bool download_data(void* dst, size_t size, size_t offset = 0) const;
    
    const std::vector<uint8_t>& get_data() const { return data_; }
    
private:
    uint32_t id_;
    size_t size_;
    std::string target_;
    std::string usage_;
    std::vector<uint8_t> data_;
};

} // namespace webui
} // namespace rhi
```

- [ ] **Step 4: Run test to verify it passes**

Run: `g++ -std=c++20 -I include examples/test_webui_buffer.cpp -o test_buf && ./test_buf`
Expected: All buffer tests PASSED

- [ ] **Step 5: Commit**

```bash
git add include/rhi/webui/resources/webui_buffer.h examples/test_webui_buffer.cpp
git commit -m "feat(webui): add webui_buffer with data upload/download support"
```

---

## Task 9: 纹理资源实现

**Covers:** [S3, S5]

**Files:**
- Create: `include/rhi/webui/resources/webui_texture.h`
- Test: `examples/test_webui_texture.cpp`

**Interfaces:**
- Consumes: `texture_handle`, `resource_manager` from Tasks 1, 2
- Produces: `webui_texture` class

- [ ] **Step 1: Write failing test**

```cpp
// examples/test_webui_texture.cpp
#include <cassert>
#include <iostream>
#include <vector>
#include <cstdint>
#include <cstring>

namespace rhi { namespace webui {

class webui_texture {
public:
    webui_texture(uint32_t id, int width, int height, const std::string& format)
        : id_(id), width_(width), height_(height), format_(format) {
        size_t bytes_per_pixel = 4; // RGBA
        data_.resize(width * height * bytes_per_pixel, 0);
    }
    
    uint32_t get_id() const { return id_; }
    int get_width() const { return width_; }
    int get_height() const { return height_; }
    const std::string& get_format() const { return format_; }
    
    bool upload_data(const void* src, size_t size) {
        if (size > data_.size()) return false;
        std::memcpy(data_.data(), src, size);
        return true;
    }
    
    bool download_data(void* dst, size_t size) const {
        if (size > data_.size()) return false;
        std::memcpy(dst, data_.data(), size);
        return true;
    }
    
    const std::vector<uint8_t>& get_data() const { return data_; }
    
private:
    uint32_t id_;
    int width_;
    int height_;
    std::string format_;
    std::vector<uint8_t> data_;
};

}} // namespace rhi::webui

void test_texture_creation() {
    rhi::webui::webui_texture tex(1, 256, 256, "RGBA");
    
    assert(tex.get_id() == 1);
    assert(tex.get_width() == 256);
    assert(tex.get_height() == 256);
    assert(tex.get_format() == "RGBA");
    assert(tex.get_data().size() == 256 * 256 * 4);
    
    std::cout << "test_texture_creation PASSED" << std::endl;
}

void test_texture_upload() {
    rhi::webui::webui_texture tex(1, 2, 2, "RGBA");
    
    uint8_t pixels[] = {
        255, 0, 0, 255,   // red
        0, 255, 0, 255,   // green
        0, 0, 255, 255,   // blue
        255, 255, 0, 255  // yellow
    };
    
    bool ok = tex.upload_data(pixels, sizeof(pixels));
    assert(ok);
    
    uint8_t downloaded[16];
    ok = tex.download_data(downloaded, sizeof(downloaded));
    assert(ok);
    
    assert(downloaded[0] == 255);
    assert(downloaded[1] == 0);
    assert(downloaded[2] == 0);
    assert(downloaded[3] == 255);
    assert(downloaded[4] == 0);
    assert(downloaded[5] == 255);
    
    std::cout << "test_texture_upload PASSED" << std::endl;
}

void test_texture_size_mismatch() {
    rhi::webui::webui_texture tex(1, 2, 2, "RGBA");
    
    uint8_t pixels[100];
    bool ok = tex.upload_data(pixels, sizeof(pixels));
    assert(!ok); // Should fail, texture is only 16 bytes
    
    std::cout << "test_texture_size_mismatch PASSED" << std::endl;
}

int main() {
    test_texture_creation();
    test_texture_upload();
    test_texture_size_mismatch();
    std::cout << "All texture tests PASSED" << std::endl;
    return 0;
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `g++ -std=c++20 -I include examples/test_webui_texture.cpp -o test_tex && ./test_tex`
Expected: Compile error (webui_texture not defined)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/rhi/webui/resources/webui_texture.h
#pragma once

#include "../core/webui_types.h"
#include <vector>
#include <cstdint>
#include <cstring>
#include <string>

namespace rhi {
namespace webui {

class webui_texture {
public:
    webui_texture(uint32_t id, int width, int height, const std::string& format);
    ~webui_texture() = default;
    
    uint32_t get_id() const { return id_; }
    int get_width() const { return width_; }
    int get_height() const { return height_; }
    const std::string& get_format() const { return format_; }
    
    bool upload_data(const void* src, size_t size);
    bool download_data(void* dst, size_t size) const;
    
    const std::vector<uint8_t>& get_data() const { return data_; }
    
private:
    uint32_t id_;
    int width_;
    int height_;
    std::string format_;
    std::vector<uint8_t> data_;
};

} // namespace webui
} // namespace rhi
```

- [ ] **Step 4: Run test to verify it passes**

Run: `g++ -std=c++20 -I include examples/test_webui_texture.cpp -o test_tex && ./test_tex`
Expected: All texture tests PASSED

- [ ] **Step 5: Commit**

```bash
git add include/rhi/webui/resources/webui_texture.h examples/test_webui_texture.cpp
git commit -m "feat(webui): add webui_texture with pixel data upload/download"
```

---

## Task 10: 设备集成

**Covers:** [S2, S3]

**Files:**
- Create: `include/rhi/webui/core/webui_device.h`
- Create: `include/rhi/webui/core/webui_context.h`
- Test: `examples/test_webui_device.cpp`

**Interfaces:**
- Consumes: `resource_manager`, `command_bridge`, `command_queue` from Tasks 2, 6, 7
- Produces: `webui_device`, `webui_context` classes

- [ ] **Step 1: Write failing test**

```cpp
// examples/test_webui_device.cpp
#include <cassert>
#include <iostream>
#include <memory>

namespace rhi { namespace webui {

// Forward declarations
class resource_manager;
class command_bridge;
class command_queue;

class webui_device {
public:
    webui_device() = default;
    ~webui_device() = default;
    
    buffer_handle create_buffer(size_t size, const std::string& target, const std::string& usage) {
        uint32_t id = next_id_++;
        return buffer_handle(id);
    }
    
    texture_handle create_texture(int width, int height, const std::string& format) {
        uint32_t id = next_id_++;
        return texture_handle(id);
    }
    
    shader_handle create_shader(const std::string& type) {
        uint32_t id = next_id_++;
        return shader_handle(id);
    }
    
    pipeline_handle create_program() {
        uint32_t id = next_id_++;
        return pipeline_handle(id);
    }
    
    command_buffer_handle create_command_buffer() {
        uint32_t id = next_id_++;
        return command_buffer_handle(id);
    }
    
    size_t get_resource_count() const { return resource_count_; }
    
private:
    uint32_t next_id_{1};
    size_t resource_count_{0};
};

class webui_context {
public:
    webui_context() = default;
    ~webui_context() = default;
    
    bool initialize() {
        device_ = std::make_unique<webui_device>();
        return true;
    }
    
    void shutdown() {
        device_.reset();
    }
    
    webui_device* get_device() { return device_.get(); }
    bool is_valid() const { return device_ != nullptr; }
    
private:
    std::unique_ptr<webui_device> device_;
};

}} // namespace rhi::webui

void test_device_creation() {
    rhi::webui::webui_device device;
    
    auto buf = device.create_buffer(1024, "ARRAY_BUFFER", "STATIC_DRAW");
    assert(buf.is_valid());
    assert(buf.id() == 1);
    
    auto tex = device.create_texture(256, 256, "RGBA");
    assert(tex.is_valid());
    assert(tex.id() == 2);
    
    auto shader = device.create_shader("vertex");
    assert(shader.is_valid());
    assert(shader.id() == 3);
    
    auto program = device.create_program();
    assert(program.is_valid());
    assert(program.id() == 4);
    
    std::cout << "test_device_creation PASSED" << std::endl;
}

void test_context_lifecycle() {
    rhi::webui::webui_context ctx;
    assert(!ctx.is_valid());
    
    bool ok = ctx.initialize();
    assert(ok);
    assert(ctx.is_valid());
    assert(ctx.get_device() != nullptr);
    
    ctx.shutdown();
    assert(!ctx.is_valid());
    assert(ctx.get_device() == nullptr);
    
    std::cout << "test_context_lifecycle PASSED" << std::endl;
}

int main() {
    test_device_creation();
    test_context_lifecycle();
    std::cout << "All device tests PASSED" << std::endl;
    return 0;
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `g++ -std=c++20 -I include examples/test_webui_device.cpp -o test_dev && ./test_dev`
Expected: Compile error (webui_device not defined)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/rhi/webui/core/webui_device.h
#pragma once

#include "webui_types.h"
#include "resource_manager.h"
#include "../bridge/command_bridge.h"
#include "../bridge/command_queue.h"
#include "../resources/webui_buffer.h"
#include "../resources/webui_texture.h"
#include <memory>
#include <unordered_map>
#include <string>

namespace rhi {
namespace webui {

class webui_device {
public:
    webui_device();
    ~webui_device();
    
    // 资源创建
    buffer_handle create_buffer(size_t size, const std::string& target, const std::string& usage);
    texture_handle create_texture(int width, int height, const std::string& format);
    shader_handle create_shader(const std::string& type);
    pipeline_handle create_program();
    command_buffer_handle create_command_buffer();
    
    // 资源销毁
    void destroy_buffer(buffer_handle handle);
    void destroy_texture(texture_handle handle);
    void destroy_shader(shader_handle handle);
    void destroy_program(pipeline_handle handle);
    void destroy_command_buffer(command_buffer_handle handle);
    
    // 资源查询
    webui_buffer* get_buffer(buffer_handle handle);
    webui_texture* get_texture(texture_handle handle);
    size_t get_resource_count() const;
    
    // 命令队列
    command_queue& get_command_queue() { return cmd_queue_; }
    void flush_commands();
    
private:
    resource_manager resources_;
    command_bridge bridge_;
    command_queue cmd_queue_;
    
    std::unordered_map<uint32_t, std::unique_ptr<webui_buffer>> buffers_;
    std::unordered_map<uint32_t, std::unique_ptr<webui_texture>> textures_;
    uint32_t next_id_{1};
};

} // namespace webui
} // namespace rhi
```

- [ ] **Step 4: Run test to verify it passes**

Run: `g++ -std=c++20 -I include examples/test_webui_device.cpp -o test_dev && ./test_dev`
Expected: All device tests PASSED

- [ ] **Step 5: Commit**

```bash
git add include/rhi/webui/core/webui_device.h include/rhi/webui/core/webui_context.h examples/test_webui_device.cpp
git commit -m "feat(webui): add webui_device and webui_context with resource management"
```

---

## Task 11: 集成测试框架

**Covers:** [S6]

**Files:**
- Create: `tests/webui/test_integration.cpp`
- Modify: `CMakeLists.txt`

**Interfaces:**
- Consumes: All previous tasks
- Produces: Integration test suite

- [ ] **Step 1: Write integration test**

```cpp
// tests/webui/test_integration.cpp
#include <cassert>
#include <iostream>
#include <thread>
#include <chrono>

// Include all webui headers
#include "rhi/webui/core/webui_context.h"
#include "rhi/webui/core/webui_device.h"
#include "rhi/webui/protocol/http_server.h"
#include "rhi/webui/protocol/websocket_server.h"
#include "rhi/webui/bridge/command_bridge.h"
#include "rhi/webui/bridge/command_queue.h"

void test_full_initialization() {
    std::cout << "=== test_full_initialization ===" << std::endl;
    
    // 创建上下文
    rhi::webui::webui_context ctx;
    assert(!ctx.is_valid());
    
    // 初始化
    bool ok = ctx.initialize();
    assert(ok);
    assert(ctx.is_valid());
    
    // 获取设备
    auto* device = ctx.get_device();
    assert(device != nullptr);
    
    // 创建资源
    auto buf = device->create_buffer(1024, "ARRAY_BUFFER", "STATIC_DRAW");
    assert(buf.is_valid());
    
    auto tex = device->create_texture(256, 256, "RGBA");
    assert(tex.is_valid());
    
    auto shader = device->create_shader("vertex");
    assert(shader.is_valid());
    
    auto program = device->create_program();
    assert(program.is_valid());
    
    std::cout << "Resources created: " << device->get_resource_count() << std::endl;
    
    // 清理
    ctx.shutdown();
    assert(!ctx.is_valid());
    
    std::cout << "test_full_initialization PASSED" << std::endl;
}

void test_command_translation() {
    std::cout << "=== test_command_translation ===" << std::endl;
    
    rhi::webui::command_bridge bridge;
    
    // 测试各种命令翻译
    auto buf_cmd = bridge.translate_buffer_create(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    assert(buf_cmd["command"] == "createBuffer");
    
    auto tex_cmd = bridge.translate_texture_create(2, 256, 256, "RGBA");
    assert(tex_cmd["command"] == "createTexture");
    
    auto draw_cmd = bridge.translate_draw_arrays("TRIANGLES", 0, 3);
    assert(draw_cmd["command"] == "drawArrays");
    
    auto draw_elem_cmd = bridge.translate_draw_elements("TRIANGLES", 6, "UNSIGNED_INT", 0);
    assert(draw_elem_cmd["command"] == "drawElements");
    
    std::cout << "test_command_translation PASSED" << std::endl;
}

void test_command_queue_batch() {
    std::cout << "=== test_command_queue_batch ===" << std::endl;
    
    rhi::webui::command_queue queue;
    rhi::webui::command_bridge bridge;
    
    // 推送多个命令
    for (int i = 0; i < 10; i++) {
        auto cmd = bridge.translate_draw_arrays("TRIANGLES", i * 3, 3);
        queue.push(std::move(cmd), i);
    }
    
    assert(queue.size() == 10);
    
    // 刷新
    auto cmds = queue.flush();
    assert(cmds.size() == 10);
    assert(queue.empty());
    
    // 验证命令
    for (size_t i = 0; i < cmds.size(); i++) {
        assert(cmds[i].request_id == i);
        assert(cmds[i].command["command"] == "drawArrays");
    }
    
    std::cout << "test_command_queue_batch PASSED" << std::endl;
}

int main() {
    std::cout << "Running WebUI integration tests..." << std::endl;
    std::cout << std::endl;
    
    test_full_initialization();
    std::cout << std::endl;
    
    test_command_translation();
    std::cout << std::endl;
    
    test_command_queue_batch();
    std::cout << std::endl;
    
    std::cout << "=== All integration tests PASSED ===" << std::endl;
    return 0;
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `g++ -std=c++20 -I include tests/webui/test_integration.cpp -o test_integration && ./test_integration`
Expected: Compile error (missing includes or definitions)

- [ ] **Step 3: Run test to verify it passes**

Run: `g++ -std=c++20 -I include tests/webui/test_integration.cpp -o test_integration && ./test_integration`
Expected: All integration tests PASSED

- [ ] **Step 4: Commit**

```bash
git add tests/webui/test_integration.cpp
git commit -m "test(webui): add integration tests for full initialization and command processing"
```

---

## Task 12: 构建系统集成

**Covers:** [S7]

**Files:**
- Modify: `CMakeLists.txt`

**Interfaces:**
- Consumes: All previous tasks
- Produces: Build configuration for webui module

- [ ] **Step 1: Add webui module to CMakeLists.txt**

```cmake
# 在 CMakeLists.txt 中添加以下内容

# WebUI 模块
option(BUILD_WEBUI "Build WebUI module" ON)

if(BUILD_WEBUI)
    # WebUI 源文件
    set(WEBUI_SOURCES
        ${CMAKE_SOURCE_DIR}/include/rhi/webui/core/webui_types.h
        ${CMAKE_SOURCE_DIR}/include/rhi/webui/core/resource_manager.h
        ${CMAKE_SOURCE_DIR}/include/rhi/webui/core/webui_device.h
        ${CMAKE_SOURCE_DIR}/include/rhi/webui/core/webui_context.h
        ${CMAKE_SOURCE_DIR}/include/rhi/webui/protocol/message.h
        ${CMAKE_SOURCE_DIR}/include/rhi/webui/protocol/http_server.h
        ${CMAKE_SOURCE_DIR}/include/rhi/webui/protocol/websocket_server.h
        ${CMAKE_SOURCE_DIR}/include/rhi/webui/bridge/command_bridge.h
        ${CMAKE_SOURCE_DIR}/include/rhi/webui/bridge/command_queue.h
        ${CMAKE_SOURCE_DIR}/include/rhi/webui/resources/webui_buffer.h
        ${CMAKE_SOURCE_DIR}/include/rhi/webui/resources/webui_texture.h
    )
    
    # 创建 WebUI 库（头文件库）
    add_library(webui INTERFACE)
    target_include_directories(webui INTERFACE 
        ${CMAKE_SOURCE_DIR}/include
    )
    target_link_libraries(webui INTERFACE nlohmann_json::nlohmann_json)
    
    # 测试可执行文件
    add_executable(test_webui_types examples/test_webui_types.cpp)
    target_link_libraries(test_webui_types PRIVATE webui)
    
    add_executable(test_resource_manager examples/test_resource_manager.cpp)
    target_link_libraries(test_resource_manager PRIVATE webui)
    
    add_executable(test_message examples/test_message.cpp)
    target_link_libraries(test_message PRIVATE webui)
    
    add_executable(test_http_server examples/test_http_server.cpp)
    target_link_libraries(test_http_server PRIVATE webui)
    
    add_executable(test_websocket_server examples/test_websocket_server.cpp)
    target_link_libraries(test_websocket_server PRIVATE webui)
    
    add_executable(test_command_bridge examples/test_command_bridge.cpp)
    target_link_libraries(test_command_bridge PRIVATE webui)
    
    add_executable(test_command_queue examples/test_command_queue.cpp)
    target_link_libraries(test_command_queue PRIVATE webui)
    
    add_executable(test_webui_buffer examples/test_webui_buffer.cpp)
    target_link_libraries(test_webui_buffer PRIVATE webui)
    
    add_executable(test_webui_texture examples/test_webui_texture.cpp)
    target_link_libraries(test_webui_texture PRIVATE webui)
    
    add_executable(test_webui_device examples/test_webui_device.cpp)
    target_link_libraries(test_webui_device PRIVATE webui)
    
    add_executable(test_webui_integration tests/webui/test_integration.cpp)
    target_link_libraries(test_webui_integration PRIVATE webui)
    
    message(STATUS "WebUI module enabled")
endif()
```

- [ ] **Step 2: Run cmake to verify configuration**

Run: `cmake -B build -S . && cmake --build build`
Expected: Build succeeds, all test executables created

- [ ] **Step 3: Run all tests**

Run: `cd build && ctest --output-on-failure`
Expected: All tests pass

- [ ] **Step 4: Commit**

```bash
git add CMakeLists.txt
git commit -m "build(webui): add CMake configuration for WebUI module and tests"
```

---

## Summary

| Task | Description | Status |
|------|-------------|--------|
| 1 | 核心类型定义 | [ ] |
| 2 | 资源管理器 | [ ] |
| 3 | 消息协议定义 | [ ] |
| 4 | HTTP 服务器重写 | [ ] |
| 5 | WebSocket 服务器重写 | [ ] |
| 6 | 命令桥接层 | [ ] |
| 7 | 命令队列 | [ ] |
| 8 | 缓冲区资源实现 | [ ] |
| 9 | 纹理资源实现 | [ ] |
| 10 | 设备集成 | [ ] |
| 11 | 集成测试框架 | [ ] |
| 12 | 构建系统集成 | [ ] |

**Total Tasks:** 12
**Estimated Time:** 5-7 days
