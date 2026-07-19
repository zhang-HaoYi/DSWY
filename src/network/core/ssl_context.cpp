/**
 * @file ssl_context.cpp
 * @brief SSL/TLS 上下文实现
 */

#include "network/core/ssl_context.hpp"
#include "message/print.hpp"

// OpenSSL 头文件
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>

namespace network {

ssl_context& ssl_context::instance() {
    static ssl_context instance;
    return instance;
}

ssl_context::ssl_context() = default;

ssl_context::~ssl_context() {
    cleanup();
}

bool ssl_context::initialize() {
    if (initialized_) {
        return true;
    }

    // 初始化 OpenSSL 库
    SSL_library_init();
    SSL_load_error_strings();
    OpenSSL_add_all_algorithms();

    // 创建 SSL 方法（TLS 客户端）
    const SSL_METHOD* method = TLS_client_method();
    if (!method) {
        print(MES::_err, "<SSL> Failed to get TLS method");
        return false;
    }

    // 创建 SSL 上下文
    ctx_ = SSL_CTX_new(method);
    if (!ctx_) {
        print(MES::_err, "<SSL> Failed to create SSL context");
        return false;
    }

    // 设置 TLS 版本范围（允许 TLS 1.2 和 1.3）
    SSL_CTX_set_min_proto_version(ctx_, TLS1_2_VERSION);

    // 启用证书验证（但默认不强制）
    SSL_CTX_set_default_verify_paths(ctx_);

    initialized_ = true;
    print(MES::_log, "<SSL> OpenSSL initialized successfully");
    return true;
}

void ssl_context::cleanup() {
    if (ctx_) {
        SSL_CTX_free(ctx_);
        ctx_ = nullptr;
    }

    if (initialized_) {
        EVP_cleanup();
        ERR_free_strings();
        initialized_ = false;
        print(MES::_log, "<SSL> OpenSSL cleaned up");
    }
}

void* ssl_context::create_ssl() {
    if (!initialized_ || !ctx_) {
        print(MES::_err, "<SSL> SSL context not initialized");
        return nullptr;
    }

    SSL* ssl = SSL_new(ctx_);
    if (!ssl) {
        print(MES::_err, "<SSL> Failed to create SSL object: " + get_last_error());
        return nullptr;
    }

    return static_cast<void*>(ssl);
}

bool ssl_context::set_fd(void* ssl, int fd) {
    if (!ssl || fd < 0) {
        return false;
    }

    SSL* ssl_obj = static_cast<SSL*>(ssl);
    if (SSL_set_fd(ssl_obj, fd) != 1) {
        print(MES::_err, "<SSL> Failed to set fd: " + get_last_error());
        return false;
    }

    return true;
}

bool ssl_context::handshake(void* ssl) {
    if (!ssl) {
        return false;
    }

    SSL* ssl_obj = static_cast<SSL*>(ssl);
    int result = SSL_connect(ssl_obj);

    if (result != 1) {
        int err = SSL_get_error(ssl_obj, result);
        std::string error_msg;

        switch (err) {
            case SSL_ERROR_ZERO_RETURN:
                error_msg = "SSL connection closed";
                break;
            case SSL_ERROR_WANT_READ:
            case SSL_ERROR_WANT_WRITE:
                error_msg = "SSL handshake needs I/O (non-blocking not supported)";
                break;
            case SSL_ERROR_SYSCALL:
                error_msg = "SSL syscall error: " + std::to_string(errno);
                break;
            case SSL_ERROR_SSL:
                error_msg = "SSL protocol error: " + get_last_error();
                break;
            default:
                error_msg = "SSL handshake failed with code " + std::to_string(err);
        }

        print(MES::_err, "<SSL> Handshake failed: " + error_msg);
        return false;
    }

    print(MES::_log, "<SSL> Handshake completed successfully");
    return true;
}

int ssl_context::send(void* ssl, const void* data, size_t length) {
    if (!ssl || !data || length == 0) {
        return -1;
    }

    SSL* ssl_obj = static_cast<SSL*>(ssl);
    int result = SSL_write(ssl_obj, data, static_cast<int>(length));

    if (result <= 0) {
        int err = SSL_get_error(ssl_obj, result);
        if (err == SSL_ERROR_ZERO_RETURN) {
            return 0;  // 对端关闭连接
        }
        print(MES::_err, "<SSL> Send failed: " + get_last_error());
        return -1;
    }

    return result;
}

int ssl_context::receive(void* ssl, void* buffer, size_t buffer_size) {
    if (!ssl || !buffer || buffer_size == 0) {
        return -1;
    }

    SSL* ssl_obj = static_cast<SSL*>(ssl);
    int result = SSL_read(ssl_obj, buffer, static_cast<int>(buffer_size));

    if (result <= 0) {
        int err = SSL_get_error(ssl_obj, result);
        if (err == SSL_ERROR_ZERO_RETURN) {
            return 0;  // 对端关闭连接
        }
        if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
            return 0;  // 非阻塞模式下需要等待
        }
        print(MES::_err, "<SSL> Receive failed: " + get_last_error());
        return -1;
    }

    return result;
}

void ssl_context::shutdown(void* ssl) {
    if (!ssl) {
        return;
    }

    SSL* ssl_obj = static_cast<SSL*>(ssl);
    SSL_shutdown(ssl_obj);
}

void ssl_context::destroy_ssl(void* ssl) {
    if (!ssl) {
        return;
    }

    SSL* ssl_obj = static_cast<SSL*>(ssl);
    SSL_free(ssl_obj);
}

std::string ssl_context::get_last_error() {
    unsigned long err = ERR_get_error();
    if (err == 0) {
        return "No error";
    }

    char buf[256];
    ERR_error_string_n(err, buf, sizeof(buf));
    return std::string(buf);
}

bool ssl_context::is_initialized() const {
    return initialized_;
}

} // namespace network
