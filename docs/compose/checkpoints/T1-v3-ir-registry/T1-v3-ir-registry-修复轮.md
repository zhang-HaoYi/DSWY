# T1-v3-ir-registry-修复轮

生成时间：2026-11-14T01:59:11.031Z

## 本轮目标
修复质量轮唯一问题：registry.md 2 条 TOC 死锚

## 变更文件
- docs/开发手册/ai/neural_network/v3/registry.md — 标题去掉（registry.h）/（…140 起）后缀使 TOC slug 命中，:140 锚点迁到引用行保留

## 关键决策
（无）

## 验证方式与结果
t1_v3_logs/qc_anchor_check.ps1 复跑输出（存于 t1_v3_logs/fix1_anchor_check.out）：SCALE=78 OK=78 MISMATCH=0 NOTFOUND=0 / VERDICT=PASS

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
派 T1 修复审查轮（只读复核）
