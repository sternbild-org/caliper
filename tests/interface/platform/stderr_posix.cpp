#include "embed_host.h"
#include <cstdio>
#include <unistd.h>

namespace caliper_test {
int save_stderr() { return dup(fileno(stderr)); }
void restore_stderr(int descriptor) {
    dup2(descriptor, fileno(stderr));
    close(descriptor);
}
}
