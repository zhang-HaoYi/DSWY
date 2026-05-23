#pragma once

// AI Network 模块统一入口

// 核心组件
#include "core/activate.h"
#include "core/loss.h"
#include "core/parallel.h"
#include "core/optimizer.h"

// GPU计算后端
#include "gpu/gpu_backend.h"
#include "gpu/compute_shaders.h"

// 网络层
#include "layers/layer.h"
#include "layers/conv_layer.h"
#include "layers/dense_layer.h"
#include "layers/norm_layer.h"

// 网络模型
#include "models/ann_network.h"

// 强化学习
#include "rl/q_learning.h"
