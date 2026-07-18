#pragma once
#include <opencv2/opencv.hpp>
#include<vector>
#include <execution>
#include <algorithm>

#include"../message/print.hpp"
namespace CV {
	// 前向声明
	inline cv::Vec3f get_pixel(const cv::Mat& smoothed, int y, int x);
	inline float color_distance(const cv::Vec3f& c1, const cv::Vec3f& c2);

	// 相关结构体

	// 边界
	struct edge {
		int a, b;// 像素索引
		float weight; // 权重
		edge(int a, int b, float weight) : a(a), b(b), weight(weight) {}

		// 重载运算符
		bool operator < (const edge& e) const {
			return weight < e.weight;
		}
	};

	struct Vec3bCompare {
		bool operator()(const cv::Vec3b& a, const cv::Vec3b& b) const {
			if (a[0] != b[0]) return a[0] < b[0];
			if (a[1] != b[1]) return a[1] < b[1];
			return a[2] < b[2];
		}
	};

	// 并查集（Union-Find）类
	struct universe {
		std::vector<int> parent;
		std::vector<int> size;
		std::vector<float> threshold;  // Int(C) + k / |C|
		int num_sets;

		universe() {}

		universe(int n, float k) {
			init(n, k);
		}

		void init(int& n, float& k) {
			parent.resize(n);
			size.resize(n);
			threshold.resize(n);
			num_sets = n;
			for (int i = 0; i < n; ++i) {
				parent[i] = i;
				size[i] = 1;
				threshold[i] = k;  // 初始 Int=0, 所以 0 + k/1 = k
			}
		}

		int find(int x) {
			int root = x;
			while (parent[root] != root)
				root = parent[root];
			// 路径压缩（可选，加速）
			while (parent[x] != root) {
				int next = parent[x];
				parent[x] = root;
				x = next;
			}
			return root;
		}

		void join(int a, int b, float edge_w, float k) {
			if (a == b) return;
			if (size[a] < size[b]) std::swap(a, b);
			parent[b] = a;
			size[a] += size[b];
			// 新区域的 Int(C) = edge_w（因为边按升序处理）
			threshold[a] = edge_w + k / static_cast<float>(size[a]);
			num_sets--;
		}
	};

	/*图像分割算法
		img 原始图像
		sigma 高斯模糊参数
		k   超参数
		k = 100 精细
		k = 300 中等
		k = 500 粗略
		min_size 最小区域大小
		return_labels_color 是否返回颜色标签图
	*/ 
	cv::Mat felzenszwalb_segmentation(cv::Mat& img,
		float sigma = 0.8f,
		float k = 125.0f,
		int min_size = 200,
		bool return_labels_color = false){
		// 数据准备

		cv::Mat image;
		std::vector<edge> edges;  // 边界
		universe u;  // 并查集

		int height = 0;  // 图像高度
		int width = 0;  // 图像宽度
		int N = 0;  // 图像像素个数

		k = k * k;

		// 输入检查

		if (img.empty()|| img.channels() != 3) {
			print(MES::_err, "<CV_felzenszwalb_segmentation> 输入图像为空,或通道不为3");
			return cv::Mat();
		}
		if (img.type() == CV_8UC3) {
			img.convertTo(image, CV_32F); // 转为 float [0,255]
		}
		else if (img.type() == CV_32FC3) {
			image = img.clone();
		}
		else {
			print(MES::_err, "<CV_felzenszwalb_segmentation> 输入图像格式不正确！");
			return cv::Mat();
		}

		// 获取图像数据
		height = image.rows;
		width = image.cols;
		N = height * width;

		// 高斯模糊（预处理）
		GaussianBlur(image, image, cv::Size(0, 0), sigma, sigma); // 自动计算核大小

		// 构建边界
		edges.reserve(N * 2);

		// 遍历所有像素
		for (int y = 0; y < height; ++y) {
			for (int x = 0; x < width; ++x) {
				int idx = y * width + x;

				// 右邻居
				if (x + 1 < width) {
					float w = color_distance(get_pixel(image, y, x), get_pixel(image, y, x + 1));
					edges.emplace_back(idx, idx + 1, w);
				}

				// 下邻居
				if (y + 1 < height) {
					float w = color_distance(get_pixel(image, y, x), get_pixel(image, y + 1, x));
					edges.emplace_back(idx, idx + width, w);
				}
			}
		}

		// 按权重升序排序
		sort(std::execution::par_unseq, edges.begin(), edges.end());

		u.init(N, k);  // 初始化并查集

		// 贪心合并
		int a, b, c;

		for (const auto& e : edges) {
			a = u.find(e.a);
			b = u.find(e.b);
			if (a != b) {
				if (u.threshold[a] < u.threshold[b]) {
					c = u.threshold[a];
				}
				else {
					c = u.threshold[b];
				}
				if (e.weight <= c) {
					u.join(a, b, e.weight, k);
				}
			}
		}

		//后处理：移除过小区域（强制合并到邻居）
		for (const auto& e : edges) {
			a = u.find(e.a);
			b = u.find(e.b);
			if (a != b && (u.size[a] < min_size || u.size[b] < min_size)) {
				u.join(a, b, e.weight, k);
			}
		}

		// 构建 label 图（将根节点映射为连续 ID）

		// 辅助数组：root_id -> continuous_label
		// 初始化为 -1，表示“未分配”
		std::vector<int> root_to_label(N, -1);

		// 下一个可用的连续标签
		int label_count = 0;

		cv::Mat labels(height, width, CV_32S);

		for (int i = 0; i < N; ++i) {
			int root = u.find(i);
			// 如果这个根还没分配标签
			if (root_to_label[root] == -1) {
				// 准备下一个标签
				root_to_label[root] = label_count++;
			}

			// 计算二维坐标 (y, x)
			int y = i / width;
			int x = i % width;

			// 写入标签图
			labels.at<int>(y, x) = root_to_label[root];
		}

		if (return_labels_color) {
			cv::Mat colored(height, width, CV_8UC3);
			cv::RNG rng(12345); // 固定种子，保证每次颜色一致

			for (int seg_id = 0; seg_id < label_count; ++seg_id) {
				// 生成随机颜色 (B, G, R)
				cv::Scalar color(
					rng.uniform(0, 256), // Blue
					rng.uniform(0, 256), // Green
					rng.uniform(0, 256)  // Red
				);

				// 找到所有属于 seg_id 的像素，涂成 color
				colored.setTo(color, labels == seg_id);
			}

			return colored;
		}

		return labels;
	}

