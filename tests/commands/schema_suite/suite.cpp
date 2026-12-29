// Compare each published verdict with the validator that the command layer uses.
#include <core/commands/schema.h>

#include <fstream>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    std::ifstream input(argv[1]);
    const auto groups = nlohmann::json::parse(input, nullptr, false);
    if (!groups.is_array() || groups.empty()) {
        std::cerr << "Missing or invalid test groups in " << argv[1] << '\n';
        return 1;
    }
    bool passed = true;
    for (const auto& group : groups) {
        const auto& schema = group.at("schema");
        const auto& tests = group.at("tests");
        const auto& name = group.at("description");
        if (const auto error = caliper_builder::check_command_schema(schema)) {
            std::cerr << name << ": " << error.code << " " << error.message << '\n';
            passed = false;
            continue;
        }
        if (!tests.is_array() || tests.empty()) {
            std::cerr << name << ": missing tests\n";
            passed = false;
            continue;
        }
        for (const auto& test : tests) {
            const auto verdict = caliper_builder::validate_command_value(schema, test.at("data"));
            if (verdict.ok() != test.at("valid").get<bool>()) {
                std::cerr << name << ": " << test.at("description") << ": expected " << test.at("valid")
                          << ", got " << std::boolalpha << verdict.ok() << " " << verdict.message << '\n';
                passed = false;
            }
        }
    }
    return passed ? 0 : 1;
}
