# T8-2-a2-impl-bwd0-amend-实现轮

生成时间：2026-12-14T15:15:23.382Z
> 会话：s-06e35418ca

## 本轮目标
（未填写）

## 变更文件
（无）

## 关键决策
- 补充归因：v3 DX12 逐样本档 MYLIB_V3_TRAIN_GPU_BWD=0 实测 nan_grad_count=250820、loss=38.3531、bwd_gpu=0、bwd_cpu=27、down_bytes=10696884264、epoch_s=176.916（build/a2_qa/v3dx12_bwdoff_run.log）。BWD 开/关两档均 NaN 非 0 ⇒ 剩余 NaN 不在 GPU 反向核，而在 GPU 前向→CPU 反向缓存边界（嫌疑：concat 算子内部回退 4 节点 / upsample / pooling）。
- train.md §13.15.2/§13.15.5 已据实回填：DX12 数值门未过、四臂表 v1 两臂未跑、v3 DX12 批化臂按 V3TR1022 不出。

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- 硬截止 23:20 前未能补跑 v1cpu/v1dx12，四臂不齐；未能让 DX12 NaN 归零，T8 质量门第1条仍未过。

## 下一步建议
（未填写）
