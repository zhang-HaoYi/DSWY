#include "CV/io/stb_image.h"
#include <opencv2/opencv.hpp>
#include <filesystem>
#include "debug/test.hpp"

DEBUG_TEST(io, load_nonexistent) {
    auto result = CV::io::load_image("nonexistent_image_12345.png");
    DEBUG_ASSERT_FALSE(result.ok());
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
