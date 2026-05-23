#pragma once

#include "types.h"
#include "platform.h"
#include "types_impl.h"
#include "platform_impl.h"
#include "socket.h"
#include "socket_impl.h"
#include "tcp_client.h"
#include "tcp_server.h"
#include "udp_socket.h"
#include "network_error.h"

namespace network {

class network_init {
public:
    network_init();
    ~network_init();

    static bool is_initialized();
    static network_init& get_instance();

private:
    static bool initialized_;
};

class scoped_connection {
public:
    scoped_connection(std::function<void()> disconnect_func);
    ~scoped_connection();

    scoped_connection(const scoped_connection&) = delete;
    scoped_connection& operator=(const scoped_connection&) = delete;
    scoped_connection(scoped_connection&&) = default;
    scoped_connection& operator=(scoped_connection&&) = default;

private:
    std::function<void()> disconnect_func_;
};

bool init();

}

#include "network_init_impl.h"
