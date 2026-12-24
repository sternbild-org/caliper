#include "agent/mcp/platform/stdio.h"
#include <algorithm>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>

namespace caliper_builder::mcp {
void prepare_stdio() {
    // Stream framing counts bytes. Disable CRLF translation on both descriptors.
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
}

long write_some(int fd, const char* data, std::size_t size) {
    // The CRT returns a signed byte count. Keep each chunk within its range.
    return _write(fd, data, unsigned(std::min<std::size_t>(size, 1u << 30)));
}

long read_some(int fd, char* buffer, std::size_t size) {
    return _read(fd, buffer, unsigned(size));
}
}
