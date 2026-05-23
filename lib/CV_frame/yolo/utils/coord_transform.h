#pragma once
#define NOMINMAX
#include <opencv2/opencv.hpp>
#include <algorithm>

namespace CV {
    namespace yolo {
        namespace utils {

            struct coord_transform_result {
                float x, y, width, height;
                bool valid;
            };

            inline coord_transform_result transform_letterbox_to_original(
                float cx, float cy, float w, float h,
                int pad_left, int pad_top, float scale,
                int orig_width, int orig_height) {

                coord_transform_result result;

                float cx_unpad = cx - static_cast<float>(pad_left);
                float cy_unpad = cy - static_cast<float>(pad_top);

                float cx_img = cx_unpad / scale;
                float cy_img = cy_unpad / scale;
                float width_img = w / scale;
                float height_img = h / scale;

                float x = cx_img - width_img / 2.0f;
                float y = cy_img - height_img / 2.0f;

                float x_clipped = std::max(x, 0.0f);
                float y_clipped = std::max(y, 0.0f);
                float x2_clipped = std::min(x + width_img, static_cast<float>(orig_width));
                float y2_clipped = std::min(y + height_img, static_cast<float>(orig_height));

                if (x2_clipped <= x_clipped || y2_clipped <= y_clipped) {
                    result.valid = false;
                    return result;
                }

                result.x = x_clipped;
                result.y = y_clipped;
                result.width = x2_clipped - x_clipped;
                result.height = y2_clipped - y_clipped;

                if (result.width < 1.0f) result.width = 1.0f;
                if (result.height < 1.0f) result.height = 1.0f;

                result.valid = true;
                return result;
            }

        }
    }
}
