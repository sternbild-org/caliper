// Match the unsupported command server on Windows.
#include <cstdio>

int main() {
    std::fprintf(stderr, "caliper-builder-host runs on macOS and Linux only for now.\n");
    return 1;
}
