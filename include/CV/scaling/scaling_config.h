#pragma once

namespace CV::scaling {

struct config {
    float sharpness = 0.0f;
    float contrast = 0.0f;
    bool use_lanczos = true;
    bool use_cas = true;
    int lanczos_window = 3;
};

} // namespace CV::scaling
