// ==============================================================================
// test_webui_buffer.cpp
// WebUI 缓冲对象单元测试（debug::test 框架）
// ==============================================================================
#include "debug/test.hpp"
#include "rhi/webui/resources/webui_buffer.h"

#include <cstdint>

DEBUG_TEST(webui_buffer, creation) {
    const rhi::webui::webui_buffer buf(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    DEBUG_EXPECT_EQ(buf.get_id(), 1u);
    DEBUG_EXPECT_EQ(buf.get_size(), static_cast<size_t>(1024));
    DEBUG_EXPECT_TRUE(buf.get_target() == "ARRAY_BUFFER");
    DEBUG_EXPECT_TRUE(buf.get_usage() == "STATIC_DRAW");
}

DEBUG_TEST(webui_buffer, upload_download) {
    rhi::webui::webui_buffer buf(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    const float vertices[] = {0.0f, 0.0f, 1.0f, 0.0f, 0.5f, 1.0f};
    DEBUG_EXPECT_TRUE(buf.upload_data(vertices, sizeof(vertices)));
    float downloaded[6] = {};
    DEBUG_EXPECT_TRUE(buf.download_data(downloaded, sizeof(downloaded)));
    DEBUG_EXPECT_TRUE(downloaded[0] == 0.0f);
    DEBUG_EXPECT_TRUE(downloaded[2] == 1.0f);
    DEBUG_EXPECT_TRUE(downloaded[4] == 0.5f);
    DEBUG_EXPECT_TRUE(downloaded[5] == 1.0f);
}

DEBUG_TEST(webui_buffer, map_unmap) {
    rhi::webui::webui_buffer buf(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    void* ptr = buf.map();
    DEBUG_EXPECT_TRUE(ptr != nullptr);
    auto* float_ptr = static_cast<float*>(ptr);
    float_ptr[0] = 1.0f;
    float_ptr[1] = 2.0f;
    float_ptr[2] = 3.0f;
    buf.unmap();
    float downloaded[3] = {};
    DEBUG_EXPECT_TRUE(buf.download_data(downloaded, sizeof(downloaded)));
    DEBUG_EXPECT_TRUE(downloaded[0] == 1.0f);
    DEBUG_EXPECT_TRUE(downloaded[1] == 2.0f);
    DEBUG_EXPECT_TRUE(downloaded[2] == 3.0f);
}

DEBUG_TEST(webui_buffer, offset_upload) {
    rhi::webui::webui_buffer buf(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    const float data1[] = {1.0f, 2.0f};
    const float data2[] = {3.0f, 4.0f};
    DEBUG_EXPECT_TRUE(buf.upload_data(data1, sizeof(data1), 0));
    DEBUG_EXPECT_TRUE(buf.upload_data(data2, sizeof(data2), sizeof(data1)));
    float downloaded[4] = {};
    DEBUG_EXPECT_TRUE(buf.download_data(downloaded, sizeof(downloaded)));
    DEBUG_EXPECT_TRUE(downloaded[0] == 1.0f);
    DEBUG_EXPECT_TRUE(downloaded[1] == 2.0f);
    DEBUG_EXPECT_TRUE(downloaded[2] == 3.0f);
    DEBUG_EXPECT_TRUE(downloaded[3] == 4.0f);
}

DEBUG_TEST(webui_buffer, overflow_rejected) {
    rhi::webui::webui_buffer buf(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    float data[1024] = {};
    DEBUG_EXPECT_FALSE(buf.upload_data(data, sizeof(data), 1));
}

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}
