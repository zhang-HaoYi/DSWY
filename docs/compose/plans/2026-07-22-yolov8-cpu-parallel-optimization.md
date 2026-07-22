# test_yolov8 调用链分析与 CPU 并行优化方案

> 分析范围：test_yolov8.cpp → AI::network 模块 → yolov8 兼容层
> 约束：不引入第三方库（无 OpenMP），复用 thread::pool + dag_scheduler + bitmap_manager 已有基础设施

---

## 一、完整调用链

### 1.1 入口 → API 层

```
test_yolov8.cpp::main()
  └── debug::test::run_all_tests(config)
       └── DEBUG_TEST_F(yolov8_fixture, cpu_train)           [L78]
            └── run_training("cpu")                            [L51]
                 │  cfg.dataset_path, yaml_path, epochs=2
                 │  batch_size=16, lr=0.001f
                 └── AI::network::network::train_from_config(cfg)
                       │  [include/AI/network/api/network.h]
                       └── api::full_trainer::