	// 辅助函数
	
	void get_mats_from_labels(std::vector<cv::Mat>& mats, const cv::Mat& image, const cv::Mat& labels) {
		if (labels.empty() || image.empty() || labels.size() != image.size()) {
			// 请确保此处使用实际的错误处理机制替换 'print' 函数
			print(MES::_err, "<get_mats_from_labels> 输入图像或标签图为空，或尺寸不匹配！");
			return;
		}

		// 确保 labels 是 CV_32SC1 或 CV_8UC1 类型
		if (labels.type() != CV_32SC1 && labels.type() != CV_8UC1) {
			print(MES::_err, "<get_mats_from_labels> 标签图类型必须是 CV_32SC1 或 CV_8UC1");
			return;
		}

		// 获取所有唯一的标签 ID
		std::vector<int> unique_labels;
		cv::MatConstIterator_<int> it, end;
		for (it = labels.begin<int>(), end = labels.end<int>(); it != end; ++it) {
			int label = *it;
			if (std::find(unique_labels.begin(), unique_labels.end(), label) == unique_labels.end()) {
				unique_labels.push_back(label);
			}
		}

		mats.clear();
		for (int label : unique_labels) {
			// 创建当前 segment 的二值掩码
			cv::Mat mask = (labels == label);

			// 查找非零点（即该标签区域）
			std::vector<cv::Point> points;
			cv::findNonZero(mask, points);

			if (points.empty()) continue; // 跳过没有像素的标签

			// 计算最小包围矩形
			cv::Rect bbox = cv::boundingRect(points);

			// 从原图裁剪该区域
			cv::Mat cropped = image(bbox).clone(); // clone() 确保独立内存

			mats.push_back(cropped);
		}
	}

	// 从彩色图中提取图像
	void get_mats_from_colored(std::vector<cv::Mat>& mats, const cv::Mat& image, const cv::Mat& colored) {
		if (colored.empty() || image.empty() || colored.size() != image.size()) {
			print(MES::_err, "<get_mats_from_colored> 输入图像或彩色图为空，或尺寸不匹配！");
			return;
		}

		// 确保 colored 是 CV_8UC3
		cv::Mat colored_8u;
		if (colored.type() == CV_8UC3) {
			colored_8u = colored;
		}
		else {
			colored.convertTo(colored_8u, CV_8UC3);
		}

		// 收集所有唯一颜色
		std::set<cv::Vec3b, Vec3bCompare> unique_colors;
		for (int y = 0; y < colored_8u.rows; ++y) {
			const cv::Vec3b* row = colored_8u.ptr<cv::Vec3b>(y);
			for (int x = 0; x < colored_8u.cols; ++x) {
				unique_colors.insert(row[x]);
			}
		}

		mats.clear();
		mats.reserve(unique_colors.size());

		// 对每种颜色处理
		for (const cv::Vec3b& color : unique_colors) {
			// 构建掩码：逐通道比较
			std::vector<cv::Mat> channels;
			cv::split(colored_8u, channels);
			cv::Mat mask_b = (channels[0] == color[0]);
			cv::Mat mask_g = (channels[1] == color[1]);
			cv::Mat mask_r = (channels[2] == color[2]);
			cv::Mat mask = mask_b & mask_g & mask_r;

			// 查找非零点（即该颜色区域）
			std::vector<cv::Point> points;
			cv::findNonZero(mask, points);

			if (points.empty()) continue; // 安全检查

			// 计算最小包围矩形
			cv::Rect bbox = cv::boundingRect(points);

			// 从原图裁剪该区域
			cv::Mat cropped = image(bbox).clone(); // clone() 确保独立内存

			mats.push_back(cropped);
		}
	}

	// 获取像素值
	inline cv::Vec3f get_pixel(const cv::Mat& smoothed, int y, int x) {
		return smoothed.at<cv::Vec3f>(y, x);
	}

	// 计数颜色距离
	inline float color_distance(const cv::Vec3f& c1, const cv::Vec3f& c2) {
		float dr=c1[0]-c2[0];
		float dg=c1[1]-c2[1];
		float db=c1[2]-c2[2];

		return dr*dr+dg*dg+db*db;
	}

}