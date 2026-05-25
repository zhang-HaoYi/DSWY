#pragma once
#include "yolo_types.h"
#include "../../message/print.hpp"
#include "../../file/path.hpp"

namespace CV {
    namespace yolo {

        inline void yolo_task_token::init(std::string env_name, std::filesystem::path model_path, int onnx_threads, bool use_cpu) {
            if (model_path.empty()) {
                print(MES::_err, "<CV_yolo> 模型路径为空，请指定模型路径！");
                return;
            }
                
            if (model_path.is_absolute()) {
                this->MODEL_PATH = model_path;
            } else {
                this->MODEL_PATH = file::get_executable_path().parent_path() / model_path;
            }
            if (!std::filesystem::exists(this->MODEL_PATH)) {
                print(MES::_err, "<CV_yolo> 模型路径"+ this->MODEL_PATH.string()+"不存在，请检查路径！");
                return;
            }

            env.emplace(OrtLoggingLevel::ORT_LOGGING_LEVEL_WARNING, env_name.c_str());
            session_options.SetIntraOpNumThreads(onnx_threads);
            session_options.SetInterOpNumThreads(onnx_threads);
            session_options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
            if (!use_cpu) {
#ifdef USE_CUDA
                try {
                    Ort::ThrowOnError(OrtSessionOptionsAppendExecutionProvider_CUDA(session_options, 0));
                    print(MES::_inf, "<CV_yolov_yolov8> 使用 CUDA 进行推理");
                } catch (const Ort::Exception& e) {
                    print(MES::_war, "<CV_yolo> 暂不支持给gpu，使用cpu运算。错误码：" + std::string(e.what()));
                }
#else
                print(MES::_war, "<CV_yolo> 暂不支持给gpu，使用cpu运算。");
#endif
            }

            try {
                print(MES::_log, "<CV_yolo> 加载模型：" + this->MODEL_PATH.string());
                session.emplace(*env, this->MODEL_PATH.c_str(), session_options);
            } catch (const Ort::Exception& e) {
                print(MES::_err, std::string("<CV_yolo> 模型加载失败: ") + e.what());
                return;
            }

            memory_info = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

            num_input_nodes = session->GetInputCount();
            for (size_t i = 0; i < num_input_nodes; ++i) {
                auto name = session->GetInputNameAllocated(i, allocator);
                input_node_names = std::string(name.get());
                auto type_info = session->GetInputTypeInfo(i);
                auto tensor_info = type_info.GetTensorTypeAndShapeInfo();
                auto dims = tensor_info.GetShape();
                input_node_dims.push_back(dims);
            }

            num_output_nodes = session->GetOutputCount();
            for (size_t i = 0; i < num_output_nodes; ++i) {
                auto name = session->GetOutputNameAllocated(i, allocator);
                output_node_names = std::string(name.get());
            }

            is_init = true;

            print(MES::_inf, "<CV_yolo> 初始化成功");
        }

    }
}
