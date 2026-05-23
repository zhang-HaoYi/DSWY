#pragma once
#define NOMINMAX
#include <opencv2/opencv.hpp>
#include <vector>
#include <filesystem>
#include <memory>
#include <algorithm>
#include <cmath>
#include <limits>

#include "../../message/print.h"
#include "../../CV_frame/cv_frame.h"
#include "classes.h"
#include"model_warehouse.h"

// ONNX Runtime
#include <onnxruntime_cxx_api.h>

// CUDA支持配置
// 如果要启用CUDA支持，请在编译时定义 YOLOV8_ENABLE_CUDA 宏
// 并且确保链接了ONNX Runtime的CUDA提供者库 (onnxruntime_providers_cuda.lib)
// #define YOLOV8_ENABLE_CUDA
// 调试由MES::log_enable控制。

namespace CV {
	namespace yolo {

		struct Detection {
			cv::Rect box;          // 检测框 (x, y, width, height)
			cv::Point2f center;    // 中心点 (x, y) —— 你特别需要的！
			float confidence;      // 置信度
			int class_id;          // 类别 ID
			std::string label;     // 类别名称（可选，避免重复查表）

			// 构造函数（方便创建）
			Detection(const cv::Rect& b, float conf, int id, const std::string& name)
				: box(b), confidence(conf), class_id(id), label(name) {
				center = cv::Point2f(b.x + b.width / 2.0f, b.y + b.height / 2.0f);
			}
		};

		class yolov8 {
		public:
			yolov8() : env_(ORT_LOGGING_LEVEL_WARNING, "YOLOv8") {
				// 初始化内存信息
				memory_info_ = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
			}

			~yolov8() {
				print(MES::_inf, "<CV_yolov_yolov8> 析构");
			}
			// 从文件中加载模型（名称，从模型库中）
			void load_model(uid::UID model_name, bool use_gpu = false) {
				// TODO: 从模型库加载
				load_model(modelwarehouse.get_model(model_name), use_gpu);
			}

			// 从文件中加载模型（路径）
			void load_model(std::filesystem::path model_path, bool use_gpu = false) {
				// 注意：此实现要求ONNX模型按以下参数导出：
				//   format="onnx", imgsz=640, batch=1, dynamic=False,
				//   opset>=12, simplify=False, nms=False
				// 以确保与OpenCV DNN版本逻辑一致
				if (!std::filesystem::exists(model_path)) {
					print(MES::_err,"<CV_yolov_yolov8> 模型不存在。");
				}

				// 会话选项
				Ort::SessionOptions session_options;
				session_options.SetIntraOpNumThreads(1);
				session_options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);

				// GPU 支持
				if (use_gpu) {
				#ifdef YOLOV8_ENABLE_CUDA
					try {
						// 尝试添加 CUDA 执行提供者
						Ort::ThrowOnError(OrtSessionOptionsAppendExecutionProvider_CUDA(session_options, 0));
						print(MES::_inf, "<CV_yolov_yolov8> 使用 CUDA 进行推理");
					}
					catch (const Ort::Exception& e) {
						print(MES::_war, "<CV_yolov_yolov8> CUDA 不可用，将使用 CPU: " + std::string(e.what()));
					}
				#else
					print(MES::_war, "<CV_yolov_yolov8> CUDA 支持未启用，将使用 CPU 进行推理");
				#endif
				} else {
					print(MES::_inf, "<CV_yolov_yolov8> 使用 CPU 进行推理");
				}

				try {
					session_ = Ort::Session(env_, model_path.wstring().c_str(), session_options);
				}
				catch (const Ort::Exception& e) {
					print(MES::_err, "<CV_yolov_yolov8> 加载模型失败: " + std::string(e.what()));
					return;
				}

				// 获取输入输出信息
				Ort::AllocatorWithDefaultOptions allocator;
				auto input_name = session_.GetInputNameAllocated(0, allocator);
				auto output_name = session_.GetOutputNameAllocated(0, allocator);
				input_name_ = std::string(input_name.get());
				output_name_ = std::string(output_name.get());
				// 注意：AllocatedString会自动管理内存，不需要手动释放

