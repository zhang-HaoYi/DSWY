#include <cstdio>
#include "message/print.hpp"
int main() {
    fprintf(stderr, "before print\n"); fflush(stderr);
    print(MES::_inf, "hello print test");
    fprintf(stderr, "after print\n"); fflush(stderr);
    return 0;
}
