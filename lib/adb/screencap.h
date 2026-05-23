#pragma once

#include"../communication/process_pipe_unified.h"
#include"../communication/shell.h"
#include"../message/print.h"
#include"adb_device.h"

#include<opencv2/opencv.hpp>
#include<mutex>
#include<thread>
#include<windows.h>
#include<vector>

namespace adb {

	// 屏幕截取（不留盘）
	class ScreenCap : public AdbDevice {
	public:
		ScreenCap(const std::string& adb_path = "adb.exe", int timeout = 10000) 
			: AdbDevice(adb_path), timeout(timeout) {

			print(MES::_inf, "<ADB_ScreenCap> 初始化");
		}

		~ScreenCap() {
			// 停止线程
			{
				std::lock_guard<std::mutex> lock(mtx_run);
				if (!running) {
					print(MES::_war, "<ADB_ScreenCap> 未启动，无需释放资源");
					return;
				}
				running = false;
			}
			if (capture_thread.joinable()) {
				capture_thread.join();
			}

			adb_pipe.stop();
			print(MES::_inf, "<ADB_ScreenCap> 释放资源");
		}

		void start() {
			if (fps == 0) {
				print(MES::_err, "<ADB_ScreenCap> 请设置帧率");
				return;
			}

			if (get_device() == "") {
				print(MES::_err, "<ADB_ScreenCap> 请指定设备名称");
				return;
			}

			// 发送循环截图脚本
			std::string cmd = "while true; do screencap; done";
			adb_pipe.init(get_adb_path(), { "-s", get_device(), "exec-out", cmd });

			if (!adb_pipe.start()) {
				print(MES::_err, "<ADB_ScreenCap> 启动ADB进程失败");
				return;
			}

			// 启动线程
			running = true;
			capture_thread = std::thread(&ScreenCap::capture, this);

			print(MES::_inf, "<ADB_ScreenCap> 开始截图");
		}

		// 设置帧率
		void set_fps(int fps_value) {
			fps = fps_value;
			print(MES::_inf, "<ADB_ScreenCap> 设置帧率为：" + std::to_string(fps));
		}

		void get_screen_img(cv::Mat& img) {
			// 等待图像缓存
			std::lock_guard<std::mutex> lock(mtx_img);
			if (!screen_img.empty()) {
				img = screen_img.clone();
			}
		}

	private:
		int timeout;                        // 超时时间
		int fps = 0;                        // 帧率
		cv::Mat screen_img;                 // 屏幕图像
		int h, w, ch;                       // 图像尺寸通道数
		std::mutex mtx_img;                 // 图像互斥锁
		communication::ProcessPipeUnified adb_pipe; // adb命令管道（使用统一版本）
		std::thread capture_thread;         // 截图线程
		bool running = false;                // 运行状态
		std::mutex mtx_run;                 // 运行状态互斥锁
		std::vector<char> frame_buffer;     // 累积原始数据
		std::atomic<int64_t> last_frame_time{ 0 }; // 上次成功解析帧的时间（毫秒）
		const int64_t max_frame_gap_ms = 5000;     // 超过5秒无帧视为卡死
		bool frame_processed = false;

		// 截图线程
		void capture() {
			print(MES::_inf, "<ADB_ScreenCap> 开始截图线程");
			const float fps_time = 1.0f / fps;
			std::string output;                    //ADB输出

			last_frame_time = std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now().time_since_epoch()
			).count();

			while (true) {
				auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
					std::chrono::steady_clock::now().time_since_epoch()
				).count();

				// 检查 ADB 进程是否还活着
				if (!adb_pipe.isProcessAlive()) {
					print(MES::_err, "<ADB_ScreenCap> ADB 子进程已退出，尝试重启...");
					restart();
					std::this_thread::sleep_for(std::chrono::milliseconds(1000));
					continue;
				}

				// 检查是否长时间无有效帧
				if (now - last_frame_time > max_frame_gap_ms) {
					print(MES::_war, "<ADB_ScreenCap> 超过 " + std::to_string(max_frame_gap_ms / 1000) + " 秒无新帧，重启投屏...");
					restart();
					std::this_thread::sleep_for(std::chrono::milliseconds(1000));
					continue;
				}

				{
					std::lock_guard<std::mutex> lock(mtx_run);
					if (!running) break;
				}

				// 1. 从管道读取数据（尽可能多）
				output = adb_pipe.readOutput(timeout);
				if (output.empty()) {
					std::this_thread::sleep_for(std::chrono::milliseconds(10));
					continue;
				}

				// 2. 追加到缓冲区
				frame_buffer.insert(frame_buffer.end(), output.begin(), output.end());
				
