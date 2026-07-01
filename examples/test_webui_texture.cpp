#include <cassert>
#include <iostream>
#include <vector>
#include <cstdint>
#include <cstring>
#include "rhi/webui/resources/webui_texture.h"

void test_texture_creation() {
    rhi::webui::webui_texture tex(1, 256, 256, "RGBA");
    
    assert(tex.get_id() == 1);
    assert(tex.get_width() == 256);
    assert(tex.get_height() == 256);
    assert(tex.get_format() == "RGBA");
    assert(tex.get_data().size() == 256 * 256 * 4);
    
    std::cout << "test_texture_creation PASSED" << std::endl;
}

void test_texture_upload() {
    rhi::webui::webui_texture tex(1, 2, 2, "RGBA");
    
    uint8_t pixels[] = {
        255, 0, 0, 255,   // red
        0, 255, 0, 255,   // green
        0, 0, 255, 255,   // blue
        255, 255, 0, 255  // yellow
    };
    
    bool ok = tex.upload_data(pixels, sizeof(pixels));
    assert(ok);
    
    uint8_t downloaded[16];
    ok = tex.download_data(downloaded, sizeof(downloaded));
    assert(ok);
    
    assert(downloaded[0] == 255);
    assert(downloaded[1] == 0);
    assert(downloaded[2] == 0);
    assert(downloaded[3] == 255);
    assert(downloaded[4] == 0);
    assert(downloaded[5] == 255);
    
    std::cout << "test_texture_upload PASSED" << std::endl;
}

void test_texture_size_mismatch() {
    rhi::webui::webui_texture tex(1, 2, 2, "RGBA");
    
    uint8_t pixels[100];
    bool ok = tex.upload_data(pixels, sizeof(pixels));
    assert(!ok); // Should fail, texture is only 16 bytes
    
    std::cout << "test_texture_size_mismatch PASSED" << std::endl;
}

void test_texture_small_upload() {
    rhi::webui::webui_texture tex(1, 256, 256, "RGBA");
    
    // 上传部分数据
    uint8_t pixels[64]; // 4x4 像素
    bool ok = tex.upload_data(pixels, sizeof(pixels));
    assert(ok);
    
    std::cout << "test_texture_small_upload PASSED" << std::endl;
}

int main() {
    test_texture_creation();
    test_texture_upload();
    test_texture_size_mismatch();
    test_texture_small_upload();
    std::cout << "All texture tests PASSED" << std::endl;
    return 0;
}
