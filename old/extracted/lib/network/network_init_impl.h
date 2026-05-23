#pragma once

#include "platform_impl.h"
#include "../message/print.h"
#include <thread>
#include <chrono>
#include <stdexcept>
#include <functional>

namespace network {

bool network_init::initialized_ = false;

network_init::network_init() {
    if (!initialized_) {
        auto result = platform::detail::init_network();
        if (!result.success) {
            print(MES::_err, "<Network> Initialization failed: " + result.message);
            throw std::runtime_error("Network initialization failed: " + result.message);
        }
        initialized_ = true;
        print(MES::_inf, "<Network> Network subsystem initialized");
    }
}

network_init::~network_init() {
    if (initialized_) {
        platform::detail::cleanup_network();
        initialized_ = false;
        print(MES::_inf, "<Network> Network subsystem cleanup completed");
    }
}

bool network_init::is_initialized() {
    return initialized_;
}

network_init& network_init::get_instance() {
    static network_init instance;
    return instance;
}

bool init() {
    (void)network_init::get_instance();
    return network_init::is_initialized();
}

scoped_connection::scoped_connection(std::function<void()> disconnect_func)
    : disconnect_func_(std::move(disconnect_func)) {}

scoped_connection::~scoped_connection() {
    if (disconnect_func_) {
        disconnect_func_();
    }
}

}