				// 3. 尝试解析完整帧
				frame_processed = false;
				const size_t max_search = 65536; // 最多向前搜索 64KB

				while (frame_buffer.size() >= 12) {
					// 检查当前位置是否为合法 header
					if (is_valid_header(frame_buffer.data(), frame_buffer.size())) {
						uint32_t frame_w = *reinterpret_cast<uint32_t*>(frame_buffer.data());
						uint32_t frame_h = *reinterpret_cast<uint32_t*>(frame_buffer.data() + 4);
						size_t pixel_size = (size_t)frame_w * frame_h * 4;
						size_t total_frame_size = 12 + pixel_size;

						if (frame_buffer.size() >= total_frame_size) {
							// 成功提取一帧
							std::string pixels(frame_buffer.begin() + 12, frame_buffer.begin() + total_frame_size);
							{
								std::lock_guard<std::mutex> lock(mtx_img);
								this->w = frame_w;
								this->h = frame_h;
								cv::Mat rgba(frame_h, frame_w, CV_8UC4, (void*)pixels.data());
								cv::cvtColor(rgba, screen_img, cv::COLOR_RGBA2BGR);
							}
							last_frame_time = std::chrono::duration_cast<std::chrono::milliseconds>(
								std::chrono::steady_clock::now().time_since_epoch()
							).count();
							frame_buffer.erase(frame_buffer.begin(), frame_buffer.begin() + total_frame_size);
							frame_processed = true;
						}
						else {
							// 数据不完整，等待更多数据
							break;
						}
					}
					else {
						// 当前位置不是合法 header，尝试同步
						bool found_sync = false;
						size_t search_limit = std::min(frame_buffer.size(), max_search);
						for (size_t i = 1; i < search_limit; ++i) {
							if (is_valid_header(frame_buffer.data() + i, frame_buffer.size() - i)) {
								print(MES::_inf, "<ADB_ScreenCap> 帧同步恢复，跳过 " + std::to_string(i) + " 字节");
								frame_buffer.erase(frame_buffer.begin(), frame_buffer.begin() + i);
								found_sync = true;
								break;
							}
						}
						if (!found_sync) {
							print(MES::_err, "<ADB_ScreenCap> 无法同步帧，清空缓冲区");
							frame_buffer.clear();
							break;
						}
						// 找到同步点后，继续循环解析当前帧
					}
				}

				// 4. 控制帧率（仅在成功处理帧后 sleep）
				if (frame_processed) {
					std::this_thread::sleep_for(std::chrono::milliseconds((int)(fps_time * 1000)));
				}
			}
			print(MES::_inf, "<ADB_ScreenCap> 截图线程结束");
		}

		// 检查是否为有效帧头
		bool is_valid_header(const char* data, size_t len) {
			if (len < 12) return false;
			uint32_t header_w = *reinterpret_cast<const uint32_t*>(data);
			uint32_t header_h = *reinterpret_cast<const uint32_t*>(data + 4);
			return (header_w > 0 && header_w <= 10000 && header_h > 0 && header_h <= 10000);
		}

		// 重启
		void restart() {
			print(MES::_inf, "<ADB_ScreenCap> 开始重启...");

			// 停止当前 ADB 进程
			adb_pipe.stop();

			// 清空缓冲区和图像
			{
				std::lock_guard<std::mutex> lock(mtx_img);
				screen_img.release();
			}
			frame_buffer.clear();

			// 重新初始化 ADB 管道
			std::string cmd = "while true; do screencap; done";
			adb_pipe.init(get_adb_path(), { "-s", get_device(), "exec-out", cmd });
			if (!adb_pipe.start()) {
				print(MES::_err, "<ADB_ScreenCap> 重启失败：ADB 启动失败");
				// 不退出线程，继续循环尝试
				std::lock_guard<std::mutex> lock(mtx_run);
				running = false;
				return;
			}

			// 重置最后帧时间
			last_frame_time = std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now().time_since_epoch()
			).count();

			print(MES::_inf, "<ADB_ScreenCap> 重启完成");
		}
	};

}

