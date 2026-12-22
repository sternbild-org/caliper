#pragma once
#include <string>

[[noreturn]] void wait_for_termination();
int child_process_mode(const std::string& mode, int argc, char** argv);
