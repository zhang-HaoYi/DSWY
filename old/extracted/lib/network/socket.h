#pragma once

#include "types.h"
#include "platform.h"
#include "../message/print.h"
#include <memory>
#include <functional>

namespace network {

class socket {
public:
    socket(protocol_type protocol, const socket_config& config = socket_config());
    virtual ~socket();

    socket(const socket&) = delete;
    socket& operator=(const socket&) = delete;
    socket(socket&& other) noexcept;
    socket& operator=(socket&& other) noexcept;

    virtual socket_result open();
    virtual socket_result close();
    virtual socket_state get_state() const;
    virtual int send(const uint8_t* data, size_t length) const;
    virtual int receive(uint8_t* buffer, size_t buffer_size) const;
    virtual socket_result bind(const address& addr);
    virtual socket_result set_config(const socket_config& config);

    handle_type get_handle() const;
    protocol_type get_protocol() const;
    const socket_config& get_config() const;

    bool is_open() const;
    bool is_connected() const;

    void set_on_error(std::function<void(const std::string&)> callback);
    void set_on_close(std::function<void()> callback);

    void set_state(socket_state state);
    void set_owns_handle(bool owns);
    void set_non_blocking(bool non_blocking);

protected:
    virtual void handle_error(const std::string& context);
    virtual void handle_close();

    handle_type handle_;
    protocol_type protocol_;
    socket_config config_;
    socket_state state_;
    std::function<void(const std::string&)> on_error_;
    std::function<void()> on_close_;
    bool owns_handle_;
};

socket_result send_data(const socket& sock, const uint8_t* data, size_t length);
socket_result receive_data(const socket& sock, uint8_t* buffer, size_t buffer_size, size_t& bytes_received);
socket_result send_to(const socket& sock, const address& dest, const uint8_t* data, size_t length);
socket_result receive_from(const socket& sock, address& sender, uint8_t* buffer, size_t buffer_size, size_t& bytes_received);

}
