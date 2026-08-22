#include <cassert>
#include <iostream>
#include <string>
#include <vector>
#include <cstring>
#include "rhi/webui/protocol/message.h"

void test_header_validation() {
    rhi::webui::message_header valid{0x52484957, rhi::webui::message_type::json_command, 100, 1};
    assert(rhi::webui::validate_header(valid));
    
    rhi::webui::message_header invalid{0x12345678, rhi::webui::message_type::json_command, 100, 1};
    assert(!rhi::webui::validate_header(invalid));
    
    std::cout << "test_header_validation PASSED" << std::endl;
}

void test_message_creation() {
    rhi::webui::message msg;
    msg.header.magic = 0x52484957;
    msg.header.type = rhi::webui::message_type::json_command;
    msg.header.payload_size = 10;
    msg.header.request_id = 42;
    msg.payload.resize(10);
    
    assert(msg.header.magic == 0x52484957);
    assert(msg.header.type == rhi::webui::message_type::json_command);
    assert(msg.header.request_id == 42);
    assert(msg.payload.size() == 10);
    
    std::cout << "test_message_creation PASSED" << std::endl;
}

void test_json_command_message() {
    std::string json_str = R"({"command":"drawArrays","count":3})";
    std::vector<uint8_t> json_data(json_str.begin(), json_str.end());
    
    auto msg = rhi::webui::message::create_json_command(1, json_data);
    
    assert(msg.is_valid());
    assert(msg.header.type == rhi::webui::message_type::json_command);
    assert(msg.header.request_id == 1);
    assert(msg.header.payload_size == json_data.size());
    assert(msg.payload == json_data);
    
    std::cout << "test_json_command_message PASSED" << std::endl;
}

void test_binary_data_message() {
    float vertices[] = {0.0f, 0.0f, 1.0f, 0.0f, 0.5f, 1.0f};
    uint32_t resource_id = 42;
    
    auto msg = rhi::webui::message::create_binary_data(2, resource_id, vertices, sizeof(vertices));
    
    assert(msg.is_valid());
    assert(msg.header.type == rhi::webui::message_type::binary_data);
    assert(msg.header.request_id == 2);
    assert(msg.header.payload_size == 4 + sizeof(vertices));
    
    // 验证 resource_id
    uint32_t extracted_id;
    std::memcpy(&extracted_id, msg.payload.data(), 4);
    assert(extracted_id == resource_id);
    
    // 验证数据
    float extracted_vertices[6];
    std::memcpy(extracted_vertices, msg.payload.data() + 4, sizeof(vertices));
    assert(extracted_vertices[0] == 0.0f);
    assert(extracted_vertices[1] == 0.0f);
    assert(extracted_vertices[2] == 1.0f);
    
    std::cout << "test_binary_data_message PASSED" << std::endl;
}

void test_response_message() {
    std::string json_str = R"({"success":true})";
    std::vector<uint8_t> json_data(json_str.begin(), json_str.end());
    
    auto success_msg = rhi::webui::message::create_response(3, true, json_data);
    assert(success_msg.is_valid());
    assert(success_msg.header.type == rhi::webui::message_type::json_response);
    assert(success_msg.header.request_id == 3);
    
    auto error_msg = rhi::webui::message::create_response(4, false, json_data);
    assert(error_msg.is_valid());
    assert(error_msg.header.type == rhi::webui::message_type::error_response);
    assert(error_msg.header.request_id == 4);
    
    std::cout << "test_response_message PASSED" << std::endl;
}

void test_serialize_deserialize() {
    std::string json_str = R"({"command":"clear","mask":"COLOR_BUFFER_BIT"})";
    std::vector<uint8_t> json_data(json_str.begin(), json_str.end());
    
    auto original = rhi::webui::message::create_json_command(5, json_data);
    auto serialized = rhi::webui::serialize_message(original);
    
    assert(serialized.size() == sizeof(rhi::webui::message_header) + json_data.size());
    
    auto deserialized = rhi::webui::deserialize_message(serialized.data(), serialized.size());
    
    assert(deserialized.is_valid());
    assert(deserialized.header.type == rhi::webui::message_type::json_command);
    assert(deserialized.header.request_id == 5);
    assert(deserialized.header.payload_size == json_data.size());
    assert(deserialized.payload == json_data);
    
    std::cout << "test_serialize_deserialize PASSED" << std::endl;
}

int main() {
    test_header_validation();
    test_message_creation();
    test_json_command_message();
    test_binary_data_message();
    test_response_message();
    test_serialize_deserialize();
    std::cout << "All message tests PASSED" << std::endl;
    return 0;
}
