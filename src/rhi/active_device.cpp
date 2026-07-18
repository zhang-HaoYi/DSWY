#include "rhi/active_device.h"

namespace rhi {
namespace {
    device* s_active_device = nullptr;
}

device* get_active_device() { return s_active_device; }
void set_active_device(device* dev) { s_active_device = dev; }

} // namespace rhi