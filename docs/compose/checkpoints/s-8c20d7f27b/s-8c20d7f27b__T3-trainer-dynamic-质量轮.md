# T3-trainer-dynamic-质量轮

生成时间：2026-12-12T04:10:17.864Z
> 会话：s-8c20d7f27b

## 本轮目标
T3 质量轮 B：独立复跑 test_v3_trainer（真实数据读数/同 seed 对拍/批次序/检查点）、锚定 5 项回归、CMake 依赖方向与循环依赖核对、范围与基线比对、真实数据取证与探针强度审查、v1 冻结核对。

## 变更文件
- 仅新增 build/ 产物（build/tests/Release/neural_network/test_v3_trainer.exe 重建，Release + TESTS=ON）
- 未改源码/测试/CMake/手册；git status 仍为 565 条（基线 556 + T3 九个新文件）

## 关键决策
- ctest 用锚定正则 ^(test_v3_trainer|test_train_loss_bridge|test_train_session|test_train_plan|test_yolov8_loss)$，避免宽正则命中未构建注册项造成伪红
- test_dag_trainer 不作为门，未运行；本轮红集为空
- CMake 新边 train→frontend 判定无循环；PUBLIC 过宽（仅 .cpp 使用）但非阻塞，记为观察项

## 验证方式与结果
build 成功；ctest -R ^test_v3_trainer$ 1/1 Passed 0.99s；直跑 exe 8/8 通过，含 epoch0/1/2 train-val、首批 loss 26.8809/末批 21.7083、同 seed first_diff=-1 max_abs=0 params_bit_equal=1、批次序 mismatches=0、检查点 params_bit_equal=1 与两处 V3TR1025、真实图探针 8/8；锚定 5 项 5/5 Passed 2.56s；numstat CMakeLists 29+/0-、v1 冻结 7/1 与 29/22 与基线一致；数据集 2721 jpg（212,601,460 B，min 15,394）；git status 565 vs 基线 556，新增仅 T3 九文件。

## 未完成项
（无）

## 遗留风险
- 真实图探针为「非占位」反向证明（与 generate_placeholder 公式逐语句同源），不验证像素语义正确性（通道序/letterbox 几何错误仍会通过），且断言阈值 real_count>=7 留 1 个占位容差
- train→frontend PUBLIC 把 frontend 及其 3 个依赖面传播给所有下游；改 PRIVATE 可收窄，当前不阻塞

## 下一步建议
可进入 T3 修复/验收收口；如需收窄依赖面，把 train 对 frontend 的链接改 PRIVATE 后重跑锚定三项。
