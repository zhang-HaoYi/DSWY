#pragma once
//如果没有定义STB_IMAGE_IMPLEMENTATION
#if !defined(STB_IMAGE_IMPLEMENTATION)
#define STB_IMAGE_STATIC
#endif

#include<stb_image.h>
#include<vector>
#include<filesystem>

//#include<message/message.h>
#include"../../message/print.hpp"
#include"../../id/uid.hpp"
namespace stb{
	// 图片基本数据
	struct image_data {
		// 图片数据
		int width, height, channels;
		unsigned char* data=nullptr;
		

		// 标识
		uid::UID id;// 图片的唯一标识符
		int bind=0;// 绑定的次数
	};

	// 图片管理器
	class Image_Manager {  
	public:
		static Image_Manager& get_instance() {
			static Image_Manager instance;
			return instance;
		}

		~Image_Manager() {
			for (auto& img : images) {
				if (img->data) {
					stbi_image_free(img->data);
				}
				delete img;
			}
			images.clear();

			print(MES::_inf, "<STB_Image_Manager> 图片管理器销毁。");
		}

		image_data* create_image(std::filesystem::path path) {
			// 检查路径是否存在
			fm::file file(path);
			if (!file.is_true) {
				print(MES::_err, "<STB_Image_Manager> 图片路径不存在。");
				return nullptr;
			}

			image_data* img = nullptr;

			// 生成唯一标识符
			uid::UID id = "STB_Image_" + file.name();

			img = bind_image(id.get_uuid());

			if (img) {
				return img;
			}
			
			img = new image_data();
			
			// 加载图片
			stbi_load(path.string().c_str(), &img->width, &img->height, &img->channels, 4);

			// 检查错误
			if (!img->data) {
				const char* error = stbi_failure_reason();
				print(MES::_err, "<STB_Image_Manager> 图片加载失败" + std::string(error));
				delete img;
				return nullptr;
			}



			// 绑定次数
			img->bind = 1;

			// 绑定id
			img->id = id;

			// 加入管理器
			images.push_back(img);

			return img;
		}

		// 绑定图片（name）
		image_data* bind_image(std::string name) {
			for (auto& img : images) {
				if (img->id == name) {
					img->bind++;
					print(MES::_inf, "<STB_Image_Manager> 图片"+ name + "绑定成功。");
					return img;
				}
			}

			print(MES::_err, "<STB_Image_Manager> 图片"+ name + "未找到。");

			return nullptr;
		}

		// 绑定图片（image_data*)
		image_data* bind_image(image_data* img) {
			for (auto& img_ : images) {
				if (img_ == img) {
					img_->bind++;
					print(MES::_inf, "<STB_Image_Manager> 图片" + img->id.get_uuid() + "绑定成功。");
					return img_;
				}
			}

			print(MES::_err, "<STB_Image_Manager> 图片未找到");

			return nullptr;
		}

		// 解绑图片(image_data*）
		void unbind_image(image_data* img) {
			for (auto& img_ : images) {
				if (img_ == img) {
					img_->bind--;
					print(MES::_inf, "<STB_Image_Manager> 图片" + img->id.get_uuid() + "解绑成功,绑定次数" + std::to_string(img_->bind));
					if (img_->bind == 0) {
						images.erase(std::remove(images.begin(), images.end(), img_), images.end());
					}
					return;
				}
			}

			print(MES::_err, "<STB_Image_Manager> 图片未找到");

			return;
		}


	private:
		Image_Manager() {}
		Image_Manager(const Image_Manager&) = delete;
		std::vector<image_data*> images;
	};


	// 图片类
	struct Image {
		image_data* data = nullptr;
		Image() {}
		Image(const Image& other) {
			Image_Manager::get_instance().bind_image(other.data);
			data = other.data;
			return;
		}
		Image(std::filesystem::path path) {
			data=Image_Manager::get_instance().create_image(path);
		}
		~Image() {
			if (data) {
				Image_Manager::get_instance().unbind_image(data);
			}
		}

		// 赋值操作符重载
		void operator=(const Image& other) {
			if (data) Image_Manager::get_instance().unbind_image(data);

			data = nullptr;
			Image_Manager::get_instance().bind_image(other.data);
			data = other.data;
			return;
		}
	};


	// 全局函数
	void vertical_flip() {
		stbi_set_flip_vertically_on_load(true);
	}
}
