#pragma once
#include<thread>
#include<mutex>
#include<atomic>
#include<chrono>

#include<opencv2/opencv.hpp>
#include"../../message/print.hpp"

namespace CV {

	// 相机类 - 优化版本
	class camera {
	public:
		camera() {}
		camera(int device_id, int FPS = 30, bool show = false) {
			init(device_id, FPS, show);
		}

		~camera() {
			if (!is_init) {
				print(MES::_inf, "<CV_camera> 未初始化，不执行析构函数");
				return;
			}
			stop();

			delete cap;
			cap = nullptr;
		}

		void init(int device_id = 0, int FPS = 30, bool show = false) {
			if (is_init) {
				print(MES::_err, "<CV_camera> 已经初始化");
				return;
			}
			is_init = true;
			this->device_id = device_id;
			// 使用 steady_clock 计算帧间隔（毫秒）
			fps_interval = std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::duration<double>(1.0 / FPS)
			);
			is_show_ = show;

			cap = new cv::VideoCapture(device_id);
		}

		bool start() {
			if (!is_init) {
				print(MES::_err, "<CV_camera> 未初始化");
				return false;
			}
			if (is_run()) {
				print(MES::_war, "<CV_camera> 无需重复运行");
			}

			// 启动相机线程
			camera_thread_handle = std::thread(&camera::camera_thread, this);

			// 设置运行状态（原子操作，无需锁）
			running = true;

			return true;
		}

		void stop() {
			if (!is_run()) {
				print(MES::_inf, "<CV_camera> 未运行,不需要停止");
				return;
			}
			// 原子设置停止标志
			running = false;
			camera_thread_handle.join();

			return;
		}

		inline bool is_run() {
			// 原子读取，无需锁
			return running;
		}

		inline bool is_show() {
			// 原子读取，无需锁
			return is_show_;
		}

		void set_show(bool show = false) {
			// 原子写入，无需锁
			is_show_ = show;
		}

		// 优化：避免拷贝，将图像输出到参数中，返回是否成功
		bool get_image(cv::Mat& output) {
			std::lock_guard<std::mutex> lock(mtx_image);
			if (image.empty()) {
				return false;
			}
			// 使用引用赋值，比 clone() 更高效（共享数据）
			output = image;
			return true;
		}

	private:

		void camera_thread() {
			print(MES::_inf, "<CV_camera> 相机线程启动");

			using clock = std::chrono::steady_clock;
			auto last_frame_time = clock::now();

			while (true) {
				// 检查运行状态（原子读取）
				if (!running) {
					print(MES::_inf, "<CV_camera> 相机线程收到退出信息");
					break;
				}

				// 读取图像（锁保护）
				cv::Mat current_frame;
				{
					std::lock_guard<std::mutex> lock(mtx_image);
					if (!cap->read(current_frame) || current_frame.empty()) {
						print(MES::_err, "<CV_camera> 相机读取图像失败");
						continue;
					}
					// 交换图像，避免拷贝（swap 是 O(1)）
					std::swap(image, current_frame);
				}

				// 显示逻辑（在锁外执行，减少锁持有时间）
				if (is_show_) {
					// 注意：imshow 不是线程安全的，但这里只是读取 image 的引用
					// 由于 image 在锁内已交换，这里读取是安全的
					cv::imshow(window_name, image);
					if (cv::waitKey(1) == 27) {
						cv::destroyWindow(window_name);
						set_show();
					}
				}

				// 帧率控制（使用 steady_clock）
				auto now = clock::now();
				auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_frame_time);
				if (elapsed < fps_interval) {
					std::this_thread::sleep_for(fps_interval - elapsed);
				}
				last_frame_time = clock::now();
			}

			print(MES::_inf, "<CV_camera> 相机线程退出");
		}

		int device_id = 0; // 默认设备id
		std::string window_name; // 窗口名称（预计算）

		bool is_init = false;// 初始化状态
		std::chrono::milliseconds fps_interval; // 帧间隔时间

		std::thread camera_thread_handle;// 相机线程句柄

		std::atomic<bool> running{ false };// 运行状态（原子）
		std::atomic<bool> is_show_{ false };// 显示状态（原子）

		cv::Mat image; // 图像（双缓冲：锁内交换）
		std::mutex mtx_image;// 图像互斥锁

		cv::VideoCapture* cap;// 视频流指针
	};
}