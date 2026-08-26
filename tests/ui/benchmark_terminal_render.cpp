#include <benchmark/benchmark.h>
#include "UI/Terminal/canvas.h"
#include <random>

using namespace ui::terminal;

static void BM_CanvasRender(benchmark::State& state) {
    const int width = state.range(0);
    const int height = state.range(1);
    
    canvas c(width, height, terminal_color::from_rgb(0, 0, 0));
    
    std::mt19937 rng(42);
    std::uniform_int_distribution<int> dist_fg(0, 255);
    std::uniform_int_distribution<int> dist_char(32, 126);
    
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            c.set_cell(x, y, cell{
                static_cast<char32_t>(dist_char(rng)),
                terminal_color::from_rgb(
                    static_cast<uint8_t>(dist_fg(rng)),
                    static_cast<uint8_t>(dist_fg(rng)),
                    static_cast<uint8_t>(dist_fg(rng))),
                terminal_color::from_rgb(0, 0, 0)
            });
        }
    }
    
    for (auto _ : state) {
        c.render();
    }
    
    state.SetItemsProcessed(state.iterations() * width * height);
}

BENCHMARK(BM_CanvasRender)
    ->Args({80, 24})
    ->Args({120, 40})
    ->Args({200, 60});

static void BM_CanvasDiffRender(benchmark::State& state) {
    const int width = 120;
    const int height = 40;
    
    canvas c(width, height, terminal_color::from_rgb(0, 0, 0));
    c.render();
    
    std::mt19937 rng(123);
    std::uniform_int_distribution<int> dist_x(0, width - 1);
    std::uniform_int_distribution<int> dist_y(0, height - 1);
    
    for (auto _ : state) {
        for (int i = 0; i < (width * height) / 20; ++i) {
            c.set_cell(dist_x(rng), dist_y(rng), cell{
                U'X', terminal_color::from_rgb(255, 0, 0)
            });
        }
        c.render();
    }
}

BENCHMARK(BM_CanvasDiffRender);

BENCHMARK_MAIN();
