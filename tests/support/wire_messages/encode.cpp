// Check message refusals or write the native encoder's output at the original minor version.
#include "protocol/net/wire.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
    using namespace caliper_net::wire;
    if (argc != 2) return 1;
    const bool reject = std::string_view(argv[1]) == "--reject";
    for (std::string name; std::getline(std::cin, name);) {
        std::ifstream input(name, std::ios::binary);
        const std::vector<uint8_t> bytes(std::istreambuf_iterator<char>(input), {});
        Message message;
        const auto decoded = decode(bytes.data(), bytes.size(), &message);
        if (reject) {
            if (decoded.status == DecodeResult::Status::BadMessage && decoded.error_code == CALIPER_NET_ERR_BAD_REQUEST)
                continue;
            std::cerr << name << ": expected bad_request, got " << decoded.message << '\n';
            return 1;
        }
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
