/**
 * @file test_id.cpp
 * @brief ID 模块测试程序
 *
 * 覆盖 UID 管理器与 sk-32 安全随机 token：
 * - UID 创建、递增与字符串表示
 * - 引用计数与 UID 值复用
 * - 自动生成、设置、比较与赋值
 * - 多线程并发安全
 * - token 生成、格式校验与恒定时间比较
 */

#include "debug/test.hpp"
#include "id/uid.hpp"

#include <atomic>
#include <chrono>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kNumThreads = 4;
constexpr int kOpsPerThread = 100;

} // namespace

// 基本 UID 创建：不同 UUID 获得严格递增的数值 ID
DEBUG_TEST(uid, basic_creation) {
    uid::UID uid1("test_basic_1");
    uid::UID uid2("test_basic_2");
    uid::UID uid3("test_basic_3");

    DEBUG_EXPECT_LT(uid1.get_uid(), uid2.get_uid());
    DEBUG_EXPECT_LT(uid2.get_uid(), uid3.get_uid());
    DEBUG_EXPECT_STREQ(uid1.get_uuid().c_str(), "test_basic_1");
    DEBUG_EXPECT_TRUE(uid1.to_string().find("test_basic_1") != std::string::npos);
    DEBUG_EXPECT_GE(uid1.get_uid(), 0LL);
}

// 引用计数：复制与同 UUID 重建共享同一个数值 ID
DEBUG_TEST(uid, reference_counting) {
    uid::UID original("ref_count_test");
    const long long original_uid = original.get_uid();

    {
        uid::UID copy(original);
        DEBUG_EXPECT_EQ(copy.get_uid(), original_uid);
        uid::UID assigned;
        assigned = original;
        DEBUG_EXPECT_EQ(assigned.get_uid(), original_uid);
    }

    uid::UID reused("ref_count_test");
    DEBUG_EXPECT_EQ(reused.get_uid(), original_uid);
}

// UID 复用：释放后的数值 ID 回到空闲集合并被后续 UID 取用
DEBUG_TEST(uid, uid_reuse) {
    std::set<long long> released;
    {
        uid::UID uids[3] = {uid::UID("reuse_slot_1"), uid::UID("reuse_slot_2"), uid::UID("reuse_slot_3")};
        for (int i = 0; i < 3; ++i) {
            released.insert(uids[i].get_uid());
        }
    }

    uid::UID fresh1("reuse_new_1");
    uid::UID fresh2("reuse_new_2");
    uid::UID fresh3("reuse_new_3");
    const long long fresh_values[3] = {fresh1.get_uid(), fresh2.get_uid(), fresh3.get_uid()};

    bool reused = false;
    for (int i = 0; i < 3; ++i) {
        if (released.find(fresh_values[i]) != released.end()) {
            reused = true;
            break;
        }
    }
    DEBUG_EXPECT_TRUE(reused);
}

// 自动生成 UUID 与显式设置 UUID
DEBUG_TEST(uid, auto_generate_and_set) {
    uid::UID value;
    DEBUG_EXPECT_STREQ(value.get_uuid().c_str(), "empty");

    value.generate();
    const std::string first_uuid = value.get_uuid();
    DEBUG_EXPECT_TRUE(first_uuid != "empty");

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    value.generate();
    DEBUG_EXPECT_STRNE(value.get_uuid().c_str(), first_uuid.c_str());

    value.set("explicit_uuid");
    DEBUG_EXPECT_STREQ(value.get_uuid().c_str(), "explicit_uuid");
}

// 比较与赋值操作符
DEBUG_TEST(uid, comparison_and_assignment) {
    uid::UID uid1("compare_alpha");
    uid::UID uid2("compare_alpha");
    uid::UID uid3("compare_beta");

    DEBUG_EXPECT_TRUE(uid1 == uid2);
    DEBUG_EXPECT_FALSE(uid1 == uid3);
    DEBUG_EXPECT_TRUE(uid1 == std::string("compare_alpha"));
    DEBUG_EXPECT_TRUE(uid1 < uid3);

    uid::UID target;
    target = "assign_from_string";
    DEBUG_EXPECT_STREQ(target.get_uuid().c_str(), "assign_from_string");
    target = uid1;
    DEBUG_EXPECT_EQ(target.get_uid(), uid1.get_uid());
}

// 多线程并发创建与读取 UID
DEBUG_TEST(uid, thread_safety) {
    std::atomic<bool> all_ok{true};
    std::vector<std::thread> threads;

    auto worker = [&all_ok](int thread_id) {
        for (int i = 0; i < kOpsPerThread; ++i) {
            const std::string uuid = "thread_" + std::to_string(thread_id) + "_uid_" + std::to_string(i);
            uid::UID value(uuid);
            if (value.get_uuid() != uuid || value.get_uid() < 0 || value.to_string().empty()) {
                all_ok.store(false);
            }
        }
    };

    for (int i = 0; i < kNumThreads; ++i) {
        threads.emplace_back(worker, i);
    }
    for (auto& t : threads) {
        t.join();
    }

    DEBUG_EXPECT_TRUE(all_ok.load());
}

// 流输出与 to_string 一致
DEBUG_TEST(uid, stream_output) {
    uid::UID value("stream_test");
    std::ostringstream oss;
    oss << value;
    DEBUG_EXPECT_STREQ(oss.str().c_str(), value.to_string().c_str());
}

// sk-32 token 生成与纯格式校验
DEBUG_TEST(uid, sk_token_format) {
    const std::string token = uid::generate_sk_token();
    DEBUG_EXPECT_EQ(token.size(), uid::sk_token_total_len);
    DEBUG_EXPECT_TRUE(uid::is_valid_sk_token(token));
    DEBUG_EXPECT_EQ(token.compare(0, 3, "sk-"), 0);

    std::string bad_prefix = token;
    bad_prefix[0] = 'S';
    DEBUG_EXPECT_FALSE(uid::is_valid_sk_token(bad_prefix));
    DEBUG_EXPECT_FALSE(uid::is_valid_sk_token(token.substr(0, uid::sk_token_total_len - 1)));
    DEBUG_EXPECT_FALSE(uid::is_valid_sk_token("sk-" + std::string(uid::sk_token_printable_len, ' ')));
    DEBUG_EXPECT_FALSE(uid::is_valid_sk_token(""));
}

// sk-32 token 恒定时间比较
DEBUG_TEST(uid, sk_token_equal) {
    const std::string token = uid::generate_sk_token();
    DEBUG_EXPECT_TRUE(uid::sk_token_equal(token, token));
    DEBUG_EXPECT_TRUE(uid::sk_token_equal("sk-abc", "sk-abc"));
    DEBUG_EXPECT_FALSE(uid::sk_token_equal("sk-abc", "sk-Abd"));
    DEBUG_EXPECT_FALSE(uid::sk_token_equal(token, token.substr(0, token.size() - 1)));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
