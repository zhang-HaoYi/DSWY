#pragma once


#include <iostream>
#include <vector>
#include<string>
#include<filesystem>

#include"../../message/print.hpp"
#include"../../id/uid.hpp"
#include"../../filesystem/file_manager.h"


namespace CV {
	namespace yolo {
		struct dataset_data {
			uid::UID id;  // 唯一标识
			fm::file path;  // 数据集路径
		};

		// 数据集管理器
		class dataset_manager {
		public:
			// 获取数据集管理器实例
			static dataset_manager& get_instance() {
				static dataset_manager instance;
				return instance;
			}
			// 初始化
			void init() {
				//查找文件目录是否存在
				fm::file path("yolo_warehouse\\dataset");
				if (!path.is_true) {
					// 创建目录
					if (std::filesystem::create_directories(path.path)) {
						print(MES::_inf, "<CV_yolo_dataset> 创建模型仓库目录成功！");
					} else {
						print(MES::_err, "<CV_yolo_dataset> 创建模型仓库目录失败！");
						return;
					}
					fm::file path_("yolo_warehouse\\dataset");
					path = path_;
				}
				// 加载数据
				fm::list_files(path.children, path.path);

				for (auto& file : path.children) {
					if (!file.is_file) {
						dataset_data data;
						data.id = file.name();
						data.path = file.path;
						datasets.push_back(data);
					}
				}

				print(MES::_inf, "<CV_yolo_dataset> 数据集管理器初始化成功！加载"+std::to_string(datasets.size())+"个数据集！");
			}
			// 获取数据集目录
			std::string get_path(std::string name) {
				uid::UID id = name;
				for (auto& data : datasets) {
					if(data.id==id) return data.path.path.string();
				}

				print(MES::_err, "<CV_yolo_dataset> 未找到数据集！");
				return "";
			}

			// 获取数据库名称
			std::vector<std::string> get_dataset() {
				std::vector<std::string> dataset;
				for (auto& data : datasets) {
					std::string name = data.id.get_uuid();
					dataset.push_back(name);
				}
				return dataset;
			}
			void get_dataset_list() {
				for (auto& data : datasets) {
					print(MES::_inf, "<CV_yolo_dataset> 数据集名称："+data.id.get_uuid());
				}
			}
		private:
			dataset_manager(){}

			// 保存数据集
			std::vector<dataset_data> datasets;
		};

		// 全局便捷函数
		auto& dataset=dataset_manager::get_instance();
	}
}