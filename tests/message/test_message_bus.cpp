/**
 * @file test_message_bus.cpp
 * @brief 进程内消息基础设施测试
 *
 * 测试覆盖：
 * 1. message_queue 基本 push/pop
 * 2. message_queue 溢出策略
 * 3. message_queue 多消费者竞争
 * 4. message_queue broadcast 模式
 * 5. message_tree 单级路由
 * 6. message_tree 通配符匹配
 * 7. message_tree 取消订阅
 * 8. message_bus 发布订阅
 * 9. message_bus spin_once 异步消费
 * 10. queue_transport 集成
 * 11. node_handle async 模式
 * 12. 线程安全并发测试
 */

#include "message/core/message_tree.h"
#include "message/core/message_queue.h"
#include "message/core/message_bus.h"
#include "message/node/queue_transport.h"
#include "message/node/node_handle.h"

#include <iostream>
#include <cassert>
#include <thread>
#include <atomic>
#include <chrono>
#include <vector>
#include <string>

using namespace message::core;
using namespace message::node;

static int g_passed = 0;
static int g_failed = 0;

#define TEST(name) \
    std::cout << "[TEST] " << name << " ... "; \
    try

#define PASS() \
    std::cout << "PASS" << std::endl; \
    g_passed++

#define FAIL(msg) \
    std::cout << "FAIL: " << msg << std::endl; \
    g_failed++

#define ASSERT_EQ(a, b) \
    if ((a) != (b)) { \
        throw std::runtime_error("ASSERT_EQ failed at line " + std::to_string(__LINE__)); \
    }

#define ASSERT_TRUE(expr) \
    if (!(expr)) { \
        throw std::runtime_error("ASSERT_TRUE failed at line " + std::to_string(__LINE__)); \
    }

// ============================================================
// Test 1: message_queue 基本 push/pop
// ============================================================

