#include "embed_host.h"
#include <cstdio>
#include <io.h>

namespace caliper_test {
int save_stderr() { return _dup(_fileno(stderr)); }
void restore_stderr(int descriptor) {
    _dup2(descriptor, _fileno(stderr));
    _close(descriptor);
}
}
