#pragma once

#include "../../core/ui_renderer.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <string>
#include <stdexcept>
#include <functional>

namespace ui {

    class sdl2_texture : public ui_texture {
    public:
        sdl2_texture(SDL_Renderer* renderer, int width, int height, texture_format format)
            : m_renderer(renderer)
            , m_width(width)
            , m_height(height)
            , m_format(format) {
            m_texture = create_sdl_texture(renderer, width, height, format);
            if (!m_texture) {
                throw ui_error("Failed to create SDL2 texture: " + std::string(SDL_GetError()));
            }
        }

        sdl2_texture(SDL_Renderer* renderer, SDL_Texture* texture, int width, int height)
            : m_renderer(renderer)
            , m_texture(texture)
            , m_width(width)
            , m_height(height)
            , m_format(texture_format::rgba8) {
            if (!m_texture) {
                throw ui_error("Cannot create sdl2_texture from null SDL_Texture");
            }
        }

        ~sdl2_texture() override {
            if (m_texture) {
                SDL_DestroyTexture(m_texture);
                m_texture = nullptr;
            }
            // P2-2: 析构时回调通知 device 递减计数器
            if (m_on_destroy) {
                m_on_destroy();
            }
        }

        // P2-2: 设置析构回调（由 device 在创建时注入）
        void set_destroy_callback(std::function<void()> cb) {
            m_on_destroy = std::move(cb);
        }

        int get_width() const override { return m_width; }
        int get_height() const override { return m_height; }
        texture_format get_format() const override { return m_format; }
        
        bool update_data(const void* data, int width, int height, texture_format format) override {
            if (!m_texture || !data) {
                return false;
            }

            if (width != m_width || height != m_height || format != m_format) {
                SDL_DestroyTexture(m_texture);
                m_texture = create_sdl_texture(m_renderer, width, height, format);
                if (!m_texture) {
                    return false;
                }
                m_width = width;
                m_height = height;
                m_format = format;
            }

            Uint32 sdl_format = to_sdl_format(format);
            int depth = 0;
            int pitch = width * 4;
            Uint32 rmask = 0, gmask = 0, bmask = 0, amask = 0;

            if (!SDL_PixelFormatEnumToMasks(sdl_format, &depth, &rmask, &gmask, &bmask, &amask)) {
                return false;
            }

            SDL_Surface* surface = SDL_CreateRGBSurfaceFrom(
                const_cast<void*>(data), width, height, depth, pitch,
                rmask, gmask, bmask, amask
            );

            if (!surface) {
                return false;
            }

            int result = SDL_UpdateTexture(m_texture, nullptr, surface->pixels, surface->pitch);
            SDL_FreeSurface(surface);

            return result == 0;
        }

        void* get_native_handle() const override { return m_texture; }

        SDL_Texture* get_sdl_texture() const { return m_texture; }
        bool is_valid() const { return m_texture != nullptr; }

        static SDL_Texture* create_sdl_texture(SDL_Renderer* renderer, int width, int height, texture_format format) {
            if (!renderer) {
                return nullptr;
            }

            Uint32 sdl_format = to_sdl_format(format);
            SDL_Texture* texture = SDL_CreateTexture(
                renderer,
                sdl_format,
                SDL_TEXTUREACCESS_STREAMING,
                width,
                height
            );

            if (texture) {
                SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
            }

            return texture;
        }

        static Uint32 to_sdl_format(texture_format format) {
            switch (format) {
                case texture_format::rgba8:
                    return SDL_PIXELFORMAT_RGBA32;
                case texture_format::rgb8:
                    return SDL_PIXELFORMAT_RGB24;
                case texture_format::rgba16f:
                case texture_format::rgba32f:
                case texture_format::r8:
                default:
                    return SDL_PIXELFORMAT_RGBA32;
            }
        }

    private:
        SDL_Renderer* m_renderer = nullptr;
        SDL_Texture* m_texture = nullptr;
        int m_width = 0;
        int m_height = 0;
        texture_format m_format = texture_format::rgba8;
        std::function<void()> m_on_destroy;  // P2-2: 析构回调
    };

}
