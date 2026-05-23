#pragma once

#include "device.h"
#include "types.h"
#include "backend_registry.h"
#include <memory>

namespace rhi {

    class context {
    public:
        context() = default;
        virtual ~context() = default;

        virtual bool initialize() = 0;
        virtual void shutdown() = 0;

        virtual std::unique_ptr<device> get_device() = 0;

        virtual backend_type get_backend_type() const = 0;
        virtual bool is_valid() const = 0;

        virtual bool attach_to_window(void* native_window_handle, uint32_t width, uint32_t height) {
            return false;
        }
    };

    class context_factory {
    public:
        static std::unique_ptr<context> create(backend_type type) {
            if (!backend_registry::instance().is_backend_registered(type)) {
                throw rhi_error("后端未注册，请确保链接了对应后端的注册代码");
            }
            return backend_registry::instance().create_context(type);
        }
    };

}
