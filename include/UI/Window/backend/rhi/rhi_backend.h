#pragma once

#include "../backend_registry.h"
#include "rhi_ui_context.h"
#include "rhi_ui_renderer.h"
#include <memory>

namespace ui {

    namespace detail {
        struct rhi_backend_registrar {
            rhi_backend_registrar() {
                ui_backend_registry::instance().register_context_creator(
                    ui_backend_type::opengl,
                    []() -> std::unique_ptr<ui_context> {
                        return std::make_unique<rhi_ui_context>();
                    }
                );
            }
        };

        static rhi_backend_registrar s_rhi_backend_registrar;
    }

    inline std::unique_ptr<rhi_ui_context> create_rhi_context() {
        return std::make_unique<rhi_ui_context>();
    }

}
