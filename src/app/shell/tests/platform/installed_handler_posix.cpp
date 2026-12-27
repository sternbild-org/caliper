#include "../installed_handler.h"

#include <signal.h>

void (*installed_handler(int signal))(int) {
    struct sigaction action {};
    return sigaction(signal, nullptr, &action) == 0 ? action.sa_handler : SIG_ERR;
}
