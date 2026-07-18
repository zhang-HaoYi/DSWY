/**
 * @file test_docker_ipc.cpp
 * @brief Docker IPC 子模块测试
 * @details 验证跨平台 API 一致性、Windows 空桩行为、命令安全校验及 Linux 下 Docker 命令执行。
 */

#include <debug/test.hpp>
#include "communication/docker/docker_ipc.hpp"

// Windows 平台：验证空桩行为
DEBUG_TEST(docker_ipc_windows, unsupported_platform) {
#ifdef _WIN32
    DEBUG_EXPECT_FALSE(docker_ipc::docker_client::is_docker_available());
    DEBUG_EXPECT_FALSE(docker_ipc::docker_client::is_daemon_running());

    docker_ipc::docker_client client;
    auto result = client.execute_raw("docker --version");
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(result.error(), docker_ipc::docker_error::unsupported_platform);
#else
    // Linux 下该测试无意义，直接通过
    DEBUG_EXPECT_TRUE(true);
#endif
}

// 命令安全校验：空命令
DEBUG_TEST(docker_ipc_security, empty_command) {
#ifdef __linux__
    docker_ipc::docker_client client;
    auto result = client.execute_raw("");
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(result.error(), docker_ipc::docker_error::invalid_command);
#else
    DEBUG_EXPECT_TRUE(true);
#endif
}

// 命令安全校验：非 docker 开头
DEBUG_TEST(docker_ipc_security, non_docker_command) {
#ifdef __linux__
    docker_ipc::docker_client client;
    auto result = client.execute_raw("ls -la");
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(result.error(), docker_ipc::docker_error::invalid_command);
#else
    DEBUG_EXPECT_TRUE(true);
#endif
}

// 命令安全校验：多 docker 字段拼接
DEBUG_TEST(docker_ipc_security, multiple_docker_fields) {
#ifdef __linux__
    docker_ipc::docker_client client;
    auto result = client.execute_raw("docker ps; docker images");
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(result.error(), docker_ipc::docker_error::invalid_command);
#else
    DEBUG_EXPECT_TRUE(true);
#endif
}

// 命令安全校验：危险模式 rm -rf /
DEBUG_TEST(docker_ipc_security, dangerous_rm_rf) {
#ifdef __linux__
    docker_ipc::docker_client client;
    auto result = client.execute_raw("docker exec mycontainer rm -rf /");
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(result.error(), docker_ipc::docker_error::invalid_command);
#else
    DEBUG_EXPECT_TRUE(true);
#endif
}

// 命令安全校验：危险模式 dd
DEBUG_TEST(docker_ipc_security, dangerous_dd) {
#ifdef __linux__
    docker_ipc::docker_client client;
    auto result = client.execute_raw("docker exec mycontainer dd if=/dev/zero of=/dev/sda");
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(result.error(), docker_ipc::docker_error::invalid_command);
#else
    DEBUG_EXPECT_TRUE(true);
#endif
}

// 命令安全校验：sudo 提权下 exec 被拦截
DEBUG_TEST(docker_ipc_security, sudo_exec_blocked) {
#ifdef __linux__
    docker_ipc::docker_client client;
    auto result = client.execute_raw("sudo docker exec mycontainer echo hello");
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(result.error(), docker_ipc::docker_error::invalid_command);
#else
    DEBUG_EXPECT_TRUE(true);
#endif
}

// 命令安全校验：sudo 提权下允许 version
DEBUG_TEST(docker_ipc_security, sudo_version_allowed) {
#ifdef __linux__
    docker_ipc::docker_client client;
    // 仅校验通过，不实际执行（因为可能没有 Docker 环境）
    auto result = client.execute_raw("sudo docker version");
    if (!docker_ipc::docker_client::is_docker_available()) {
        // 没有 Docker 时会返回 not_available，但安全校验已通过
        DEBUG_EXPECT_TRUE(result.error() == docker_ipc::docker_error::not_available ||
                          result.error() == docker_ipc::docker_error::daemon_not_running);
    }
#else
    DEBUG_EXPECT_TRUE(true);
#endif
}

// Linux 平台：真实 Docker 命令执行（如果 Docker 可用）
DEBUG_TEST(docker_ipc_linux, version_and_list) {
#ifdef __linux__
    docker_ipc::docker_client client;
    if (!docker_ipc::docker_client::is_docker_available()) {
        DEBUG_EXPECT_TRUE(true); // Docker 不可用，跳过
        return;
    }

    // 测试 docker --version
    auto version_result = client.execute_raw("docker --version");
    if (docker_ipc::docker_client::is_daemon_running()) {
        DEBUG_EXPECT_TRUE(version_result.ok());
        DEBUG_EXPECT_TRUE(version_result.value().stdout_text.find("Docker") != std::string::npos);

        // 测试容器列表解析
        auto ps_result = client.container_ps(true);
        DEBUG_EXPECT_TRUE(ps_result.ok());

        // 测试镜像列表解析
        auto image_result = client.image_list();
        DEBUG_EXPECT_TRUE(image_result.ok());

        // 测试网络列表解析
        auto network_result = client.network_list();
        DEBUG_EXPECT_TRUE(network_result.ok());
    } else {
        // daemon 未运行，execute_raw 应返回 daemon_not_running
        DEBUG_EXPECT_FALSE(version_result.ok());
    }
#else
    DEBUG_EXPECT_TRUE(true);
#endif
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
