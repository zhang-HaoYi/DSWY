#include <debug/test/test_case.h>

namespace debug::test {

test_registry& test_registry::instance() {
    static test_registry s_instance;
    return s_instance;
}

void test_registry::register_test(const std::string& suite,
                                  const std::string& name,
                                  test_factory factory) {
    tests_.push_back(test_info{suite, name, factory});
}

} // namespace debug::test
