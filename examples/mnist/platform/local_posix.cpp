#include "../attach_rule.hpp"
bool mnist::open_local() {
    caliper::LocalOptions options;
    options.script = "mnist_train";
    caliper::open_local(options);
    return true;
}
