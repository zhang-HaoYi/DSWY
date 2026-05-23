#include <mylib/message/print.hpp>
#include <mylib/message/progress_bar.hpp>
#include <iostream>
#include <thread>
#include <chrono>

int main() {
    MES::get_console().set_console_utf8();
    
    print(MES::_inf, "Hello from mylib!");
    print(MES::_log, "This is a log message");
    print(MES::_war, "This is a warning");
    print(MES::_err, "This is an error");
    
    MES::ProgressBar bar("Processing", 100);
    for (int i = 0; i <= 100; i += 10) {
        bar.update(i);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    
    return 0;
}