void test_queue_basic() {
    TEST("message_queue 基本 push/pop") {
        message_queue<int> q({10, overflow_policy::drop_oldest, consumer_mode::single});

        ASSERT_TRUE(q.empty());
        ASSERT_EQ(q.size(), 0u);

        q.push(1);
        q.push(2);
        q.push(3);

        ASSERT_EQ(q.size(), 3u);
        ASSERT_TRUE(!q.empty());

        int val;
        ASSERT_TRUE(q.try_pop(val));
        ASSERT_EQ(val, 1);

        ASSERT_TRUE(q.try_pop(val));
        ASSERT_EQ(val, 2);

        ASSERT_TRUE(q.try_pop(val));
        ASSERT_EQ(val, 3);

        ASSERT_TRUE(q.empty());
        ASSERT_TRUE(!q.try_pop(val));

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 2: message_queue 溢出策略
// ============================================================

void test_queue_overflow_drop_oldest() {
    TEST("message_queue 溢出策略 drop_oldest") {
        message_queue<int> q({3, overflow_policy::drop_oldest, consumer_mode::single});

        q.push(1);
        q.push(2);
        q.push(3);
        ASSERT_TRUE(q.full());

        // 第 4 个消息应该丢弃最旧的（1）
        ASSERT_TRUE(q.push(4));
        ASSERT_EQ(q.size(), 3u);

        int val;
        q.try_pop(val);
        ASSERT_EQ(val, 2);  // 1 被丢弃了

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

void test_queue_overflow_reject() {
    TEST("message_queue 溢出策略 reject") {
        message_queue<int> q({2, overflow_policy::reject, consumer_mode::single});

        q.push(1);
        q.push(2);
        ASSERT_TRUE(q.full());

        // 满时应该返回 false
        ASSERT_TRUE(!q.push(3));
        ASSERT_EQ(q.size(), 2u);

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 3: message_queue 多消费者竞争
// ============================================================

void test_queue_multi_compete() {
    TEST("message_queue 多消费者竞争") {
        message_queue<int> q({100, overflow_policy::drop_oldest, consumer_mode::multi_compete});

        for (int i = 0; i < 10; ++i) {
            q.push(i);
        }

        std::atomic<int> total_popped{0};
        std::vector<std::thread> threads;

        for (int t = 0; t < 3; ++t) {
            threads.emplace_back([&q, &total_popped]() {
                int val;
                while (q.try_pop(val)) {
                    total_popped++;
                }
            });
        }

        for (auto& th : threads) th.join();

        ASSERT_EQ(total_popped.load(), 10);
        ASSERT_TRUE(q.empty());

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 4: message_queue broadcast 模式
// ============================================================

void test_queue_broadcast() {
    TEST("message_queue broadcast 模式") {
        message_queue<int> q({100, overflow_policy::drop_oldest, consumer_mode::broadcast});

        uint64_t consumer_a = q.broadcast_register();
        uint64_t consumer_b = q.broadcast_register();

        q.push(10);
        q.push(20);

        int val;
        // 消费者 A 从头读
        ASSERT_TRUE(q.try_pop_for(val, consumer_a));
        ASSERT_EQ(val, 10);
        ASSERT_TRUE(q.try_pop_for(val, consumer_a));
        ASSERT_EQ(val, 20);

        // 消费者 B 也从头读（独立偏移）
        ASSERT_TRUE(q.try_pop_for(val, consumer_b));
        ASSERT_EQ(val, 10);
        ASSERT_TRUE(q.try_pop_for(val, consumer_b));
        ASSERT_EQ(val, 20);

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 5: message_tree 单级路由
// ============================================================

void test_tree_single_level() {
    TEST("message_tree 单级路由") {
        message_tree tree;

        std::atomic<int> count{0};
        std::string last_data;

        tree.subscribe("/camera/image", [&](const std::string& topic, const std::string& data) {
            count++;
            last_data = data;
        });

        tree.publish("/camera/image", "frame1");
        ASSERT_EQ(count.load(), 1);
        ASSERT_EQ(last_data, std::string("frame1"));

        // 不匹配的 topic
        tree.publish("/lidar/points", "pts1");
        ASSERT_EQ(count.load(), 1);

        ASSERT_EQ(tree.match_count("/camera/image"), 1u);
        ASSERT_EQ(tree.subscription_count(), 1u);

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 6: message_tree 通配符匹配
// ============================================================

void test_tree_wildcard() {
    TEST("message_tree 通配符匹配 (+ 和 *)") {
        message_tree tree;

        std::atomic<int> count_all{0};
        std::atomic<int> count_sensor{0};

        // * 匹配 /sensor/ 下所有
        tree.subscribe("/sensor/*", [&](const std::string&, const std::string&) {
            count_all++;
        });

        // + 匹配 /sensor/ 下一级
        tree.subscribe("/sensor/+/image", [&](const std::string&, const std::string&) {
            count_sensor++;
        });

        tree.publish("/sensor/camera/image", "img1");
        ASSERT_EQ(count_all.load(), 1);   // * 匹配
        ASSERT_EQ(count_sensor.load(), 1); // + 匹配

        tree.publish("/sensor/lidar/points", "pts1");
        ASSERT_EQ(count_all.load(), 2);   // * 匹配
        ASSERT_EQ(count_sensor.load(), 1); // + 不匹配（不是 image）

        tree.publish("/sensor/camera/depth", "d1");
        ASSERT_EQ(count_all.load(), 3);   // * 匹配
        ASSERT_EQ(count_sensor.load(), 1); // + 不匹配（不是 image）

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 7: message_tree 取消订阅
// ============================================================

void test_tree_unsubscribe() {
    TEST("message_tree 取消订阅") {
        message_tree tree;

        std::atomic<int> count{0};

        uint64_t id = tree.subscribe("/test", [&](const std::string&, const std::string&) {
            count++;
        });

        tree.publish("/test", "msg1");
        ASSERT_EQ(count.load(), 1);

        tree.unsubscribe(id);

        tree.publish("/test", "msg2");
        ASSERT_EQ(count.load(), 1);  // 不再收到

        ASSERT_EQ(tree.subscription_count(), 0u);

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 8: message_bus 发布订阅
// ============================================================

void test_bus_pubsub() {
    TEST("message_bus 发布订阅") {
        message_bus bus({10, overflow_policy::drop_oldest,
                        consumer_mode::single});

        std::atomic<int> received{0};
        std::string last_data;

        bus.subscribe("/camera/image", [&](const std::string& data) {
            received++;
            last_data = data;
        });

        bus.publish("/camera/image", "frame1");
        bus.publish("/camera/image", "frame2");

        // 需要 spin_once 驱动消费
        bus.spin_once();
        ASSERT_EQ(received.load(), 1);
        ASSERT_EQ(last_data, std::string("frame1"));

        bus.spin_once();
        ASSERT_EQ(received.load(), 2);
        ASSERT_EQ(last_data, std::string("frame2"));

        bus.shutdown();
        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 9: message_bus spin_once 异步消费
// ============================================================

void test_bus_spin_once() {
    TEST("message_bus spin_once 异步消费") {
        message_bus bus({100, overflow_policy::drop_oldest,
                        consumer_mode::single});

        std::atomic<int> count{0};

        bus.subscribe("/data", [&](const std::string&) {
            count++;
        });

        // 发布 5 条消息
        for (int i = 0; i < 5; ++i) {
            bus.publish("/data", "msg_" + std::to_string(i));
        }

        // 一次 spin_once 只消费一条
        bus.spin_once();
        ASSERT_EQ(count.load(), 1);

        // 继续消费直到空
        while (bus.pending_count("/data") > 0) {
            bus.spin_once();
        }
        ASSERT_EQ(count.load(), 5);

        bus.shutdown();
        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 10: queue_transport 集成
// ============================================================

void test_queue_transport() {
    TEST("queue_transport 集成") {
        queue_transport qt;
        qt.start();

        std::atomic<int> received{0};
        std::string last_data;

        qt.subscribe("/test", [&](const std::string& data) {
            received++;
            last_data = data;
        });

        qt.publish("/test", "hello");
        qt.publish("/test", "world");

        // 异步消费
        qt.spin_once();
        ASSERT_EQ(received.load(), 1);
        ASSERT_EQ(last_data, std::string("hello"));

        qt.spin_once();
        ASSERT_EQ(received.load(), 2);
        ASSERT_EQ(last_data, std::string("world"));

        // service 调用（同步）
        qt.advertise_service("/add", [](const std::string& req) -> std::string {
            return "ok";
        });
        std::string resp = qt.call_service("", 0, "/add", "{}");
        ASSERT_EQ(resp, std::string("ok"));

        qt.shutdown();
        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 11: node_handle async 模式
// ============================================================

void test_node_handle_async() {
    TEST("node_handle async 模式") {
        auto node = node_handle::create("async_node", node_mode::async);

        std::atomic<int> received{0};

        auto sub = node->subscribe<std::string>("/topic", [&](const std::string& data) {
            received++;
        });

        auto pub = node->advertise<std::string>("/topic");
        pub.publish("msg1");
        pub.publish("msg2");

        // 需要 spin_once 驱动消费
        node->spin_once();
        ASSERT_EQ(received.load(), 1);

        node->spin_once();
        ASSERT_EQ(received.load(), 2);

        node->shutdown();
        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// Test 12: 线程安全并发测试
// ============================================================

void test_concurrent_safety() {
    TEST("线程安全：多线程并发 publish/pop") {
        const int producer_count = 4;
        const int msgs_per_producer = 1000;
        const int total = producer_count * msgs_per_producer;

        // 容量 ≥ 总消息数：本用例验证线程安全而非溢出，
        // 否则 drop_oldest 丢消息后 consumed 永远到不了 total → 消费者死循环挂死
        message_queue<int> q({static_cast<size_t>(total),
                              overflow_policy::drop_oldest,
                              consumer_mode::multi_compete});

        std::atomic<int> produced{0};
        std::atomic<int> consumed{0};

        std::vector<std::thread> producers;
        for (int p = 0; p < producer_count; ++p) {
            producers.emplace_back([&q, &produced, p, msgs_per_producer]() {
                for (int i = 0; i < msgs_per_producer; ++i) {
                    q.push(p * msgs_per_producer + i);
                    produced++;
                }
            });
        }

        std::vector<std::thread> consumers;
        for (int c = 0; c < 2; ++c) {
            consumers.emplace_back([&q, &consumed, total]() {
                int val;
                int idle = 0;
                while (consumed.load() < total) {
                    if (q.try_pop(val)) {
                        consumed++;
                        idle = 0;
                    } else if (++idle > 200000000) {
                        break;  // 兜底：久无进展则退出，避免测试无限挂死
                    }
                }
            });
        }

        for (auto& t : producers) t.join();
        // 等待消费者处理完
        for (auto& t : consumers) t.join();

        ASSERT_EQ(consumed.load(), total);

        PASS();
    } catch (const std::exception& e) {
        FAIL(e.what());
    }
}

// ============================================================
// main
// ============================================================

int main() {
    std::cout << "========================================" << std::endl;
    std::cout << "  进程内消息基础设施测试" << std::endl;
    std::cout << "========================================" << std::endl;

    // message_queue 测试
    test_queue_basic();
    test_queue_overflow_drop_oldest();
    test_queue_overflow_reject();
    test_queue_multi_compete();
    test_queue_broadcast();

    // message_tree 测试
    test_tree_single_level();
    test_tree_wildcard();
    test_tree_unsubscribe();

    // message_bus 测试
    test_bus_pubsub();
    test_bus_spin_once();

    // 集成测试
    test_queue_transport();
    test_node_handle_async();
    test_concurrent_safety();

    std::cout << "========================================" << std::endl;
    std::cout << "  结果: " << g_passed << " 通过, " << g_failed << " 失败" << std::endl;
    std::cout << "========================================" << std::endl;

    return g_failed > 0 ? 1 : 0;
}
