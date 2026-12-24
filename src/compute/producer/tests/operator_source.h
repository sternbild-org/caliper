#pragma once
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
// The text of src/core/operators/wgsl/<op>.wgsl, found in a parent of the
// working directory; empty when it is not there.
inline std::string operator_wgsl(const char* op) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path dir = fs::current_path(ec);
    for (int up = 0; up < 8 && !dir.empty(); ++up) {
        const fs::path file = dir / "src" / "core" / "operators" / "wgsl" / (std::string(op) + ".wgsl");
        if (fs::exists(file, ec)) {
            std::ifstream in(file);
            std::stringstream ss;
            ss << in.rdbuf();
            return ss.str();
        }
        if (!dir.has_parent_path() || dir.parent_path() == dir) break;
        dir = dir.parent_path();
    }
    return {};
}