				// 获取输入形状（假设是静态形状，符合dynamic=False导出参数）
				Ort::TypeInfo input_type_info = session_.GetInputTypeInfo(0);
				auto input_tensor_info = input_type_info.GetTensorTypeAndShapeInfo();
				input_shape_ = input_tensor_info.GetShape();
				// 确保输入形状是 [1, 3, 640, 640]（符合batch=1, imgsz=640导出参数）
				if (input_shape_.size() != 4 || input_shape_[0] != 1 || input_shape_[1] != 3 || 
					input_shape_[2] != INPUT_SIZE || input_shape_[3] != INPUT_SIZE) {
					std::string shape_str = "[" + std::to_string(input_shape_[0]) + "," +
						std::to_string(input_shape_[1]) + "," +
						std::to_string(input_shape_[2]) + "," +
						std::to_string(input_shape_[3]) + "]";
					print(MES::_war, "<CV_yolov_yolov8> 模型输入形状" + shape_str + "不是预期的 [1,3,640,640]，可能影响推理");
				}

				print(MES::_inf, "<CV_yolov_yolov8> 加载模型成功");

				// 获取父目录，加载类别标签
				std::filesystem::path father_path = model_path.parent_path();
				if (!classess.load(father_path)) {
					print(MES::_err, "<CV_yolov_yolov8> 标签读取失败");
				}
			}



