#pragma once
#include <string>

void wait_for_signal();
int child_process_mode(const std::string& mode, int argc, char** argv);
