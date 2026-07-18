#pragma once

// SDL2 库初始化
// 负责整个 SDL2 库的生命周期管理（SDL_Init 和 SDL_Quit）

#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <SDL2/SDL_ttf.h>
#include <stdexcept>
#include "../../message/print.hpp"

namespace sdl2 {

    // SDL2 库初始化类
    // 采用 RAII 设计，构造时初始化，析构时清理
    class sdl2_init {
    public:
        //SDL2初始化(默认视频与音频)
        sdl2_init(Uint32 flags = SDL_INIT_VIDEO| SDL_INIT_AUDIO) {
            print(MES::_inf, "<SDL2> SDL2 开始初始化");

            // 初始化 SDL2
            if (SDL_Init(flags) != 0) {
                print(MES::_err, "<SDL2> SDL2 初始化失败: " + std::string(SDL_GetError()));
                throw std::runtime_error("Failed to initialize SDL2: " + std::string(SDL_GetError()));
            }

            // 初始化 SDL_image
            int imgFlags = IMG_INIT_JPG | IMG_INIT_PNG;
            int imgInited = IMG_Init(imgFlags);
            if ((imgInited & imgFlags) != imgFlags) {
                print(MES::_war, "<SDL2> SDL_image 初始化不完整: " + std::string(IMG_GetError()));
            }

            // 初始化 SDL_ttf
            if (TTF_Init() != 0) {
                print(MES::_war, "<SDL2> SDL_ttf 初始化失败: " + std::string(TTF_GetError()));
            }

            print(MES::_inf, "<SDL2> SDL2 初始化成功");
        }

        ~sdl2_init() {
            TTF_Quit();
            IMG_Quit();
            SDL_Quit();
            print(MES::_inf, "<SDL2> SDL2 析构");
        }

        // 检查是否初始化成功
        bool is_initialized() const {
            return SDL_WasInit(0) != 0;
        }

        // 获取 SDL2 版本信息
        static void get_version(SDL_version* ver) {
            SDL_GetVersion(ver);
        }

        // 获取 SDL2 链接版本信息
        static void get_linked_version(SDL_version* ver) {
            SDL_VERSION(ver);
        }

        // 获取平台信息
        static const char* get_platform() {
            return SDL_GetPlatform();
        }

        // 延迟执行（毫秒）
        static void delay(Uint32 ms) {
            SDL_Delay(ms);
        }

        // 获取性能计数器
        static Uint64 get_performance_counter() {
            return SDL_GetPerformanceCounter();
        }

        // 获取性能频率
        static Uint64 get_performance_frequency() {
            return SDL_GetPerformanceFrequency();
        }
    };

} // namespace sdl2