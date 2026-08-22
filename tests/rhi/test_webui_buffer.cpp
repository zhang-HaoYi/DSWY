#include <cassert>
#include <iostream>
#include <vector>
#include <cstdint>
#include <cstring>
#include "rhi/webui/resources/webui_buffer.h"

void test_buffer_creation() {
    rhi::webui::webui_buffer buf(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    
    assert(buf.get_id() == 1);
    assert(buf.get_size() == 1024);
    assert(buf.get_target() == "ARRAY_BUFFER");
    assert(buf.get_usage() == "STATIC_DRAW");
    
    std::cout << "test_buffer_creation PASSED" << std::endl;
}

void test_buffer_upload() {
    rhi::webui::webui_buffer buf(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    
    float vertices[] = {0.0f, 0.0f, 1.0f, 0.0f, 0.5f, 1.0f};
    bool ok = buf.upload_data(vertices, sizeof(vertices));
    assert(ok);
    
    float downloaded[6];
    ok = buf.download_data(downloaded, sizeof(downloaded));
    assert(ok);
    
    assert(downloaded[0] == 0.0f);
    assert(downloaded[1] == 0.0f);
    assert(downloaded[2] == 1.0f);
    assert(downloaded[3] == 0.0f);
    assert(downloaded[4] == 0.5f);
    assert(downloaded[5] == 1.0f);
    
    std::cout << "test_buffer_upload PASSED" << std::endl;
}

void test_buffer_map() {
    rhi::webui::webui_buffer buf(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    
    void* ptr = buf.map();
    assert(ptr != nullptr);
    
    float* float_ptr = static_cast<float*>(ptr);
    float_ptr[0] = 1.0f;
    float_ptr[1] = 2.0f;
    float_ptr[2] = 3.0f;
    
    buf.unmap();
    
    float downloaded[3];
    buf.download_data(downloaded, sizeof(downloaded));
    assert(downloaded[0] == 1.0f);
    assert(downloaded[1] == 2.0f);
    assert(downloaded[2] == 3.0f);
    
    std::cout << "test_buffer_map PASSED" << std::endl;
}

void test_buffer_offset() {
    rhi::webui::webui_buffer buf(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    
    float data1[] = {1.0f, 2.0f};
    float data2[] = {3.0f, 4.0f};
    
    buf.upload_data(data1, sizeof(data1), 0);
    buf.upload_data(data2, sizeof(data2), sizeof(data1));
    
    float downloaded[4];
    buf.download_data(downloaded, sizeof(downloaded));
    
    assert(downloaded[0] == 1.0f);
    assert(downloaded[1] == 2.0f);
    assert(downloaded[2] == 3.0f);
    assert(downloaded[3] == 4.0f);
    
    std::cout << "test_buffer_offset PASSED" << std::endl;
}

void test_buffer_overflow() {
    rhi::webui::webui_buffer buf(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    
    float data[1024];
    bool ok = buf.upload_data(data, sizeof(data), 1); // 超出边界
    assert(!ok);
    
    std::cout << "test_buffer_overflow PASSED" << std::endl;
}

int main() {
    test_buffer_creation();
    test_buffer_upload();
    test_buffer_map();
    test_buffer_offset();
    test_buffer_overflow();
    std::cout << "All buffer tests PASSED" << std::endl;
    return 0;
}
