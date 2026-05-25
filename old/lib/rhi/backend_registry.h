#pragma once

#include "types.h"
#include <memory>
#include <unordered_map>
#include <functional>

namespace rhi {

    // 前向声明
    class context;

    class backend_registry {
    public:
        using context_creator = std::function<std::unique_ptr<context>()>;

        static backend_registry& instance() {
            static backend_registry registry;
            return registry;
        }

        void register_backend(backend_type type, context_creator creator) {
            if (m_creators.find(type) == m_creators.end()) {
                m_creators[type] = std::move(creator);
            }
        }

        bool is_backend_registered(backend_type type) const {
            return m_creators.find(type) != m_creators.end();
        }

        std::unique_ptr<context> create_context(backend_type type) {
            auto it = m_creators.find(type);
            if (it != m_creators.end()) {
                return it->second();
            }
            throw rhi_error("未注册的渲染后端类型");
        }

        std::vector<backend_type> get_registered_types() const {
            std::vector<backend_type> types;
            types.reserve(m_creators.size());
            for (const auto& pair : m_creators) {
                types.push_back(pair.first);
            }
            return types;
        }

        void clear() {
            m_creators.clear();
        }

    private:
        backend_registry() = default;
        ~backend_registry() = default;
        backend_registry(const backend_registry&) = delete;
        backend_registry& operator=(const backend_registry&) = delete;

        std::unordered_map<backend_type, context_creator> m_creators;
    };

    class backend_auto_register {
    public:
        backend_auto_register(backend_type type, backend_registry::context_creator creator) {
            backend_registry::instance().register_backend(type, std::move(creator));
        }
    };

}
