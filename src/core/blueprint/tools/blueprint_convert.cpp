// Converts the blueprint files of the repository from format 4 to format 5 in place, with their
// comments (format_4_text.h):
//
//   caliper-blueprint-convert [--check] FILE...
//
// A file ending in .json is a JSON blueprint, and any other file is a TOML blueprint. A file in
// another format than 4 stays as it is. With --check, no file changes, and the tool lists the
// files that would change. The exit status is 1 when a file fails its conversion, or with
// --check when a file would change.
#include "core/blueprint/tools/format_4_text.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace {

bool read_file(const std::string& path, std::string& text) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool write_file(const std::string& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    return static_cast<bool>(out);
}

bool ends_with(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

}  // namespace

int main(int argc, char** argv) {
    bool check = false;
    int status = 0;
    int files = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string path = argv[i];
        if (path == "--check") {
            check = true;
            continue;
        }
        ++files;
        std::string text;
        if (!read_file(path, text)) {
            std::cerr << path << ": the file does not open.\n";
            status = 1;
            continue;
        }
        const auto result = caliper_builder::blueprint::convert_text_from_format_4(text, ends_with(path, ".json"));
        for (const std::string& problem : result.problems) std::cerr << path << ": " << problem << "\n";
        if (!result.problems.empty()) {
            status = 1;
        } else if (result.changed && check) {
            std::cout << path << ": format 4\n";
            status = 1;
        } else if (result.changed) {
            if (!write_file(path, result.text)) {
                std::cerr << path << ": the file does not write.\n";
                status = 1;
            } else {
                std::cout << path << ": converted\n";
            }
        }
    }
    if (files == 0) {
        std::cerr << "usage: caliper-blueprint-convert [--check] FILE...\n";
        return 2;
    }
    return status;
}
