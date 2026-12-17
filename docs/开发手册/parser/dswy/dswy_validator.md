# dswy_validator 模块手册

> 模块文件：include/parser/dswy/dswy_validator.h（声明）+ src/parser/dswy/dswy_validator.cpp（实现）
> 职责：实现协议 §8 的 V1 至 V12 逐条可判定校验。
> 交叉链接：[README.md](README.md)；数据结构见 [dswy_data.md](dswy_data.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式](#2-引入方式)
3. [类型定义](#3-类型定义)
4. [规则清单](#4-规则清单)
5. [API 参考](#5-api-参考)
6. [行为详解](#6-行为详解)

## 1. 模块定位

| 范围 | 说明 |
|---|---|
| 负责 | 对已解析的 dataset 执行 V1 至 V12 校验，产出逐条违规报告 |
| 不负责 | JSON 解析、文件读写、自动修复 |

## 2. 引入方式

```cpp
#include <parser/dswy/dswy_validator.h>
```

## 3. 类型定义

| 类型 | 说明 |
|---|---|
| rule_id | V1 至 V12 的枚举编号 |
| validation_issue | 单条违规，含规则编号、是否提示级、描述文本 |
| validation_report | 违规集合，提供 has_error、has_warning、to_string |

## 4. 规则清单

| 编号 | 规则摘要 | 级别 |
|---|---|---|
| V1 | 顶层必有 info、categories、images、annotations | 强制 |
| V2 | DSWY 文件 protocol 正确且版本可识别；缺失走 legacy | 强制 |
| V3 | 各表 id 表内唯一 | 强制 |
| V4 | 各引用字段可解析 | 强制 |
| V5 | keypoints 长度为 3 的倍数且与类别槽位数一致 | 强制 |
| V6 | 非保护框所属关键点 v>0 恰为 1 | 强制 |
| V7 | 保护框内无 v>0 所属点 | 强制 |
| V8 | v 属于 0、1、2 且 v=0 坐标为零 | 强制 |
| V9 | 帧条目字段成对、帧号不越界、尺寸与文件名一致 | 强制 |
| V10 | 通识关键点表与类型表完备、挂载一致 | 强制 |
| V11 | polygon 顶点约束与 RLE size 一致 | 强制 |
| V12 | split 自由字符串；area 与分割面积 SHOULD 一致 | 提示 |

## 5. API 参考

### 5.1 validate

```cpp
validation_report validate(const dataset& data);
```

执行全部规则。

### 5.2 validate_rule

```cpp
validation_report validate_rule(const dataset& data, rule_id rule);
```

仅执行单条规则，便于逐条定位与测试。

### 5.3 is_supported_version

```cpp
bool is_supported_version(std::string_view version);
```

判断版本是否可识别，当前仅 1.0。

### 5.4 rule_name

```cpp
std::string rule_name(rule_id rule);
```

返回规则名，如 V1。

## 6. 行为详解

| 场景 | 行为 |
|---|---|
| legacy 数据集 | V2 跳过协议检查，按旧格式读；其余规则同样适用 |
| V12 违规 | 记入 is_warning 为 true 的 issue；has_error 不受影响，has_warning 为 true |
| 多表 id 重复 | V3 对 categories、videos、images、annotations、keypoint_types、generic_keypoints 分别检查 |
| 有效保护标记 | V6、V7 使用 effective_protect，框级 protect 覆盖类别级 protected |
| RLE size | V11 要求 size 等于所属图像的 height、width，与协议 §5.8 一致 |
