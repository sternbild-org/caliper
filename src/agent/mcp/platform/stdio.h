#pragma once

#include <cstddef>

namespace caliper_builder::mcp {
void prepare_stdio();
long write_some(int fd, const char* data, std::size_t size);
long read_some(int fd, char* buffer, std::size_t size);
}
