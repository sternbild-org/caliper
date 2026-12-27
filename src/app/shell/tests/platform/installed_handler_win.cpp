#include "../installed_handler.h"

#include <csignal>

// The C runtime has no call that only reads, thus the function puts the handler back.
void (*installed_handler(int signal))(int) {
    const auto handler = std::signal(signal, SIG_IGN);
    std::signal(signal, handler);
    return handler;
}
