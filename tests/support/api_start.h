#pragma once
// The arguments that start Caliper API for a test of the real app. The output of a test goes into a
// log, and the app prints a token of its own when it gets no file for it. Thus a test gives the
// person's session token in a file and reads it there.
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace caliper_test {

inline std::filesystem::path api_token_file(const std::filesystem::path& dir) { return dir / "api-token"; }

// `args`, with the API on a free port and a new token in a file of `dir` that only its owner can
// read. The token has 32 characters of base64url, as caliper_net::random_token() makes them.
inline std::vector<std::string> with_api(const std::filesystem::path& dir, std::vector<std::string> args) {
    const std::filesystem::path file = api_token_file(dir);
    std::filesystem::create_directories(dir);
    std::ofstream out(file, std::ios::trunc);
    std::filesystem::permissions(file, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
    std::random_device random;
    for (int i = 0; i < 32; ++i) out << "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"[random() % 64];
    out << "\n";
    args.insert(args.end(), {"--api", "--api-port", "0", "--api-token-file", file.string()});
    return args;
}

// The token that with_api() wrote for the app of `dir`.
inline std::string api_token(const std::filesystem::path& dir) {
    std::string token;
    std::getline(std::ifstream(api_token_file(dir)) >> std::ws, token);
    return token;
}

}  // namespace caliper_test
