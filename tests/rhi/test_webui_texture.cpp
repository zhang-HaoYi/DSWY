// ==============================================================================
// test_webui_texture.cpp
// WebUI 纹理对象单元测试（debug::test 框架）
// ==============================================================================
#include "debug/test.hpp"
#include "rhi/webui/resources/webui_texture.h"

#include <cstdint>
#include <cstring>

DEBUG_TEST(webui_texture, texture_creation) {
    const rhi::webui::webui_texture tex(1, 256, 256, "RGBA");
    DEBUG_EXPECT_EQ(tex.get_id(), 1u);
    DEBUG_EXPECT_EQ(tex.get_width(), 256);
    DEBUG_EXPECT_EQ(tex.get_height(), 256);
    DEBUG_EXPECT_TRUE(tex.get_format() == "RGBA");
    DEBUG_EXPECT_EQ(tex.get_data().size(), static_cast<size_t>(256 * 256 * 4));
}

DEBUG_TEST(webui_texture, texture_upload_download) {
    rhi::webui::webui_texture tex(1, 2, 2, "RGBA");
    const uint8_t pixels[] = {
        255, 0, 0, 255,
        0, 255, 0, 255,
        0, 0, 255, 255,
        255, 255, 0, 255
    };
    DEBUG_EXPECT_TRUE(tex.upload_data(pixels, sizeof(pixels)));
    uint8_t downloaded[16] = {};
    DEBUG_EXPECT_TRUE(tex.download_data(downloaded, sizeof(downloaded)));
    DEBUG_EXPECT_EQ(static_cast<int>(downloaded[0]), 255);
    DEBUG_EXPECT_EQ(static_cast<int>(downloaded[1]), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(downloaded[2]), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(downloaded[3]), 255);
    DEBUG_EXPECT_EQ(static_cast<int>(downloaded[4]), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(downloaded[5]), 255);
}

DEBUG_TEST(webui_texture, size_mismatch_rejected) {
    rhi::webui::webui_texture tex(1, 2, 2, "RGBA");
    uint8_t pixels[100] = {};
    DEBUG_EXPECT_FALSE(tex.upload_data(pixels, sizeof(pixels)));
}

DEBUG_TEST(webui_texture, partial_upload) {
    rhi::webui::webui_texture tex(1, 256, 256, "RGBA");
    uint8_t pixels[64] = {};
    DEBUG_EXPECT_TRUE(tex.upload_data(pixels, sizeof(pixels)));
}

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}