			// 推理
			std::vector<Detection> detect(cv::Mat img, bool show = false) {
				if (img.empty()) {
					print(MES::_err, "<CV_yolov_yolov8> 推理失败，图像为空");
					return std::vector<Detection>();
				}
				
				// 检查模型是否已加载
				if (!session_) {
					print(MES::_err, "<CV_yolov_yolov8> 模型未加载，请先调用 load_model");
					return std::vector<Detection>();
				}
				// 预处理：使用letterbox保持宽高比，填充灰色(114,114,114)
				// 计算缩放比例和填充（允许放大到640×640，与YOLOv8训练时保持一致）
				float scale_ratio = std::min(static_cast<float>(INPUT_SIZE) / img.cols, 
											static_cast<float>(INPUT_SIZE) / img.rows);
				// 允许放大（scale_up=true），YOLOv8训练时通常将图像调整到640×640
				// 不再限制scale_ratio ≤ 1.0f
				int new_unpad_width = static_cast<int>(std::round(img.cols * scale_ratio));
				int new_unpad_height = static_cast<int>(std::round(img.rows * scale_ratio));
				
				// 计算填充（居中对齐）
				float dw = (INPUT_SIZE - new_unpad_width)/2.0f;
				float dh = (INPUT_SIZE - new_unpad_height)/2.0f;
				
				// 缩放图像（保持宽高比）
				cv::Mat resized_img;
				cv::resize(img, resized_img, cv::Size(new_unpad_width, new_unpad_height), 
						   0, 0, cv::INTER_LINEAR);
				
				// 添加填充（使用 round(dh - 0.1) 和 round(dh + 0.1) 确保总填充等于 2*dh，按照 ultralytics 的 LetterBox 实现）
				cv::Mat padded_img;
				cv::Scalar pad_color(114, 114, 114);  // YOLOv8标准填充色
				int top = static_cast<int>(std::round(dh - 0.1f));
				int bottom = static_cast<int>(std::round(dh + 0.1f));
				int left = static_cast<int>(std::round(dw - 0.1f));
				int right = static_cast<int>(std::round(dw + 0.1f));
				cv::copyMakeBorder(resized_img, padded_img, top, bottom, left, right, 
								   cv::BORDER_CONSTANT, pad_color);
				
				// 调试：打印预处理信息
				print(MES::_log, "<CV_yolov_yolov8> 预处理: 原始尺寸=" + std::to_string(img.cols) + "x" + std::to_string(img.rows) +
					" 缩放比例=" + std::to_string(scale_ratio) + 
					" 缩放后=" + std::to_string(new_unpad_width) + "x" + std::to_string(new_unpad_height) +
					" 填充=(左/右:" + std::to_string(dw) + " 上/下:" + std::to_string(dh) + ")");
				
				// 创建blob：使用letterbox处理后的图像
				cv::Mat blob;
				blob=cv::dnn::blobFromImage(
					padded_img,       // letterbox处理后的图像
					1.0 / 255.0,      // 缩放因子（255 → 1）
					cv::Size(),       // 不指定尺寸，使用图像原始尺寸(640x640)
					cv::Scalar(),     // 不减均值
					true,             // swapRB: BGR → RGB
					false,            // 不裁剪（已经是640x640）
					CV_32F            // 输出数据类型为 float
				);
				// 检查blob类型和连续性
				if (blob.type() != CV_32F) {
					print(MES::_err, "<CV_yolov_yolov8> blob类型不是CV_32F，转换失败");
					return std::vector<Detection>();
				}
				if (!blob.isContinuous()) {
					blob = blob.clone();
				}
				
				// 获取blob数据指针和大小
				float* blob_data = blob.ptr<float>();
				size_t blob_size = blob.total(); // 1*3*640*640 = 1228800
				size_t expected_size = 1 * 3 * INPUT_SIZE * INPUT_SIZE;
				if (blob_size != expected_size) {
					print(MES::_err, "<CV_yolov_yolov8> blob大小不匹配: " + std::to_string(blob_size) + " != " + std::to_string(expected_size));
					return std::vector<Detection>();
				}
				
				// 检查blob数据范围（调试用）
				float blob_min = std::numeric_limits<float>::max();
				float blob_max = std::numeric_limits<float>::lowest();
				float blob_sum = 0.0f;
				
				if (MES::log_enable) {
					//调试 只采样一部分数据，避免性能问题
					const int SAMPLE_COUNT = 1000;
					int step = static_cast<int>(blob_size) / SAMPLE_COUNT;
					if (step < 1) step = 1;
					for (size_t i = 0; i < blob_size; i += step) {
						float val = blob_data[i];
						if (val < blob_min) blob_min = val;
						if (val > blob_max) blob_max = val;
						blob_sum += val;
					}
					float blob_avg = blob_sum / (blob_size / step);
					print(MES::_log, "<CV_yolov_yolov8> Blob数据范围: 最小值=" + std::to_string(blob_min) +
						  " 最大值=" + std::to_string(blob_max) + " 平均值=" + std::to_string(blob_avg) +
						  " (采样" + std::to_string(SAMPLE_COUNT) + "个元素)");
				}
				// 检查内存信息是否有效
				if (!memory_info_) {
					print(MES::_err, "<CV_yolov_yolov8> 内存信息无效");
					return std::vector<Detection>();
				}
				
				// 创建输入张量
				std::vector<int64_t> input_shape = { 1, 3, INPUT_SIZE, INPUT_SIZE };
				Ort::Value input_tensor = Ort::Value::CreateTensor<float>(
					memory_info_, blob_data, blob_size,
					input_shape.data(), input_shape.size()
				);
				// 运行推理
				std::vector<const char*> input_names = { input_name_.c_str() };
				std::vector<const char*> output_names = { output_name_.c_str() };
				auto output_tensors = session_.Run(Ort::RunOptions{ nullptr },
					input_names.data(), &input_tensor, 1,
					output_names.data(), 1);

				// 获取输出张量
				Ort::Value& output_tensor = output_tensors.front();
				float* output_data = output_tensor.GetTensorMutableData<float>();

				// 计算输出张量统计信息
				size_t total_elements = 1 * 84 * 8400;  // 预期形状
				if (total_elements > 0) {
					float min_val = output_data[0];
					float max_val = output_data[0];
					double sum = 0.0;
					if (MES::log_enable) {
						//调试 采样一部分数据计算统计（避免处理全部数据）
						size_t sample_step = 10;  // 每10个元素采样一个
						size_t sample_count = 0;
						for (size_t idx = 0; idx < total_elements; idx += sample_step) {
							float val = output_data[idx];
							if (val < min_val) min_val = val;
							if (val > max_val) max_val = val;
							sum += val;
							sample_count++;
						}
						float avg_val = static_cast<float>(sum / sample_count);

						print(MES::_log, "<CV_yolov_yolov8> 输出数据统计: 最小值=" + std::to_string(min_val) +
							  " 最大值=" + std::to_string(max_val) + " 平均值=" + std::to_string(avg_val) +
							  " (采样" + std::to_string(sample_count) + "个元素)");
					}
				}

				// 调试：打印前几个预测框的原始数据并检查值范围
				// 注意：YOLOv8使用通道优先布局，这个旧的调试输出使用框优先索引，仅供参考
				print(MES::_log, "<CV_yolov_yolov8> 调试：检查模型输出数据（旧索引方式，仅供参考）");

				// 获取输出形状（预期为 [1, 84, 8400]）
				auto output_shape = output_tensor.GetTensorTypeAndShapeInfo().GetShape();
				const int batch_size = static_cast<int>(output_shape[0]);          // 应为 1
				const int num_features = static_cast<int>(output_shape[1]);        // 应为 84 (4个坐标 + 80个类别)
				const int num_boxes = static_cast<int>(output_shape[2]);           // 应为 8400
				const int num_classes = num_features - 4;        // 80
				
				// 调试：打印输出形状信息
				print(MES::_log, "<CV_yolov_yolov8> 输出形状: [" + std::to_string(batch_size) + 
					"," + std::to_string(num_features) + "," + std::to_string(num_boxes) + 
					"] 总元素数: " + std::to_string(batch_size * num_features * num_boxes));
				print(MES::_log, "<CV_yolov_yolov8> 预期形状: [1,84,8400] 总元素数: 705600");
				if (MES::log_enable) {
					//调试 验证形状
					if (batch_size != 1 || num_features != 84 || num_boxes != 8400) {
						print(MES::_war, "<CV_yolov_yolov8> 输出形状不是预期的 [1,84,8400]，实际为 [" +
							  std::to_string(batch_size) + "," + std::to_string(num_features) + "," + std::to_string(num_boxes) + "]");
						// 继续处理，但可能影响结果准确性
					}
				}
				// 存储候选检测结果
				std::vector<cv::Rect> boxes;
				std::vector<float> confidences;
				std::vector<int> class_ids;

				// 使用预处理阶段计算的letterbox参数（已在前面计算：scale_ratio, new_unpad_width, new_unpad_height, dw, dh）
				
				// 调试：打印letterbox参数
				print(MES::_log, "<CV_yolov_yolov8> Letterbox参数: 缩放比例=" + std::to_string(scale_ratio) +
					" 无填充尺寸=" + std::to_string(new_unpad_width) + "x" + std::to_string(new_unpad_height) +
					" 填充=(左/右:" + std::to_string(dw) + " 上/下:" + std::to_string(dh) + ")");

				// 调试：分析前几个锚点的特征值分布，帮助诊断输出格式
				// 注意：YOLOv8输出张量形状为[1,84,8400]，数据布局是通道优先：
				// 前8400个元素是cx值，接着8400个cy值，然后是w、h值，最后是80个类别的分数
				print(MES::_log, "<CV_yolov_yolov8> === 开始详细特征分析 ===");
				int analyze_anchors = std::min(3, num_boxes);
				for (int i = 0; i < analyze_anchors; ++i) {
					// 使用正确的通道优先索引
					// 坐标部分：通道0-3，每个通道有8400个值
					float cx_raw = output_data[i];                     // 通道0
					float cy_raw = output_data[i + num_boxes];         // 通道1
					float width_raw = output_data[i + num_boxes * 2];  // 通道2
					float height_raw = output_data[i + num_boxes * 3]; // 通道3
					
					// 分析坐标部分
					float coord_min = std::min({cx_raw, cy_raw, width_raw, height_raw});
					float coord_max = std::max({cx_raw, cy_raw, width_raw, height_raw});
					float coord_avg = (cx_raw + cy_raw + width_raw + height_raw) / 4.0f;
					
					// 分析类别分数部分：通道4-83
					float class_min = output_data[i + num_boxes * 4];
					float class_max = class_min;
					double class_sum = class_min;
					
					for (int c = 1; c < num_classes; ++c) {
						float val = output_data[i + num_boxes * (4 + c)];
						if (val < class_min) class_min = val;
						if (val > class_max) class_max = val;
						class_sum += val;
					}
					float class_avg = static_cast<float>(class_sum / num_classes);
					
					print(MES::_log, "<CV_yolov_yolov8> 锚点 " + std::to_string(i) + " 特征分析:");
					print(MES::_log, "<CV_yolov_yolov8>   坐标值: cx=" + std::to_string(cx_raw) +
						" cy=" + std::to_string(cy_raw) + " w=" + std::to_string(width_raw) + 
						" h=" + std::to_string(height_raw));
					print(MES::_log, "<CV_yolov_yolov8>   坐标统计: 最小值=" + std::to_string(coord_min) +
						" 最大值=" + std::to_string(coord_max) + " 平均值=" + std::to_string(coord_avg));
					print(MES::_log, "<CV_yolov_yolov8>   类别统计: 最小值=" + std::to_string(class_min) +
						" 最大值=" + std::to_string(class_max) + " 平均值=" + std::to_string(class_avg));
					if (MES::log_enable) {
						//调试 打印前10个类别分数的原始值
						std::string class_str;
						for (int c = 0; c < std::min(10, num_classes); ++c) {
							class_str += " " + std::to_string(output_data[i + num_boxes * (4 + c)]);
						}
						print(MES::_log, "<CV_yolov_yolov8>   前10个类别原始值:" + class_str);
					}
				}
				print(MES::_log, "<CV_yolov_yolov8> === 结束特征分析 ===");

				// 解析每个预测框（锚点）
				for (int i = 0; i < num_boxes; ++i) {
					// 使用正确的通道优先索引获取坐标值
					// 注意：YOLOv8 ONNX 输出的坐标值已经是像素值（相对于 640x640 画布）
					float cx = output_data[i];                     // 通道0: cx（中心点x，像素值）
					float cy = output_data[i + num_boxes];         // 通道1: cy（中心点y，像素值）
					float width = output_data[i + num_boxes * 2];  // 通道2: width（宽，像素值）
					float height = output_data[i + num_boxes * 3]; // 通道3: height（高，像素值）
					if (MES::log_enable) {
						// 调试：打印前几个框的原始值
						if (i < 3) {
							print(MES::_log, "<CV_yolov_yolov8> 锚点 " + std::to_string(i) +
								  " 原始值: cx=" + std::to_string(cx) +
								  " cy=" + std::to_string(cy) +
								  " w=" + std::to_string(width) +
								  " h=" + std::to_string(height));
						}
					}
					// 按照 ultralytics 官方实现进行坐标转换：
					// 1. 先减去填充偏移
					int pad_left = static_cast<int>(std::round(dw - 0.1f));
					int pad_top = static_cast<int>(std::round(dh - 0.1f));
					float cx_unpad = cx - static_cast<float>(pad_left);
					float cy_unpad = cy - static_cast<float>(pad_top);
					
					// 2. 除以缩放比例得到原始图像坐标
					float cx_img = cx_unpad / scale_ratio;
					float cy_img = cy_unpad / scale_ratio;
					float width_img = width / scale_ratio;
					float height_img = height / scale_ratio;
					
					// 3. 转换为中心点坐标到左上角坐标
					float x = cx_img - width_img / 2.0f;
					float y = cy_img - height_img / 2.0f;
					float w = width_img;
					float h = height_img;
					if (MES::log_enable) {
						// 调试：打印转换后的坐标
						if (i < 3) {
							print(MES::_log, "<CV_yolov_yolov8> 转换后坐标: x=" + std::to_string(x) +
								  " y=" + std::to_string(y) + " w=" + std::to_string(w) +
								  " h=" + std::to_string(h));
						}
					}
					// 4. 裁剪到图像边界
					float x_clipped = std::max(x, 0.0f);
					float y_clipped = std::max(y, 0.0f);
					float x2_clipped = std::min(x + w, static_cast<float>(img.cols));
					float y2_clipped = std::min(y + h, static_cast<float>(img.rows));
					
					// 5. 检查框是否有效
					if (x2_clipped <= x_clipped || y2_clipped <= y_clipped) {
						// 框完全在图像外，跳过
						continue;
					}
					
					// 6. 更新框坐标和尺寸
					x = x_clipped;
					y = y_clipped;
					w = x2_clipped - x_clipped;
					h = y2_clipped - y_clipped;
					
					// 确保最小尺寸
					if (w < 1.0f) w = 1.0f;
					if (h < 1.0f) h = 1.0f;
					if (MES::log_enable) {
						// 调试：打印处理后的值
						if (i < 3) {
							print(MES::_log, "<CV_yolov_yolov8> 处理后（原图坐标）: x=" + std::to_string(x) +
								  " y=" + std::to_string(y) + " w=" + std::to_string(w) + " h=" + std::to_string(h));
						}
					}
					// 处理类别分数：YOLOv8 ONNX 导出的类别分数已经是 sigmoid 后的概率值，不需要再次 sigmoid
					int class_id = -1;
					float max_score = 0.0f;
					if (MES::log_enable) {
						// 调试：打印前几个类别分数的原始值
						if (i < 3) {
							std::string scores_str;
							int num_to_show = (std::min)(5, num_classes);
							for (int c = 0; c < num_to_show; ++c) {
								float raw_score = output_data[i + num_boxes * (4 + c)];
								scores_str += " " + std::to_string(raw_score);
							}
							print(MES::_inf, "<CV_yolov_yolov8> 锚点 " + std::to_string(i) +
								  " 前" + std::to_string(num_to_show) + "个类别分数:" + scores_str);
						}
					}
					for (int c = 0; c < num_classes; ++c) {
						float score = output_data[i + num_boxes * (4 + c)];  // 直接使用，不需要 sigmoid
						
						// 调试：检查类别分数
						if (i < 3 && c < 5) {
							print(MES::_log, "<CV_yolov_yolov8> 类别" + std::to_string(c) + 
								": 分数=" + std::to_string(score));
						}
						
						if (score > max_score) {
							max_score = score;
							class_id = c;
						}
					}
					if (MES::log_enable) {
						// 调试：打印最大分数和类别
						if (i < 3 && class_id != -1) {
							print(MES::_log, "<CV_yolov_yolov8> 锚点 " + std::to_string(i) +
								  " 最大分数类别ID: " + std::to_string(class_id) +
								  " 分数: " + std::to_string(max_score) +
								  " 类别: " + classess.get(class_id));
						}
					}
					// 应用置信度阈值
					if (max_score >= CONF_THRESH) {
						// 将坐标缩放回原始图像尺寸
						cv::Rect rect(static_cast<int>(x),
									  static_cast<int>(y),
									  static_cast<int>(w),
									  static_cast<int>(h));
						// 确保框在图像范围内
						rect = rect & cv::Rect(0, 0, img.cols, img.rows);

						boxes.push_back(rect);
						confidences.push_back(max_score);
						class_ids.push_back(class_id);
					}
				}
				if (MES::log_enable) {
					// 调试：显示所有候选检测框
					if (!boxes.empty()) {
						print(MES::_log, "<CV_yolov_yolov8> NMS前候选框数量: " + std::to_string(boxes.size()));
						// 打印前10个候选框信息
						int num_to_print = (std::min)(10, static_cast<int>(boxes.size()));
						for (int j = 0; j < num_to_print; ++j) {
							const cv::Rect& box = boxes[j];
							float conf = confidences[j];
							int cid = class_ids[j];
							std::string label = classess.get(cid);
							print(MES::_log, "<CV_yolov_yolov8>   候选框 " + std::to_string(j) +
								  ": 类别=" + label + "(" + std::to_string(cid) +
								  ") 置信度=" + std::to_string(conf) +
								  " 位置=[" + std::to_string(box.x) + "," + std::to_string(box.y) +
								  "," + std::to_string(box.width) + "," + std::to_string(box.height) + "]");
						}
					}
				}
				// 应用非极大值抑制 (NMS)
				std::vector<int> indices;
				cv::dnn::NMSBoxes(boxes, confidences, CONF_THRESH, NMS_THRESH, indices);
				if (MES::log_enable) {
					// 调试：显示NMS选择的框
					print(MES::_log, "<CV_yolov_yolov8> NMS后选择框数量: " + std::to_string(indices.size()));
					for (size_t j = 0; j < indices.size(); ++j) {
						int idx = indices[j];
						const cv::Rect& box = boxes[idx];
						float conf = confidences[idx];
						int cid = class_ids[idx];
						std::string label = classess.get(cid);
						print(MES::_inf, "<CV_yolov_yolov8>   NMS选择框 " + std::to_string(j) +
							  " (原始索引 " + std::to_string(idx) + "): 类别=" + label + "(" + std::to_string(cid) +
							  ") 置信度=" + std::to_string(conf) +
							  " 位置=[" + std::to_string(box.x) + "," + std::to_string(box.y) +
							  "," + std::to_string(box.width) + "," + std::to_string(box.height) + "]");
					}
				}
				// 构建 Detection 结果
				std::vector<Detection> detections;
				detections.reserve(indices.size());

				for (int idx : indices) {
					cv::Rect box = boxes[idx];
					float confidence = confidences[idx];
					int class_id = class_ids[idx];
					std::string label = classess.get(class_id);
					if (label.empty()) {
						label = "class_" + std::to_string(class_id);
					}

					detections.emplace_back(box, confidence, class_id, label);
				}

				if (show) {
					// 画框
					cv::Mat display_img = img.clone();
					for (const auto& det : detections) {
						// 绘制矩形
						cv::rectangle(display_img, det.box, cv::Scalar(0, 255, 0), 2);
						// 构建标签文本
						std::string label_text = det.label + " " + std::to_string(static_cast<int>(det.confidence * 100)) + "%";
						// 获取文本尺寸
						int baseline = 0;
						cv::Size text_size = cv::getTextSize(label_text, cv::FONT_HERSHEY_SIMPLEX, 0.5, 1, &baseline);
						// 绘制标签背景
						cv::rectangle(display_img,
							cv::Point(det.box.x, det.box.y - text_size.height - baseline),
							cv::Point(det.box.x + text_size.width, det.box.y),
							cv::Scalar(0, 255, 0), cv::FILLED);
						// 绘制标签文本
						cv::putText(display_img, label_text,
							cv::Point(det.box.x, det.box.y - baseline),
							cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 0, 0), 1);
						// 绘制中心点
						cv::circle(display_img, cv::Point(det.box.x + det.box.width / 2, det.box.y + det.box.height / 2), 3, cv::Scalar(0, 0, 255), -1);
						// 绘制中心点坐标
						cv::putText(display_img, std::to_string(det.center.x) + " " + std::to_string(det.center.y), cv::Point(det.box.x + det.box.width / 2, det.box.y + det.box.height / 2), cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 0, 255), 1);
					}
					cv::imshow("Result", display_img);
					cv::waitKey(1);
				}

