#include "../attach_rule.hpp"
#include <iostream>
bool mnist::open_local() {
    std::cerr << "error: --mode attach (local shared memory) is supported on macOS and Linux\n";
    return false;
}