/*

		void capture() {

			print(MES::_inf, "<ADB_ScreenCap> 开始截图线程");

			// 时间戳
			float fps_time = 1 / FPS;
			float start_time, end_time, interval_time;

			std::vector<unsigned char> png_data;// PNG数据
			std::vector<unsigned char> candidate;// 原始数据

			std::string err;

			while (true) {
				// 获取开始时间
				start_time = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::high_resolution_clock::now().time_since_epoch()).count();

				// 检查运行状态
				{
					std::lock_guard<std::mutex> lock(mtx_run);
					if (!running) {
						break;
					}
				}
				// 获取adb输出
				out = adb_pipe.readOutput(timeout);
				err = adb_pipe.readError(timeout);

				if (!out.empty()) {
					buffer.insert(buffer.end(), out.begin(), out.end());
				}
				//print(MES::_log, "<ADB_ScreenCap> ADB 输出: " + out);
				if (!err.empty()) {
					// 打印错误信息（用于调试）
					print(MES::_err, "<ADB_ScreenCap> ADB 错误: " + err);
					// 可选择：将错误信息也加入 buffer？一般不需要
				}

				// 查找 PNG 头
				auto it = std::search(buffer.begin(), buffer.end(), PNG_HEADER, PNG_HEADER + 8);

				if (it != buffer.end()) {
					size_t pos = std::distance(buffer.begin(), it);

					candidate.clear();
					candidate.resize(std::distance(it, buffer.end())); // 调整 candidate 的大小
					std::copy(it, buffer.end(), candidate.begin()); // 将数据从 it 到 buffer.end() 复制到 candidate 中

					fixlines(png_data, candidate);

					// 若不完整保留数据
					if (!png_data.empty()) {
						// 成功提取一帧
						buffer.erase(buffer.begin(), buffer.begin() + pos + (it - buffer.begin() + png_data.size()));

						{
							std::lock_guard<std::mutex> lock(mtx_img);
							decodePNGToMat(png_data);


						}
					}
				}
				print(MES::_log, "<ADB_ScreenCap> 完成一次截图循环");

				// 获取结束时间
				end_time = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::high_resolution_clock::now().time_since_epoch()).count();

				// 计算间隔时间
				interval_time = (end_time - start_time) / 1000.0f;

				// 睡眠
				if (interval_time < fps_time) {
					std::this_thread::sleep_for(std::chrono::milliseconds((int)((fps_time - interval_time) * 1000)));
				}

			}
			print(MES::_inf, "<ADB_ScreenCap> 截图线程结束");
		}


		// 判断是否未完整的png图像
		bool isCompletePNG(const std::vector<unsigned char>& data) {
			if (data.size() < 20) return false;
			if (data.size() >= 12) {
				return std::memcmp(data.data() + data.size() - 12, IEND_CHUNK, 12) == 0;
			}
			return false;
		}

		// 修复输出
		void fixlines(std::vector<unsigned char>& fixed, const std::vector<unsigned char>& data) {
			fixed.clear();

			// 查找第一个 PNG 头（防前面有垃圾）
			auto header_pos = std::search(data.begin(), data.end(), PNG_HEADER, PNG_HEADER + 8);
			if (header_pos == data.end()) {
				return; // 无有效PNG头
			}

			size_t start = std::distance(data.begin(), header_pos);

			// 从PNG头开始复制，直到 IEND 结束（含CRC）
			bool found_iend = false;
			size_t i = start;
			while (i < data.size()) {
				fixed.push_back(data[i]);

				// 检查是否到达 IEND 块结尾
				if (fixed.size() >= 12) {
					if (std::memcmp(fixed.data() + fixed.size() - 12, IEND_CHUNK, 12) == 0) {
						found_iend = true;
						break;
					}
				}
				i++;
			}

			// 如果没找到完整 IEND，清空（避免不完整帧）
			if (!found_iend) {
				fixed.clear();
			}
		}

		// 解析png图像
		void decodePNGToMat(const std::vector<unsigned char>& png_data) {

			unsigned char* pixels = stbi_load_from_memory(
				png_data.data(), (int)png_data.size(),
				&w, &h, &ch, 4
			);
			print(MES::_log, "<ADB_ScreenCap> 输入数据大小: " + std::to_string(png_data.size()));
			if (!pixels) {
				print(MES::_err, "<ADB_ScreenCap> PNG 解码失败！");
				return;
			}

			// 1. 包装 RGBA（零成本）
			cv::Mat rgba(h, w, CV_8UC4, pixels);

			// 2. 转为 BGR（这是你最终需要的格式）
			cv::Mat bgr;
			cv::cvtColor(rgba, bgr, cv::COLOR_RGBA2BGR);

			// 3. 安全赋值（OpenCV 自动管理内存）
			screen_img = bgr; // 始终是 BGR，3通道，类型稳定


			stbi_image_free(pixels);
		}

				// png表示
		const unsigned char PNG_HEADER[8] = { 0x89,0x50,0x4E,0x47,0x0D,0x0A,0x1A,0x0A };

		const unsigned char IEND_CHUNK[12] = {
		0x00, 0x00, 0x00, 0x00,  // 长度 = 0
		0x49, 0x45, 0x4E, 0x44,  // "IEND"
		0xAE, 0x42, 0x60, 0x82   // CRC32 of "IEND" (固定值)
		};

		std::vector<unsigned char> buffer;  // 图像缓存
*/