				// 返回结构化结果
				return detections;
			}

		private:
			// Sigmoid 激活函数，将逻辑回归值转换为概率 [0, 1]
			static inline float sigmoid(float x) {
				return 1.0f / (1.0f + std::exp(-x));
			}

			// 应用 sigmoid 到数组
			static inline void apply_sigmoid(float* data, int size) {
				for (int i = 0; i < size; ++i) {
					data[i] = sigmoid(data[i]);
				}
			}

			// Letterbox预处理：保持宽高比，填充灰色(114,114,114)，居中对齐
			static inline cv::Mat letterbox(const cv::Mat& img, cv::Size new_shape = cv::Size(640, 640), 
										   cv::Scalar color = cv::Scalar(114, 114, 114), 
										   bool auto_ = true, bool scale_up = true, int stride = 32) {
				// 获取原始形状
				int height = img.rows;
				int width = img.cols;
				
				// 计算缩放比例
				float r = std::min(static_cast<float>(new_shape.height) / height, 
								  static_cast<float>(new_shape.width) / width);
				if (!scale_up) {
					r = std::min(r, 1.0f);
				}
				
				// 计算新尺寸（未填充）
				int new_unpad_width = static_cast<int>(std::round(width * r));
				int new_unpad_height = static_cast<int>(std::round(height * r));
				
				// 计算填充
				int dw = new_shape.width - new_unpad_width;
				int dh = new_shape.height - new_unpad_height;
				if (auto_) {
					dw %= stride;
					dh %= stride;
				}
				
				dw /= 2;
				dh /= 2;
				
				// 缩放图像
				cv::Mat resized_img;
				if (new_unpad_width != width || new_unpad_height != height) {
					cv::resize(img, resized_img, cv::Size(new_unpad_width, new_unpad_height), 
							   0, 0, cv::INTER_LINEAR);
				} else {
					resized_img = img.clone();
				}
				
				// 计算填充（四边）
				int top = static_cast<int>(std::round(dh - 0.1));
				int bottom = static_cast<int>(std::round(dh + 0.1));
				int left = static_cast<int>(std::round(dw - 0.1));
				int right = static_cast<int>(std::round(dw + 0.1));
				
				// 添加填充
				cv::Mat padded_img;
				cv::copyMakeBorder(resized_img, padded_img, top, bottom, left, right, 
								   cv::BORDER_CONSTANT, color);
				
				return padded_img;
			}

			Ort::Env env_;                              // ONNX Runtime 环境
			Ort::Session session_{ nullptr };           // 模型会话
			Ort::MemoryInfo memory_info_{ nullptr };    // 内存信息
			std::string input_name_;                    // 输入节点名称
			std::string output_name_;                   // 输出节点名称
			std::vector<int64_t> input_shape_;          // 输入形状

			CV::yolo::classes classess;                 // 类别管理器

			const float CONF_THRESH = 0.25f;            // 置信度阈值，恢复正常值
			const float NMS_THRESH = 0.45f;            // NMS重叠阈值，恢复正常值
			const int INPUT_SIZE = 640;                 // YOLOv8 默认输入尺寸
		};
	}
}