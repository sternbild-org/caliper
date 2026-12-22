#include "platform/producer.h"

namespace caliper::detail {
bool resolve_producer(ProducerApi&, std::string* err_out) {
    if (err_out) *err_out = "The GPU producer runtime is only supported on Apple Metal.";
    return false;
}
}
