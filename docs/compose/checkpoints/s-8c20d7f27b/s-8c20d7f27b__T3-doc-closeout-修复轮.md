# T3-doc-closeout-修复轮

生成时间：2026-12-12T05:18:55.190Z
> 会话：s-8c20d7f27b

## 本轮目标
按审查结论收尾 T3 文档：补齐手册 §13.7 错误码表漏登的 4 条分支（逐字对齐 trainer.cpp 判断条件与消息原文），并统一 trainer.h 头注释与手册表的口径（二选一，不双份维护）。只改文档与头注释，不改逻辑代码。

## 变更文件
- docs/开发手册/ai/neural_network/v3/train.md §13.7 V3TR1019 行：追加「批次划分失败（build_batches 返回失败，当前实现只有「批大小不能为 0」一条）」(src/AI/neural_network/v3/train/trainer.cpp:581-584、608-611)
- docs/开发手册/ai/neural_network/v3/train.md §13.7 V3TR1020 行：追加「num_classes 非法值（只接受正整数、-1 或 auto）」(trainer.cpp:336-339)、「IR 中没有 detect_head 节点」(trainer.cpp:383-386)、「detect_head 节点无 output_00 端口声明」(trainer.cpp:387-391)、「det 输出不是图输出（无法作为损失输入）」(trainer.cpp:393-396)
- docs/开发手册/ai/neural_network/v3/train.md §13.7 V3TR1026 行：追加「验证集无有效样本可评估（count 为 0：全部读取、前向或损失计算失败）」(trainer.cpp:949-953)
- docs/开发手册/ai/neural_network/v3/train.md：表后新增「两条分支的边界登记」两条注记（1019 属防御性分支，正规路径不可达；1026 只在验证阶段、批步跑完后出现并使该 epoch 失败），每条注记带 trainer.cpp 行号锚
- include/AI/neural_network/v3/train/trainer.h：错误码头注释按方案②收敛为一句摘要 + 权威指向（手册 train.md 第 13.7 节 + trainer.cpp 的 fail 调用），删除原来逐条复制的 8 码触发条件清单，避免头注释与手册双份维护漂移
- include/AI/neural_network/v3/train/trainer.h：错误码常量组注释由「与文件头错误码表一一对应」改为指向手册 §13.7 权威表（原句在删表后会指向不存在的东西）

## 关键决策
- 头注释与手册二选一时选②（头注释只留一句摘要 + 权威指向）：①要逐条补 5 处且日后每次改码都要双改，冲突面最大；②一次删除双份事实源，符合 STANDARDS.md §9「同一事实只允许在一处作为权威记载」
- V3TR1020 额外显式登记「IR 中没有 detect_head 节点」：原表只有笼统的「无 detect_head」，实际代码里 NetworkConfig 层（:288-291）与 lowering 后 IR 层（:383-386）是两条独立判断，合并会掩盖后者
- V3TR1019 的「批次划分失败」如实登记为防御性分支并给出行号，不把它写成常规可达路径（batch_size==0 已在 :244-247 前置拒绝）

## 验证方式与结果
grep 核对全部新增分支的消息原文均存在于 trainer.cpp：批次划分失败=:582（kErrTrainerConfig）、批大小不能为 0=:610、num_classes 非法=:338（kErrTrainerGraph）、无 output_00 端口声明=:389、不是图输出=:394、验证集无有效样本可评估=:952（kErrTrainerSample）、IR 中没有 detect_head 节点=:384；码常量映射 :107-114（1019/1020/1021/1022/1023/1024/1025/1026）核对一致。头注释新文本 grep 无 ** 与反引号。未跑构建（只改注释与 md）。

## 未完成项
（无）

## 遗留风险
- 头注释不再逐条列触发条件，只有码值常量；读者需按注释指向打开手册 §13.7（换取的是不再漂移）
- 新登记的两条分支（1019 批次划分失败 / 1026 验证集无有效样本）没有对应用例：§13.8 取证表未覆盖，且本轮禁止改逻辑代码，故只能文档登记
- 本轮范围外发现另一处口径冲突未改：trainer.h 原 39-42 行「nb=1 要求 memcmp 为 0」与手册 §13.3 F5 的实测结论（nb=1 不做位级门，实测 472/3758 元素差 1~2 ULP）矛盾

## 下一步建议
建议后续轮：①把 trainer.h 的 nb=1 位级口径改为与 §13.3 F5 一致（或明确标注已否证）；②为 1019「批次划分失败」显式登记为防御性不可达分支或补一条构造用例；③如需 1026 新分支取证，可在 test_v3_trainer 里加「val 样本全失败」用例（需改测试代码，本轮禁止）。
