#define WIN32_LEAN_AND_MEAN
#include <iostream>

#include "message/print.hpp"

int main() {
    print(MES::_inf, "<test_CV_frame> CV_frame 模块测试");
    print(MES::_inf, "<test_CV_frame> CV_frame 模块当前为 header-only 模式");
    print(MES::_inf, "<test_CV_frame> 依赖: OpenCV, ONNX Runtime, DirectX");
    print(MES::_inf, "<test_CV_frame> 包含: 图像处理, 相机, YOLO 目标检测");
    print(MES::_inf, "<test_CV_frame> 测试完成");
    return 0;
}
