# API 核心字典 — Multipart 编码

## [S1] 概述

`multipart_encoder` 提供 multipart/form-data 编码功能，用于文件上传和表单数据提交。

## [S2] 类定义

```cpp
class multipart_encoder {
public:
    multipart_encoder();
    ~multipart_encoder();

    // 禁止拷贝
    multipart_encoder(const multipart_encoder&) = delete;
    multipart_encoder& operator=(const multipart_encoder&) = delete;

    // 允许移动
    multipart_encoder(multipart_encoder&&) noexcept;
    multipart_encoder& operator=(multipart_encoder&&) noexcept;
};
```

## [S3] 添加字段

### add_field

```cpp
void add_field(const std::string& name, const std::string& value);
```

添加文本字段。

### add_file

```cpp
void add_file(const std::string& field_name,
              const std::string& file_path,
              const std::string& file_name = "",
              const std::string& content_type = "");
```

添加文件字段。

| 参数 | 类型 | 说明 |
|------|------|------|
| `field_name` | `const std::string&` | 表单字段名 |
| `file_path` | `const std::string&` | 本地文件路径 |
| `file_name` | `const std::string&` | 文件名（为空则使用本地文件名） |
| `content_type` | `const std::string&` | Content-Type（为空则自动检测） |

### add_data

```cpp
void add_data(const std::string& field_name,
              const std::string& file_name,
              const uint8_t* data,
              size_t length,
              const std::string& content_type = "application/octet-stream");
```

添加内存数据字段。

## [S4] 编码输出

### encode

```cpp
std::string encode() const;
```

编码为 multipart/form-data 格式字符串。

### get_boundary

```cpp
std::string get_boundary() const;
```

获取边界字符串。

### get_content_type

```cpp
std::string get_content_type() const;
```

获取完整的 Content-Type 头，包含边界。

## [S5] 使用示例

### 基础文件上传

```cpp
#include "network/core/multipart.hpp"
#include <iostream>

void multipart_example() {
    network::http::multipart_encoder encoder;
    
    // 添加文本字段
    encoder.add_field("description", "这是一个测试文件");
    encoder.add_field("user_id", "12345");
    
    // 添加文件
    encoder.add_file("file", "/path/to/document.pdf");
    
    // 获取 Content-Type
    std::string content_type = encoder.get_content_type();
    std::cout << "Content-Type: " << content_type << std::endl;
    
    // 获取编码后的内容
    std::string body = encoder.encode();
    std::cout << "Body 大小: " << body.size() << " 字节" << std::endl;
}
```

### 多文件上传

```cpp
network::http::multipart_encoder encoder;

// 添加多个文件
encoder.add_file("files", "/path/to/file1.txt");
encoder.add_file("files", "/path/to/file2.jpg");
encoder.add_file("files", "/path/to/file3.pdf");

// 额外表单字段
encoder.add_field("category", "documents");
encoder.add_field("tags", "test,upload");

std::string content_type = encoder.get_content_type();
std::string body = encoder.encode();
```

### 内存数据上传

```cpp
network::http::multipart_encoder encoder;

// 准备数据
std::string json_data = R"({"name":"test","value":123})";

encoder.add_data(
    "data",
    "config.json",
    reinterpret_cast<const uint8_t*>(json_data.data()),
    json_data.size(),
    "application/json"
);

std::string content_type = encoder.get_content_type();
std::string body = encoder.encode();
```

### 与 HTTP 客户端配合

```cpp
#include "network/http_api.hpp"

void upload_with_client() {
    network::network_init init;
    
    network::api::http_client client("https://api.example.com");
    
    // 构建 multipart 数据
    network::http::multipart_encoder encoder;
    encoder.add_field("title", "文档标题");
    encoder.add_file("file", "/path/to/document.pdf");
    
    // 构建请求
    network::http::request req;
    req.method = network::http::method::post;
    req.path = "/upload";
    req.headers["Content-Type"] = encoder.get_content_type();
    req.body = encoder.encode();
    
    auto resp = client.send(req);
    std::cout << "上传响应: " << resp.status_code << std::endl;
}
```

## [S6] 编码格式

Multipart 编码格式示例：

```
--boundary123456
Content-Disposition: form-data; name="description"

这是一个测试文件
--boundary123456
Content-Disposition: form-data; name="file"; filename="document.pdf"
Content-Type: application/pdf

[二进制文件内容]
--boundary123456--
```

## [S7] 注意事项

1. **边界唯一性**：每次编码会自动生成随机边界，避免冲突
2. **文件大小**：大文件上传时注意内存使用
3. **Content-Type**：自动检测文件类型，也可手动指定
4. **编码开销**：multipart 编码会增加约 10-20% 的数据量
5. **线程安全**：单个编码器实例不应多线程并发使用
