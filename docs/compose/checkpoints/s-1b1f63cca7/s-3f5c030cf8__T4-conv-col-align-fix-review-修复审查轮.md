# T4-conv-col-align-fix-review-修复审查轮

生成时间：2026-11-22T05:34:31.235Z
> 会话：s-3f5c030cf8

## 本轮目标
只读复核修复轮对质量轮 5 条待修项的闭环：独立重建并复跑位级门/台账，核 ①tail≠0 形状是否真进并行块路径、②③文档注释、④3 字段收敛等价性、⑤记录更正，并核改动面与禁区。

## 变更文件
（无）

## 关键决策
（无）

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
建议：①（可选，轻）在 test_intra_op_parallel 把 conv2d 并行断言从 parallel_calls>0 收紧为 ==32（或在 conv2d 汇总行打印 3 个新形状的 blocks），使「三个 tail≠0 形状真的并行」成为常驻可复核；否则将来 gate 常量变动导致 25/81 退回单线程时会静默降覆盖（修复轮自述「parallel_calls 增量会说话」依赖人工比对，不成立）。②（轻，记录）更正修复轮检查点两处措辞：探针日志并未删除（old/t4_fix_logs/t4probe_raw.txt 217 行、old/t4_colblk_dbg.log 248 行仍在，源码侧零残留属实）；④等价证据的「三者 SHA 相同」不含真·收敛前日志 baseline_before_conv.json（其 SHA 与 probe_run1 不同，仅差 pooling parallel_calls 27↔23 这一非确定计数）。③剩余两项（inline_intraop 缺省值、executor.h:90-95 ULP 描述）由用户另立裁定，不在本专项。
