// Write the native encoder's output at the minor version of each example.
#include "protocol/net/wire.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    using namespace caliper_net::wire;
    if (argc != 2) return 1;
    for (std::string name; std::getline(std::cin, name);) {
        std::ifstream input(name, std::ios::binary);
        const std::vector<uint8_t> bytes(std::istreambuf_iterator<char>(input), {});
        Message message;
        const auto decoded = decode(bytes.data(), bytes.size(), &message);
        std::vector<uint8_t> output;
        std::string reason;
        if (!decoded.ok() || !encode(message, &output, &reason, decoded.frame.minor)) {
            std::cerr << name << ": " << decoded.message << reason << '\n';
            return 1;
        }
        std::ofstream file(std::filesystem::path(argv[1]) / name, std::ios::binary);
        file.write(reinterpret_cast<const char*>(output.data()), output.size());
        file.close();
        if (!file) return 1;
    }
    return 0;
}
