#pragma once

// The handler function that a signal has now. The signal keeps its action. A
// call of std::signal cannot read it in a ThreadSanitizer build on macOS: it
// gives the function that the runtime puts before a handler of sigaction.
void (*installed_handler(int signal))(int);
