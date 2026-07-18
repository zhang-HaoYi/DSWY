// 最简测试 - 验证 network.h 能否独立编译
#include "AI/network/api/network.h"
#include "message/print.hpp"

int main() {
    print(MES::_inf, "创建网络...");
    auto model = AI::network::network::create("mlp")
        .layers({2, 4, 1})
        .activation("relu")
        .optimizer("adam")
        .build();
    
    if (model.get_state() == AI::network::network_state::INITIALIZED) {
        print(MES::_inf, "网络创建成功");
    } else {
        print(MES::_err, "网络创建失败");
    }
    return 0;
}