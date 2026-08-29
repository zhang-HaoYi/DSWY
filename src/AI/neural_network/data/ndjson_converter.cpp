// ndjson_converter.cpp - NDJSON 转换/缓存/下载逻辑编译单元
//
// 说明：
// 转换逻辑整体内联于头文件 ndjson_converter.h（自旧分支「原样复制」而来，
// 全部为静态/内联成员）。本文件仅负责包含该头，作为 AI 库中承载该逻辑的
// 编译单元，确保转换器（含 parser/json、network/api/http_client 依赖）在
// 链接 AI 静态库时被正确编入并解析符号。

#include "AI/neural_network/data/ndjson_converter.h"