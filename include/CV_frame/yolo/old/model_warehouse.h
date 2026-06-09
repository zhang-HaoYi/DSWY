#pragma once

#include <iostream>
#include <vector>
#include<string>
#include<filesystem>

#include"../../message/print.hpp"
#include"../../id/uid.hpp"

namespace CV {
	namespace yolo {

		struct model_data {
			uid::UID id; // 模型类ID

			std::vector<std::filesystem::path> name; // 模型名称

			std::filesystem::path path; // 模型路径
		};

		// 模型仓库
		class model_warehouse {
		public:
			static model_warehouse& get_instance() {
				static model_warehouse instance;
				return instance;
			}

			~model_warehouse() {
				print(MES::_inf, "<CV_yolo_model_warehouse> 析构");
			}

			// 从本地读取模型
			void load() {
				models.clear();

				std::filesystem::path path = "yolo_warehouse\\model";

				// 检测是否存在
				if (!std::filesystem::exists(path)) {
					// 创建目录
					if (std::filesystem::create_directories(path)) {
						print(MES::_inf, "<CV_yolo_model_warehouse> 创建模型仓库目录成功！");
					} else {
						print(MES::_err, "<CV_yolo_model_warehouse> 创建模型仓库目录失败！");
						return;
					}
				}

				// 遍历目录
				for (const auto& entry : std::filesystem::directory_iterator(path)) {
					if (entry.is_directory()) {
						model_data data;

						data.id = entry.path().stem().string();
						data.path = entry.path();

						// 遍历子目录中的文件
						for (const auto& model_entry : std::filesystem::directory_iterator(entry.path())) {
							if (model_entry.is_regular_file()) {
								std::filesystem::path ext = model_entry.path().extension();
								if (ext == ".onnx" || ext == ".pt") {
									data.name.push_back(model_entry.path());
								}
							}
						}

						models.push_back(data);
					}
				}

				print(MES::_inf, "<CV_yolo_model_warehouse> 加载了" + std::to_string(models.size()) + "个模型！");
			}
			// 显示模型列表
			std::vector<uid::UID> get_model_list() {
				std::vector<uid::UID> list;
				for (auto& model : models) {
					list.push_back(model.id);
					print(MES::_inf, "<CV_yolo_model_warehouse> 模型ID：" + model.id.get_uuid());
				}
				return list;
			}

			// 获取模型
			const std::vector<model_data> get_warshouse() const {
				return models;
			}

			const std::filesystem::path get_model(uid::UID id)  {
				for (auto& model : models) {
					if (model.id == id) {
						for (auto& i : model.name){
							if (i.extension() == ".onnx") {
								return i;
							}
						}
					}
				}
				return std::filesystem::path();
			}
		private:
			model_warehouse() = default;

			std::vector<model_data> models; // 模型仓库
		};

		model_warehouse& modelwarehouse = model_warehouse::get_instance(); // 模型仓库实例化
	}
}
