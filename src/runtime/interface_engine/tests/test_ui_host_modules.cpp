// The checks of the host modules as the build embeds them. test_ui_furniture.cpp runs
// the functions of the modules in a piece.
#include "runtime/interface_engine/ui_host_modules.h"

#include "../../../../tests/support/scoped_env.h"
#include "compute/live/audio_gate.h"
#include "protocol/env_gen.h"
#include "runtime/interface_engine/ui_vm.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

namespace {

bool has_forbidden_token_literal(std::string_view src, std::string* reason_out) {
    // Strip Luau line comments so comments do not trigger false positives.
    std::string code;
    code.reserve(src.size());
    std::size_t i = 0;
    while (i < src.size()) {
        if (src[i] == '-' && i + 1 < src.size() && src[i + 1] == '-') {
            while (i < src.size() && src[i] != '\n')
                ++i;
            continue;
        }
        code.push_back(src[i++]);
    }
    static const std::regex kRawRgba(R"(\btheme\s*(?:\.\s*rgba|\[\s*["']rgba["']\s*\]))");
    static const std::regex kHexColor(R"(\b0[xX][0-9a-fA-F]{6,8}\b)");
    static const std::regex kLitFontSize(R"(\bsize\s*=\s*\d+(?:\.\d+)?)");
    static const std::regex kDisplayFont(R"(\btheme\s*\.\s*display\b)");
    if (std::regex_search(code, kRawRgba)) {
        if (reason_out) *reason_out = "raw theme.rgba call";
        return true;
    }
    if (std::regex_search(code, kHexColor)) {
        if (reason_out) *reason_out = "hex color literal";
        return true;
    }
    if (std::regex_search(code, kLitFontSize)) {
        if (reason_out) *reason_out = "literal font size";
        return true;
    }
    if (std::regex_search(code, kDisplayFont)) {
        if (reason_out) *reason_out = "theme.display reference";
        return true;
    }
    return false;
}

}  // namespace

TEST_CASE("host modules: the strict check accepts the type declarations and each of the six modules") {
    // The check loads the declarations before it reads a source, and it refuses each
    // source when they hold an error. It loads the audio declarations when audio is on.
    const caliper_test::ScopedEnv audio(caliper_env::kAudio, "1");
    REQUIRE(caliper_audio::enabled());
    const caliper_ui::UiCheckResult declarations = caliper_ui::check_and_compile_ui_piece(
        "--!strict\n"
        "local _play = audio.play\n"
        "return { draw = function(_ctx: UiContext): () end }\n");
    CHECK_MESSAGE(declarations.ok(), declarations.diagnostic.code << ": " << declarations.diagnostic.message);

    const auto& sources = caliper_ui::builtin_host_module_sources();
    REQUIRE(sources.size() == 6u);

    const std::vector<std::string_view> expected = {
        "state_typed",
        "axis",
        "colorbar",
        "legend",
        "class_bars",
        "tensor_view",
    };
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CHECK(sources[i].name == expected[i]);
        CAPTURE(sources[i].name);

        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(sources[i].source);
        CHECK_MESSAGE(
            res.ok(),
            res.diagnostic.code << " at line " << res.diagnostic.line << ":" << res.diagnostic.column << " - "
                                << res.diagnostic.message);
        CHECK_MESSAGE(!res.bytecode.empty(), res.diagnostic.code);

        std::string reason;
        CHECK_MESSAGE(!has_forbidden_token_literal(sources[i].source, &reason), reason);
    }

    const auto& compiled = caliper_ui::cached_host_modules();
    REQUIRE(compiled.size() == 6u);
    for (std::size_t i = 0; i < compiled.size(); ++i) {
        CHECK(compiled[i].name == expected[i]);
        CHECK_FALSE(compiled[i].bytecode.empty());
    }
}
