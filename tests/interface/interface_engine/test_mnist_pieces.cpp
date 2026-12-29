// The pieces of the MNIST demo load, draw and have the hashes that their instruments pin. A page that cannot evaluate
// sends nothing, and it shows the results and the controls that belong to it.
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_piece_check.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../support/interface_engine/headless_vector_backend.h"
#include "../../support/interface_engine/imgui_error_counter.h"
#include "../../support/interface_engine/mnist_panels.h"
#include "../../support/interface_engine/piece_display.h"
#include "../../support/interface_engine/recording_backend.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <nlohmann/json.hpp>
#include <toml++/toml.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using caliper_ui::test::HeadlessVectorBackend;
using caliper_ui::test::ImGuiErrorCounter;
using caliper_ui::test::pen_props;
using caliper_ui::test::PieceDisplay;
using caliper_ui::test::read_text_file;
using caliper_ui::test::RecordedCall;
using caliper_ui::test::RecordingBackend;
using caliper_ui::test::scores_reply_for;
using caliper_ui::test::set_evaluation_id;

namespace {

std::string sha256_hex_str(std::string_view data) {
    static constexpr std::array<std::uint32_t, 64> kRound = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };
    auto rotr = [](std::uint32_t x, unsigned n) -> std::uint32_t {
        return (x >> n) | (x << (32u - n));
    };

    std::array<std::uint32_t, 8> h = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };

    std::vector<std::uint8_t> msg(data.size());
    for (std::size_t i = 0; i < data.size(); ++i)
        msg[i] = static_cast<std::uint8_t>(data[i]);
    const std::uint64_t bit_len = static_cast<std::uint64_t>(data.size()) * 8u;
    msg.push_back(0x80u);
    while ((msg.size() % 64u) != 56u)
        msg.push_back(0u);
    for (int shift = 56; shift >= 0; shift -= 8)
        msg.push_back(static_cast<std::uint8_t>((bit_len >> shift) & 0xffu));

    std::array<std::uint32_t, 64> w{};
    for (std::size_t chunk = 0; chunk < msg.size(); chunk += 64u) {
        for (std::size_t i = 0; i < 16u; ++i) {
            const std::size_t p = chunk + i * 4u;
            w[i] = (static_cast<std::uint32_t>(msg[p]) << 24u) |
                   (static_cast<std::uint32_t>(msg[p + 1]) << 16u) |
                   (static_cast<std::uint32_t>(msg[p + 2]) << 8u) |
                   static_cast<std::uint32_t>(msg[p + 3]);
        }
        for (std::size_t i = 16u; i < 64u; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        std::uint32_t e = h[4], f = h[5], g = h[6], k = h[7];
        for (std::size_t i = 0; i < 64u; ++i) {
            const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t t1 = k + s1 + ch + kRound[i] + w[i];
            const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t t2 = s0 + maj;
            k = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += k;
    }

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (std::uint32_t word : h) {
        for (int shift = 28; shift >= 0; shift -= 4)
            out.push_back(kHex[(word >> shift) & 0xfu]);
    }
    return out;
}

std::string normalize_lf(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n')
                ++i;
            out.push_back('\n');
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

std::string trim_ascii(std::string_view s) {
    std::size_t lo = 0;
    while (lo < s.size() && (s[lo] == ' ' || s[lo] == '\t' || s[lo] == '\r' || s[lo] == '\n'))
        ++lo;
    std::size_t hi = s.size();
    while (hi > lo && (s[hi - 1] == ' ' || s[hi - 1] == '\t' || s[hi - 1] == '\r' || s[hi - 1] == '\n'))
        --hi;
    return std::string(s.substr(lo, hi - lo));
}

bool extract_quoted_field(std::string_view body, std::string_view key, std::string* value_out) {
    std::size_t pos = 0;
    while (pos < body.size()) {
        const std::size_t found = body.find(key, pos);
        if (found == std::string_view::npos)
            return false;
        const bool boundary_ok = found == 0 ||
                                 (!std::isalnum(static_cast<unsigned char>(body[found - 1])) &&
                                  body[found - 1] != '_');
        std::size_t cur = found + key.size();
        while (cur < body.size() && (body[cur] == ' ' || body[cur] == '\t'))
            ++cur;
        if (boundary_ok && cur < body.size() && body[cur] == '=') {
            ++cur;
            while (cur < body.size() && (body[cur] == ' ' || body[cur] == '\t'))
                ++cur;
            if (cur < body.size() && body[cur] == '"') {
                ++cur;
                std::string val;
                while (cur < body.size() && body[cur] != '"') {
                    if (body[cur] == '\\' && cur + 1 < body.size()) {
                        ++cur;
                        if (body[cur] == 'n')
                            val.push_back('\n');
                        else if (body[cur] == 't')
                            val.push_back('\t');
                        else
                            val.push_back(body[cur]);
                    } else {
                        val.push_back(body[cur]);
                    }
                    ++cur;
                }
                if (cur < body.size() && body[cur] == '"') {
                    *value_out = std::move(val);
                    return true;
                }
            }
        }
        pos = found + 1;
    }
    return false;
}

bool extract_number_field(std::string_view body, std::string_view key, double* value_out) {
    std::size_t pos = 0;
    while (pos < body.size()) {
        const std::size_t found = body.find(key, pos);
        if (found == std::string_view::npos)
            return false;
        const bool boundary_ok = found == 0 ||
                                 (!std::isalnum(static_cast<unsigned char>(body[found - 1])) &&
                                  body[found - 1] != '_');
        std::size_t cur = found + key.size();
        while (cur < body.size() && (body[cur] == ' ' || body[cur] == '\t'))
            ++cur;
        if (boundary_ok && cur < body.size() && body[cur] == '=') {
            ++cur;
            while (cur < body.size() && (body[cur] == ' ' || body[cur] == '\t'))
                ++cur;
            std::size_t end = cur;
            while (end < body.size() &&
                   (std::isdigit(static_cast<unsigned char>(body[end])) || body[end] == '.' || body[end] == '-'))
                ++end;
            if (end > cur) {
                const std::string tok(body.substr(cur, end - cur));
                char* stop = nullptr;
                const double v = std::strtod(tok.c_str(), &stop);
                if (stop && *stop == '\0') {
                    *value_out = v;
                    return true;
                }
            }
        }
        pos = found + 1;
    }
    return false;
}

struct ParsedBlueprintPiecePin {
    std::string from;
    std::string name;
    std::string hash;
    int version = 0;
};

std::vector<ParsedBlueprintPiecePin> parse_blueprint_piece_pins(const std::string& blueprint_toml) {
    std::vector<ParsedBlueprintPiecePin> out;
    std::istringstream lines(blueprint_toml);
    std::string line;
    while (std::getline(lines, line)) {
        const std::string trimmed = trim_ascii(line);
        if (trimmed.rfind("piece", 0) != 0)
            continue;
        const std::size_t open = trimmed.find('{');
        const std::size_t close = trimmed.rfind('}');
        if (open == std::string::npos || close == std::string::npos || close <= open)
            continue;
        const std::string_view inner(trimmed.data() + open + 1, close - open - 1);
        ParsedBlueprintPiecePin pin;
        double ver = 0.0;
        const bool ok_from = extract_quoted_field(inner, "from", &pin.from);
        const bool ok_name = extract_quoted_field(inner, "name", &pin.name);
        const bool ok_hash = extract_quoted_field(inner, "hash", &pin.hash);
        const bool ok_ver = extract_number_field(inner, "version", &ver);
        if (ok_from && ok_name && ok_hash && ok_ver) {
            pin.version = static_cast<int>(std::llround(ver));
            out.push_back(std::move(pin));
        }
    }
    return out;
}

std::string compute_ui_piece_hash(
    const std::string& piece_toml,
    const std::string& ui_luau,
    std::string* manifest_name_out,
    int* manifest_version_out,
    std::string* manifest_hash_out) {
    std::string name;
    std::string description;
    std::string declared_hash;
    double version_d = 0.0;
    double frame_ms = 0.0;
    const bool has_name = extract_quoted_field(piece_toml, "name", &name);
    const bool has_ver = extract_number_field(piece_toml, "version", &version_d);
    const bool has_desc = extract_quoted_field(piece_toml, "description", &description);
    const bool has_hash = extract_quoted_field(piece_toml, "hash", &declared_hash);
    const bool has_ui_section = piece_toml.find("[ui]") != std::string::npos;
    const bool has_frame_ms = has_ui_section && extract_number_field(piece_toml, "frame_ms", &frame_ms);

    if (manifest_name_out && has_name)
        *manifest_name_out = name;
    if (manifest_version_out && has_ver)
        *manifest_version_out = static_cast<int>(std::llround(version_d));
    if (manifest_hash_out && has_hash)
        *manifest_hash_out = declared_hash;

    nlohmann::json manifest = nlohmann::json::object();
    manifest["name"] = name;
    manifest["version"] = static_cast<std::uint64_t>(std::llround(version_d));
    if (has_desc && !description.empty())
        manifest["description"] = description;
    if (has_ui_section) {
        nlohmann::json ui_obj = nlohmann::json::object();
        if (has_frame_ms) {
            const double rounded = std::round(frame_ms);
            if (std::fabs(frame_ms - rounded) < 1e-9)
                ui_obj["frame_ms"] = static_cast<std::int64_t>(rounded);
            else
                ui_obj["frame_ms"] = frame_ms;
        }
        manifest["ui"] = std::move(ui_obj);
    }

    // Keep input declaration order and omit the manifest defaults.
    const toml::table parsed = toml::parse(piece_toml);
    if (const auto* inputs = parsed["inputs"].as_array(); inputs && !inputs->empty()) {
        nlohmann::json canonical_inputs = nlohmann::json::array();
        for (const auto& node : *inputs) {
            const auto* input = node.as_table();
            if (!input)
                return {};
            nlohmann::json entry = {
                {"name", (*input)["name"].value_or<std::string>("")},
                {"kind", (*input)["kind"].value_or<std::string>("")},
            };
            if (const auto dtype = (*input)["dtype"].value_or<std::string>("f32"); dtype != "f32")
                entry["dtype"] = dtype;
            if (const auto rank = (*input)["rank_min"].value_or<std::int64_t>(1); rank != 1)
                entry["rank_min"] = rank;
            if (const auto rank = (*input)["rank_max"].value_or<std::int64_t>(8); rank != 8)
                entry["rank_max"] = rank;
            for (const char* key : {"element", "struct", "title"}) {
                if (const auto value = (*input)[key].value<std::string>())
                    entry[key] = *value;
            }
            if (const auto* fields = (*input)["fields"].as_array(); fields && !fields->empty()) {
                entry["fields"] = nlohmann::json::array();
                for (const auto& field : *fields) {
                    const auto value = field.value<std::string>();
                    if (!value)
                        return {};
                    entry["fields"].push_back(*value);
                }
            }
            if ((*input)["optional"].value_or(false))
                entry["optional"] = true;
            canonical_inputs.push_back(std::move(entry));
        }
        manifest["inputs"] = std::move(canonical_inputs);
    }

    const std::string body = normalize_lf(ui_luau);
    const std::string payload =
        "caliper-piece/1\n" + manifest.dump() + "\n--- ui.luau " + std::to_string(body.size()) + "\n" + body;
    return "sha256:" + sha256_hex_str(payload);
}

}  // namespace

TEST_CASE("ui_piece: examples/mnist Class Separation, Stroke Evidence, Decision Boundary, Digit Occlusion, and Spatial Robustness instruments and workspace pieces compile and render headlessly") {
    namespace fs = std::filesystem;
    const fs::path repo_root = CALIPER_TEST_SOURCE_ROOT;
    const fs::path mnist_dir = repo_root / "examples" / "mnist";
    const fs::path pieces_root = mnist_dir / "pieces";
    const fs::path class_separation_dir = mnist_dir / "instruments" / "class_separation";
    const fs::path stroke_evidence_dir = mnist_dir / "instruments" / "stroke_evidence";
    const fs::path decision_boundary_dir = mnist_dir / "instruments" / "decision_boundary";

    struct InstrumentCheck {
        const char* id;
        fs::path manifest_path;
        fs::path blueprint_path;
        const char* blueprint_filename;
        std::size_t expected_piece_count;
    };
    const InstrumentCheck instruments[] = {
        {
            "class_separation",
            class_separation_dir / "class_separation.caliper.toml",
            class_separation_dir / "class_separation.blueprint.toml",
            "class_separation.blueprint.toml",
            2u,
        },
        {
            "stroke_evidence",
            stroke_evidence_dir / "stroke_evidence.caliper.toml",
            stroke_evidence_dir / "stroke_evidence.blueprint.toml",
            "stroke_evidence.blueprint.toml",
            5u,
        },
        {
            "decision_boundary",
            decision_boundary_dir / "decision_boundary.caliper.toml",
            decision_boundary_dir / "decision_boundary.blueprint.toml",
            "decision_boundary.blueprint.toml",
            2u,
        },
        {"digit_occlusion", mnist_dir / "instruments/digit_occlusion/digit_occlusion.caliper.toml",
         mnist_dir / "instruments/digit_occlusion/digit_occlusion.blueprint.toml", "digit_occlusion.blueprint.toml", 2u},
        {"spatial_robustness", mnist_dir / "instruments/spatial_robustness/spatial_robustness.caliper.toml",
         mnist_dir / "instruments/spatial_robustness/spatial_robustness.blueprint.toml", "spatial_robustness.blueprint.toml", 3u},
    };

    std::set<std::string> verified_pieces;
    std::set<fs::path> versions;

    for (const InstrumentCheck& inst : instruments) {
        CAPTURE(inst.id);
        REQUIRE_MESSAGE(fs::is_regular_file(inst.manifest_path), inst.manifest_path.string());
        REQUIRE_MESSAGE(fs::is_regular_file(inst.blueprint_path), inst.blueprint_path.string());

        const std::string manifest_toml = read_text_file(inst.manifest_path);
        const std::string blueprint_toml = read_text_file(inst.blueprint_path);
        REQUIRE_FALSE(manifest_toml.empty());
        REQUIRE_FALSE(blueprint_toml.empty());

        std::string kind_val;
        std::string blueprint_val;
        REQUIRE(extract_quoted_field(manifest_toml, "kind", &kind_val));
        REQUIRE(extract_quoted_field(manifest_toml, "blueprint", &blueprint_val));
        CHECK(kind_val == "blueprint");
        CHECK(blueprint_val == inst.blueprint_filename);

        const std::vector<ParsedBlueprintPiecePin> pins = parse_blueprint_piece_pins(blueprint_toml);
        REQUIRE(pins.size() == inst.expected_piece_count);

        for (const ParsedBlueprintPiecePin& pin : pins) {
            CAPTURE(pin.name);
            CHECK(pin.from == "workspace");
            REQUIRE(pin.version > 0);
            CHECK(pin.hash.rfind("sha256:", 0) == 0);
            CHECK(pin.hash.size() == 71u);

            const fs::path piece_dir = pieces_root / pin.name / std::to_string(pin.version);
            const fs::path piece_toml_path = piece_dir / "piece.toml";
            const fs::path ui_luau_path = piece_dir / "ui.luau";
            REQUIRE_MESSAGE(fs::is_regular_file(piece_toml_path), piece_toml_path.string());
            REQUIRE_MESSAGE(fs::is_regular_file(ui_luau_path), ui_luau_path.string());

            const std::string piece_toml = read_text_file(piece_toml_path);
            const std::string ui_luau = read_text_file(ui_luau_path);
            REQUIRE_FALSE(piece_toml.empty());
            REQUIRE_FALSE(ui_luau.empty());

            std::string manifest_name;
            int manifest_version = 0;
            std::string manifest_hash;
            const std::string computed_hash = compute_ui_piece_hash(
                piece_toml, ui_luau, &manifest_name, &manifest_version, &manifest_hash);
            CHECK(manifest_name == pin.name);
            CHECK(manifest_version == pin.version);
            CHECK(manifest_hash == computed_hash);
            CHECK(pin.hash == computed_hash);

            verified_pieces.insert(pin.name);
            versions.insert(piece_dir);
        }
    }

    // Check that the instruments use every bundled piece and each pinned version renders a
    // clean headless initial frame on both HeadlessVectorBackend and PieceDisplay.
    std::set<std::string> disk_pieces;
    REQUIRE(fs::is_directory(pieces_root));
    for (const fs::directory_entry& entry : fs::directory_iterator(pieces_root)) {
        if (!entry.is_directory())
            continue;
        disk_pieces.insert(entry.path().filename().string());
    }
    const std::set<std::string> expected_pieces = {
        "conv_layer_maps",
        "dense_layer_response",
        "digit_draw_pad",
        "mnist_class_axes",
        "mnist_digit_inspector",
        "mnist_probe_scores",
        "mnist_transform_probe",
        "morph_boundary_stage",
        "morph_digit_selector",
        "occlusion_probe_scores",
        "pool_and_channel_detail",
        "robustness_chart",
        "spatial_robustness",
        "stroke_evidence",
    };
    CHECK(disk_pieces == expected_pieces);
    CHECK(disk_pieces == verified_pieces);

    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    auto make_tensor = [](std::vector<std::int64_t> shape, std::vector<double> values) {
        caliper_ui::UiTensorData t;
        t.shape = std::move(shape);
        t.dtype = "f32";
        t.values = std::move(values);
        return t;
    };

    auto build_probe_bank = [&]() {
        std::vector<double> bank(280u * 224u, 0.0);
        for (int digit = 0; digit < 10; ++digit) {
            for (int ex = 0; ex < 8; ++ex) {
                const double cx = 7.0 + static_cast<double>(ex) * 2.0;
                const double cy = 7.0 + static_cast<double>(digit) * 1.5;
                for (int py = 0; py < 28; ++py) {
                    const int row = (digit * 28 + py) * 224 + ex * 28;
                    for (int px = 0; px < 28; ++px) {
                        const double dx = static_cast<double>(px) - cx;
                        const double dy = static_cast<double>(py) - cy;
                        const double d2 = dx * dx + dy * dy;
                        bank[static_cast<std::size_t>(row + px)] = std::exp(-d2 / 28.0);
                    }
                }
            }
        }
        return make_tensor({280, 224}, std::move(bank));
    };

    auto build_probe_meta = [&]() {
        std::vector<double> meta(80u * 4u, 0.0);
        for (int slot = 0; slot < 80; ++slot) {
            const int true_cls = slot / 8;
            const bool wrong = (slot % 8 == 7);
            const int pred_cls = wrong ? ((true_cls + 1) % 10) : true_cls;
            const std::size_t base = static_cast<std::size_t>(slot) * 4u;
            meta[base + 0u] = static_cast<double>(true_cls);
            meta[base + 1u] = static_cast<double>(pred_cls);
            meta[base + 2u] = wrong ? 0.44 : 0.96;
            meta[base + 3u] = static_cast<double>(slot * 11 + 3);
        }
        return make_tensor({80, 4}, std::move(meta));
    };

    auto build_populated_input = [&](const std::string& piece_name, std::uint64_t frame_num) {
        caliper_ui::UiFrameInput in;
        in.width = 940.0f;
        in.height = 620.0f;
        in.dt = 1.0f / 60.0f;
        in.frame = frame_num;
        in.step = 80;

        auto make_pattern = [](std::size_t n, double freq, bool relu_only) {
            std::vector<double> vals(n, 0.0);
            for (std::size_t i = 0; i < n; ++i) {
                const double v = std::sin(static_cast<double>(i) * freq) * 1.4;
                vals[i] = (relu_only && v < 0.0) ? 0.0 : v;
            }
            return vals;
        };

        if (piece_name == "digit_draw_pad") {
            std::vector<double> ev_in(784u, -0.1307 / 0.3081);
            for (int py = 0; py < 28; ++py) {
                for (int px = 0; px < 28; ++px) {
                    const double dx = static_cast<double>(px) - 14.0;
                    const double dy = static_cast<double>(py) - 14.0;
                    const double ink = std::exp(-(dx * dx + dy * dy) / 24.0);
                    ev_in[static_cast<std::size_t>(py * 28 + px)] = (ink - 0.1307) / 0.3081;
                }
            }
            in.tensors["eval_input"] = make_tensor({1, 1, 28, 28}, std::move(ev_in));
            in.tensors["eval_probs"] = make_tensor(
                {1, 10}, {0.01, 0.02, 0.03, 0.01, 0.72, 0.02, 0.03, 0.06, 0.02, 0.08});
            in.states = nlohmann::json{{"stamp_digit", -1}};
        } else if (piece_name == "conv_layer_maps") {
            in.tensors["eval_conv1"] = make_tensor({1, 32, 26, 26}, make_pattern(32u * 26u * 26u, 0.031, false));
            in.tensors["eval_conv2"] = make_tensor({1, 64, 24, 24}, make_pattern(64u * 24u * 24u, 0.023, false));
            in.tensors["eval_probs"] = make_tensor(
                {1, 10}, {0.01, 0.02, 0.03, 0.01, 0.72, 0.02, 0.03, 0.06, 0.02, 0.08});
            in.states = nlohmann::json{
                {"act_mode", "relu"},
                {"sort_mode", "index"},
                {"colormap", "magma"},
                {"selected_layer", "conv1"},
                {"selected_channel", 3},
            };
        } else if (piece_name == "pool_and_channel_detail") {
            in.tensors["conv1_filters"] = make_tensor({32, 1, 3, 3}, make_pattern(32u * 9u, 0.37, false));
            in.tensors["eval_conv1"] = make_tensor({1, 32, 26, 26}, make_pattern(32u * 26u * 26u, 0.031, false));
            in.tensors["eval_conv2"] = make_tensor({1, 64, 24, 24}, make_pattern(64u * 24u * 24u, 0.023, false));
            in.tensors["eval_pool1"] = make_tensor({1, 64, 12, 12}, make_pattern(64u * 12u * 12u, 0.047, true));
            in.tensors["eval_probs"] = make_tensor(
                {1, 10}, {0.01, 0.02, 0.03, 0.01, 0.72, 0.02, 0.03, 0.06, 0.02, 0.08});
            in.states = nlohmann::json{
                {"selected_layer", "conv1"},
                {"selected_channel", 2},
                {"act_mode", "relu"},
                {"sort_mode", "index"},
                {"colormap", "magma"},
            };
        } else if (piece_name == "dense_layer_response") {
            in.tensors["eval_conv1"] = make_tensor({1, 32, 26, 26}, make_pattern(32u * 26u * 26u, 0.031, true));
            in.tensors["eval_conv2"] = make_tensor({1, 64, 24, 24}, make_pattern(64u * 24u * 24u, 0.023, true));
            in.tensors["eval_pool1"] = make_tensor({1, 64, 12, 12}, make_pattern(64u * 12u * 12u, 0.047, true));
            in.tensors["eval_fc1"] = make_tensor({1, 128}, make_pattern(128u, 0.21, true));
            in.tensors["eval_fc1_pre"] = make_tensor({1, 128}, make_pattern(128u, 0.21, false));
            in.tensors["eval_fc2"] = make_tensor(
                {1, 10}, {-1.8, -0.5, 0.3, -2.1, 4.2, -0.8, 0.1, 1.5, -1.2, 2.4});
            in.tensors["eval_probs"] = make_tensor(
                {1, 10}, {0.01, 0.02, 0.03, 0.01, 0.72, 0.02, 0.03, 0.06, 0.02, 0.08});
            in.states = nlohmann::json{
                {"act_mode", "relu"},
                {"colormap", "magma"},
                {"selected_layer", "conv1"},
            };
        } else if (piece_name == "morph_digit_selector") {
            in.tensors["bank"] = build_probe_bank();
            in.tensors["meta"] = build_probe_meta();
            in.series["acc"] = caliper_ui::UiSeriesData{{1.0, 2.0, 3.0}, {0.82, 0.91, 0.97}};
            in.series["loss"] = caliper_ui::UiSeriesData{{1.0, 2.0, 3.0}, {0.55, 0.24, 0.09}};
            in.states = nlohmann::json{
                {"digit_a", 32},
                {"digit_b", 72},
                {"morph_mode", "linear"},
                {"flip_scan", {"", "100 1 32 72 linear", "0.48 4 9 0.49 3.8"}},
            };
        } else if (piece_name == "morph_boundary_stage") {
            in.tensors["bank"] = build_probe_bank();
            in.tensors["meta"] = build_probe_meta();
            in.states = nlohmann::json{
                {"digit_a", 32},
                {"digit_b", 72},
                {"morph_mode", "linear"},
                {"morph_alpha", 0.48},
                {"rescan_seq", 0},
                {"plot_mode", 1},
                {"zoom_flip", false},
            };
        } else if (piece_name == "mnist_class_axes" || piece_name == "mnist_digit_inspector") {
            std::vector<double> labels(512u, 0.0);
            std::vector<double> logits(512u * 10u, -2.0);
            for (std::size_t i = 0; i < 512u; ++i) {
                const std::size_t true_cls = i % 10u;
                labels[i] = static_cast<double>(true_cls);
                const std::size_t pred_cls = (i % 25u == 0u) ? ((true_cls + 1u) % 10u) : true_cls;
                for (std::size_t c = 0; c < 10u; ++c) {
                    const double base = (c == pred_cls) ? 4.2 : ((c == true_cls) ? 1.8 : -2.2);
                    logits[i * 10u + c] = base + 0.1 * std::sin(static_cast<double>(i + c));
                }
            }
            std::vector<double> traj(12u * 10u, -1.5);
            for (std::size_t s = 0; s < 12u; ++s) {
                const double t = static_cast<double>(s) / 11.0;
                for (std::size_t c = 0; c < 10u; ++c) {
                    traj[s * 10u + c] = (c == 6u) ? (4.0 * t) : ((c == 5u) ? (1.2 - 0.5 * t) : (-2.0 * t));
                }
            }
            in.tensors["labels"] = make_tensor({512}, std::move(labels));
            in.tensors["logits"] = make_tensor({512, 10}, std::move(logits));
            in.tensors["trajectory"] = make_tensor({12, 10}, std::move(traj));
            in.cursor.step = 80;
            in.cursor.first = 2;
            in.cursor.latest = 80;
            in.cursor.live = false;
            in.cursor.playing = false;
            in.cursor.speed = 25.0;
            in.cursor.has_history = true;
            in.cursor.steps = {2, 10, 20, 40, 60, 80};
            in.states = nlohmann::json{
                {"selected_digit", 25},
                {"projection_space", "probs"},
            };
            if (piece_name == "mnist_digit_inspector") {
                std::vector<double> top_half(392u, 0.0);
                std::vector<double> bot_half(392u, 0.0);
                for (int py = 0; py < 28; ++py) {
                    for (int px = 0; px < 28; ++px) {
                        const double dx = static_cast<double>(px) - 14.0;
                        const double dy = static_cast<double>(py) - 14.0;
                        const double val = std::exp(-(dx * dx + dy * dy) / 36.0);
                        if (py < 14)
                            top_half[static_cast<std::size_t>(py * 28 + px)] = val;
                        else
                            bot_half[static_cast<std::size_t>((py - 14) * 28 + px)] = val;
                    }
                }
                in.tensors["image_top"] = make_tensor({392}, std::move(top_half));
                in.tensors["image_bot"] = make_tensor({392}, std::move(bot_half));
                in.series["accuracy"] = caliper_ui::UiSeriesData{
                    {2.0, 20.0, 40.0, 80.0},
                    {0.32, 0.78, 0.91, 0.96},
                };
                in.series["loss"] = caliper_ui::UiSeriesData{
                    {2.0, 20.0, 40.0, 80.0},
                    {2.15, 0.68, 0.28, 0.12},
                };
            }
        }
        if (piece_name == "mnist_probe_scores") {
            for (int page = 0; page < 8; ++page)
                in.tensors["images_" + std::to_string(page)] =
                    make_tensor({64, 784}, std::vector<double>(64 * 784, 0.3));
            in.tensors["labels"] = make_tensor({512}, std::vector<double>(512, 3.0));
            in.tensors["eval_reply"] = make_tensor({1, 12}, std::vector<double>(12, 0.0));
            in.tensors["eval_reply"].generation = 1;
            for (const char* name : {"natural", "random", "worst"}) in.tensors[name] = make_tensor({}, {0.98});
            // The landscape has published the scores of digit 0, so the class bars draw.
            in.states["sr_digit"] = 0;
            for (int c = 0; c < 10; ++c) in.states["sr_score_" + std::to_string(c)] = c == 3 ? 0.91 : 0.01;
        }
        if (piece_name == "robustness_chart") {
            for (const char* name : {"natural", "random", "worst"})
                in.series[name] = caliper_ui::UiSeriesData{{2.0, 4.0, 6.0}, {0.98, 0.97, 0.99}};
        }
        if (piece_name == "spatial_robustness") {
            in.tensors["draws"] = make_tensor({512, 50}, std::vector<double>(512u * 50u, 0.0));
            for (int page = 0; page < 8; ++page)
                in.tensors["images_" + std::to_string(page)] =
                    make_tensor({64, 784}, std::vector<double>(64 * 784, 0.3));
            in.tensors["labels"] = make_tensor({512}, std::vector<double>(512, 3.0));
            // An earlier reply of another request, which the piece ignores.
            in.tensors["eval_reply"] = make_tensor({776, 12}, std::vector<double>(776u * 12u, 0.0));
            in.tensors["eval_reply"].generation = 1;
        }
        if (piece_name == "mnist_transform_probe") {
            for (int page = 0; page < 8; ++page)
                in.tensors["images_" + std::to_string(page)] =
                    make_tensor({64, 784}, std::vector<double>(64 * 784, 0.25));
            in.tensors["labels"] = make_tensor({2}, {7, 4});
        }
        return in;
    };

    for (const auto& version : versions) {
        const std::string piece_name = version.parent_path().filename().string();
        CAPTURE(version);
        const fs::path piece_toml_path = version / "piece.toml";
        const fs::path ui_luau_path = version / "ui.luau";
        REQUIRE_MESSAGE(fs::is_regular_file(piece_toml_path), piece_toml_path.string());
        REQUIRE_MESSAGE(fs::is_regular_file(ui_luau_path), ui_luau_path.string());
        const std::string piece_toml = read_text_file(piece_toml_path);
        const std::string source = read_text_file(ui_luau_path);
        REQUIRE_FALSE(source.empty());
        CHECK(source.rfind("--!strict", 0) == 0);

        caliper_ui::UiFrameLimits lim;

        const caliper_ui::UiCheckResult checked = caliper_ui::check_and_compile_ui_piece(source);
        REQUIRE_MESSAGE(checked.ok(), checked.diagnostic.code << ": " << checked.diagnostic.message);
        CHECK_FALSE(checked.bytecode.empty());

        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(source, lim), vm.diagnostic().code << ": " << vm.diagnostic().message);
        CHECK(vm.ready());
        CHECK(vm.diagnostic().ok());

        HeadlessVectorBackend backend;
        caliper_ui::UiFrameInput cold_input;
        cold_input.width = 480.0f;
        cold_input.height = 640.0f;
        cold_input.dt = 1.0f / 60.0f;
        cold_input.frame = 1;
        cold_input.step = 80;
        const caliper_ui::UiFrameResult cold_res = vm.frame(cold_input, backend);
        CHECK_MESSAGE(cold_res.ok(), cold_res.error.code << ": " << cold_res.error.message);

        const caliper_ui::UiFrameInput pop_input = build_populated_input(piece_name, 2);
        const caliper_ui::UiFrameResult pop_res = vm.frame(pop_input, backend);
        CHECK_MESSAGE(pop_res.ok(), pop_res.error.code << ": " << pop_res.error.message);

        if (piece_name == "mnist_digit_inspector") {
            struct InspectorPlots final : RecordingBackend {
                int tab = 1;
                bool refreshing = false;
                std::optional<std::uint32_t> first_pixel;
                caliper_ui::UiCanvasInput image(std::string_view id, int, int, const std::uint32_t* pixels,
                                                float, float, bool) override {
                    if (id == "selected_digit_img" && pixels) first_pixel = pixels[0];
                    return {};
                }
                caliper_ui::UiCanvasRect canvas_reserve(std::string_view id, float w, float h) override {
                    if (id == "chart_refresh" && w > 0 && h > 0) refreshing = true;
                    return RecordingBackend::canvas_reserve(id, w, h);
                }
                std::pair<int, bool> tabs(std::string_view id, const std::vector<std::string>& items,
                                         std::optional<int> current) override {
                    if (id == "train_tabs") return {tab, true};
                    return RecordingBackend::tabs(id, items, current);
                }
            } recorder;
            // The default MNIST run uses 14 epochs and batches of 64 over 60,000 examples.
            constexpr std::int64_t batch_count = 14 * ((60000 + 63) / 64);
            auto input = pop_input;
            const auto resolve_digit = [&](std::int64_t digit) {
                const auto& labels = input.tensors.at("labels").values;
                input.tensors["selected_labels"] = make_tensor(
                    {static_cast<std::int64_t>(labels.size()) - digit},
                    std::vector<double>(labels.begin() + digit, labels.end()));
            };
            resolve_digit(25);
            input.tensors.at("trajectory").steps = {0, 1, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
            input.frame = 3;
            input.cursor.step = input.cursor.latest = batch_count;
            input.cursor.live = true;
            for (const auto* slot : {"accuracy", "loss"}) {
                auto curve = make_tensor({batch_count}, std::vector<double>(batch_count, 0.5));
                curve.generation = 1;
                curve.steps.resize(batch_count);
                for (std::int64_t step = 0; step < batch_count; ++step) curve.steps[step] = static_cast<double>(step);
                input.tensors[slot] = std::move(curve);
            }
            for (const auto* slot : {"accuracy", "loss"}) {
                recorder.calls.clear();
                const auto frame = vm.frame(input, recorder);
                REQUIRE_MESSAGE(frame.ok(), frame.error.message);
                const auto line = std::find_if(recorder.calls.begin(), recorder.calls.end(), [&](const auto& call) {
                    return call.kind == "plot_line" && call.label == slot;
                });
                REQUIRE(line != recorder.calls.end());
                CHECK(line->xs == input.tensors[slot].steps);
                CHECK(line->ys == input.tensors[slot].values);
                CHECK_FALSE(recorder.refreshing);
                ++recorder.tab;
                ++input.frame;
            }
            auto draw_chart = [&](bool refreshing) {
                ++input.frame;
                recorder.calls.clear();
                recorder.refreshing = false;
                recorder.first_pixel.reset();
                const auto frame = vm.frame(input, recorder);
                REQUIRE_MESSAGE(frame.ok(), frame.error.message);
                CHECK(recorder.refreshing == refreshing);
                REQUIRE(recorder.first_pixel.has_value());
            };
            auto find_line = [&](std::string_view label) {
                return std::find_if(recorder.calls.begin(), recorder.calls.end(), [&](const auto& call) {
                    return call.kind == "plot_line" && call.label == label;
                });
            };
            recorder.tab = 1;
            for (const auto* slot : {"accuracy", "loss"}) {
                auto curve = input.tensors.at(slot);
                input.tensors.erase(slot);
                draw_chart(true);
                const auto held = find_line(slot);
                REQUIRE(held != recorder.calls.end());
                CHECK(held->xs == curve.steps);
                CHECK(held->ys == curve.values);
                curve.values.back() = 0.75;
                input.tensors[slot] = curve;
                draw_chart(false);
                const auto replacement = find_line(slot);
                REQUIRE(replacement != recorder.calls.end());
                CHECK(replacement->xs == curve.steps);
                CHECK(replacement->ys == curve.values);
                ++recorder.tab;
            }
            // The first stored probe can be nonzero after the producer drops step zero.
            auto& trajectory = input.tensors.at("trajectory");
            trajectory.generation = 1;
            trajectory.steps = {1, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110};
            recorder.calls.clear();
            const auto rolled = vm.frame(input, recorder);
            REQUIRE_MESSAGE(rolled.ok(), rolled.error.message);
            CHECK(std::any_of(recorder.calls.begin(), recorder.calls.end(), [](const auto& call) {
                return call.kind == "plot_begin" && call.label.find("Retained From Step 1)") != std::string::npos;
            }));
            const auto trace = std::find_if(recorder.calls.begin(), recorder.calls.end(), [](const auto& call) {
                return call.kind == "plot_line" && call.label == "True 5";
            });
            REQUIRE(trace != recorder.calls.end());
            CHECK(trace->xs == trajectory.steps);
            REQUIRE(trace->ys.size() == trajectory.steps.size());
            for (std::size_t row = 0; row < trajectory.steps.size(); ++row) {
                const auto start = trajectory.values.begin() + row * 10;
                double total = 0.0;
                for (auto value = start; value != start + 10; ++value) total += std::exp(*value);
                CHECK(trace->ys[row] == doctest::Approx(std::exp(start[5]) / total));
            }
            const auto kept_xs = trace->xs;
            const auto kept_ys = trace->ys;
            const auto kept_pixel = recorder.first_pixel;
            auto check_title = [&](const std::string& title) {
                CHECK(std::any_of(recorder.calls.begin(), recorder.calls.end(), [&](const auto& call) {
                    return call.kind == "plot_begin" && call.label.find(title) != std::string::npos;
                }));
            };
            auto check_held = [&] {
                draw_chart(true);
                check_title("Digit #25 Probability (Retained From Step 1)");
                CHECK(recorder.first_pixel == kept_pixel);
                CHECK(std::any_of(recorder.calls.begin(), recorder.calls.end(), [](const auto& call) {
                    return call.kind == "text" && call.label == "Digit #25";
                }));
                const auto held = find_line("True 5");
                REQUIRE(held != recorder.calls.end());
                CHECK(held->xs == kept_xs);
                CHECK(held->ys == kept_ys);
                CHECK(find_line("Pred 6") != recorder.calls.end());
            };
            input.states["selected_digit"] = 26;
            check_held();  // The resolver still serves digit 25.
            auto next = trajectory;
            ++trajectory.generation;
            trajectory.values[5] += 1;  // A newer result for the previous digit.
            input.tensors.at("image_top").values.front() = 1.0;
            check_held();
            input.tensors.erase("trajectory");
            check_held();
            resolve_digit(26);
            next.generation++;
            next.steps.front() = 0;
            next.values[6] = 5;
            next.truncated = true;
            input.tensors["trajectory"] = next;
            check_held();
            input.tensors["trajectory"].truncated = false;
            input.tensors["image_bot"].truncated = true;
            check_held();
            input.tensors["image_bot"].truncated = false;
            draw_chart(false);
            check_title("Digit #26 Probability###trace_plot");
            const auto updated = find_line("True 6");
            REQUIRE(updated != recorder.calls.end());
            CHECK(updated->xs == next.steps);
            REQUIRE(updated->ys.size() == next.steps.size());
            CHECK(updated->ys.front() != kept_ys.front());
            CHECK(find_line("True 5") == recorder.calls.end());
            CHECK(recorder.first_pixel != kept_pixel);
            // The next digit can have identical pixels, logits and source generation.
            input.states["selected_digit"] = 27;
            resolve_digit(27);
            draw_chart(false);
            check_title("Digit #27 Probability###trace_plot");
            const auto identical = find_line("True 7");
            REQUIRE(identical != recorder.calls.end());
            CHECK(identical->xs == next.steps);
        }

        PieceDisplay ui;
        ImGuiErrorCounter errors;
        caliper_ui::UiPanelHost host;
        host.set_piece("mnist_" + piece_name, "sha256:" + piece_name, source, lim);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        auto draw_host_frame = [&](const caliper_ui::UiFrameInput& frame_in) {
            ui.new_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(960.0f, 640.0f));
            ImGui::Begin(("MNIST " + piece_name).c_str());
            const caliper_ui::UiPanelDrawOutput frame_out =
                host.draw(ImVec2(10.0f, 30.0f), ImVec2(940.0f, 620.0f), frame_in, look);
            ImGui::End();
            ui.end_frame();
            return frame_out;
        };

        // Frame 1: cold start with empty tensors.
        const caliper_ui::UiPanelDrawOutput cold_out = draw_host_frame(cold_input);
        CHECK_FALSE(cold_out.error_card);
        CHECK_MESSAGE(cold_out.error.ok(), cold_out.error.code << ": " << cold_out.error.message);

        // Frame 2: populated synthetic tensors exercising data-driven canvas/ImPlot draw loops.
        const caliper_ui::UiPanelDrawOutput pop_out = draw_host_frame(pop_input);
        CHECK_FALSE(pop_out.error_card);
        CHECK_MESSAGE(pop_out.error.ok(), pop_out.error.code << ": " << pop_out.error.message);
        // A piece that draws only from a scores reply sends its request in the populated frame. The next frame
        // answers it with the tag of the request, as the run does, and the primitive check reads that frame.
        caliper_ui::UiFrameInput answered_input = pop_input;
        // The landscape comes in chunks of up-down shifts, one request each. Every request is answered in the frame
        // after it was sent, until none is left, and the last frame is the one with the whole volume.
        std::vector<caliper_ui::UiCommandCall> waiting = pop_out.commands;
        bool awaits_reply = false;
        caliper_ui::UiPanelDrawOutput answered_out;
        for (std::uint64_t round = 0; ; ++round) {
            const caliper_ui::UiCommandCall* request = nullptr;
            for (const auto& call : waiting) {
                if (call.name == "run.eval" && call.args.value("reply", std::string("full")) == "scores" &&
                    call.args.value("key", std::string()) == "landscape")
                    request = &call;
            }
            if (request == nullptr) break;
            awaits_reply = true;
            const auto& affine = request->args.at("expand").at("affine");
            const std::size_t rows = 1u + affine.at("dx").size() * affine.at("dy").size() * affine.at("angles").size();
            std::vector<double> reply(rows * 12u, -3.0);
            for (std::size_t r = 0; r < rows; ++r) {
                reply[r * 12u] = request->args.at("tag").get<double>();
                reply[r * 12u + 1u] = 80.0;
                reply[r * 12u + 2u + 3u] = -0.1;
            }
            answered_input.frame += 1;
            answered_input.tensors["eval_reply"] = make_tensor({static_cast<std::int64_t>(rows), 12}, std::move(reply));
            answered_input.tensors["eval_reply"].generation = 2u + round;
            answered_out = draw_host_frame(answered_input);
            CHECK_FALSE(answered_out.error_card);
            waiting = answered_out.commands;
        }
        if (awaits_reply) {
            CHECK(answered_out.canvas_primitives_drawn > 0u);
        } else if (piece_name == "robustness_chart") {
            // The chart draws only a plot.
            CHECK(pop_out.plot_points_drawn > 0u);
        } else {
            CHECK(pop_out.canvas_primitives_drawn > 0u);
        }

        // Exercise morph_boundary_stage coarse sweep ingestion, all three ImPlot trajectory modes,
        // and zero-flip boundary state publishing.
        if (piece_name == "morph_boundary_stage") {
            auto run_coarse_batch = [&](caliper_ui::UiFrameInput frame_in, bool trigger_flip, bool expect_retained_curve = false) {
                // Frame A: submit coarse batch via run.eval.
                frame_in.frame += 1;
                const caliper_ui::UiPanelDrawOutput submit_out = draw_host_frame(frame_in);
                REQUIRE_FALSE(submit_out.error_card);
                REQUIRE_MESSAGE(submit_out.error.ok(), submit_out.error.code << ": " << submit_out.error.message);
                if (expect_retained_curve) {
                    CHECK(submit_out.plot_points_drawn > 0u);
                } else {
                    CHECK(submit_out.plot_points_drawn == 0u);
                }
                REQUIRE(submit_out.commands.size() == 1u);
                REQUIRE(submit_out.commands[0].name == "run.eval");
                const nlohmann::json& cmd_vals = submit_out.commands[0].args.at("values");
                REQUIRE(cmd_vals.size() == 16u * 784u);
                std::vector<double> eval_in_vals;
                eval_in_vals.reserve(cmd_vals.size());
                for (const auto& v : cmd_vals)
                    eval_in_vals.push_back(v.get<double>());

                // Frame B: rebuild filmstrip.
                frame_in.frame += 1;
                const caliper_ui::UiPanelDrawOutput film_out = draw_host_frame(frame_in);
                REQUIRE_FALSE(film_out.error_card);
                REQUIRE_MESSAGE(film_out.error.ok(), film_out.error.code << ": " << film_out.error.message);

                // Frame C: ingest coarse batch reply (16 items) and draw full ImPlot curves.
                std::vector<double> probs(16u * 10u, 0.01);
                std::vector<double> logits(16u * 10u, -4.0);
                std::vector<double> fc1(16u * 128u, 0.0);
                for (std::size_t b = 0; b < 16u; ++b) {
                    const double t = (b == 0u) ? 0.48 : static_cast<double>(b - 1u) / 14.0;
                    const double p_b = trigger_flip ? t : 0.05;
                    const double p_a = 1.0 - p_b;
                    probs[b * 10u + 4u] = p_a * 0.92;
                    probs[b * 10u + 9u] = p_b * 0.92;
                    logits[b * 10u + 4u] = std::log(probs[b * 10u + 4u] + 1e-6);
                    logits[b * 10u + 9u] = std::log(probs[b * 10u + 9u] + 1e-6);
                    for (std::size_t j = 0; j < 128u; ++j) {
                        fc1[b * 128u + j] = (1.0 - t) * std::sin(static_cast<double>(j) * 0.1) +
                                            t * std::cos(static_cast<double>(j) * 0.1);
                    }
                }
                std::vector<double> paired(16u * 795u);
                for (std::size_t b = 0; b < 16u; ++b) {
                    paired[b * 795u] = 100;
                    std::copy_n(eval_in_vals.begin() + b * 784u, 784u, paired.begin() + b * 795u + 1u);
                    std::copy_n(probs.begin() + b * 10u, 10u, paired.begin() + b * 795u + 785u);
                }
                frame_in.tensors["eval_result"] = make_tensor({16, 795}, std::move(paired));
                frame_in.tensors["eval_probs"] = make_tensor({16, 10}, std::move(probs));
                frame_in.tensors["eval_output"] = make_tensor({16, 10}, std::move(logits));
                frame_in.tensors["eval_fc1"] = make_tensor({16, 128}, std::move(fc1));
                frame_in.frame += 1;
                return draw_host_frame(frame_in);
            };

            const caliper_ui::UiPanelDrawOutput flip_out = run_coarse_batch(pop_input, true);
            CHECK_FALSE(flip_out.error_card);
            CHECK_MESSAGE(flip_out.error.ok(), flip_out.error.code << ": " << flip_out.error.message);
            CHECK(flip_out.plot_points_drawn > 0u);

            // Render Logits & Margin and fc1 Drift ImPlot views over the populated sweep samples.
            for (int pm = 2; pm <= 3; ++pm) {
                caliper_ui::UiFrameInput mode_in = pop_input;
                mode_in.frame = static_cast<std::uint64_t>(5 + pm);
                mode_in.states["plot_mode"] = pm;
                const caliper_ui::UiPanelDrawOutput mode_out = draw_host_frame(mode_in);
                CHECK_FALSE(mode_out.error_card);
                CHECK_MESSAGE(mode_out.error.ok(), mode_out.error.code << ": " << mode_out.error.message);
                CHECK(mode_out.plot_points_drawn > 0u);
            }

            // Switch to a same-class pair with zero flips and verify the previous complete curve
            // stays on screen during the recompute until the new sweep writes flip_alpha == -0.25.
            caliper_ui::UiFrameInput no_flip_in = pop_input;
            no_flip_in.frame = 10;
            no_flip_in.states["digit_b"] = 33;
            const caliper_ui::UiPanelDrawOutput pair_out = draw_host_frame(no_flip_in);
            CHECK_FALSE(pair_out.error_card);
            CHECK_MESSAGE(pair_out.error.ok(), pair_out.error.code << ": " << pair_out.error.message);
            CHECK(pair_out.plot_points_drawn > 0u);
            CHECK(pair_out.commands.empty());

            // The refinement of the previous pair answers after the pair change. The new sweep starts
            // in that frame while keeping the previous complete curve on screen.
            REQUIRE(flip_out.commands.size() == 1u);
            REQUIRE(flip_out.commands[0].name == "run.eval");
            const auto& refinement = flip_out.commands[0].args.at("values");
            constexpr std::size_t refinement_rows = 28;
            REQUIRE(refinement.size() == refinement_rows * 784u);
            std::vector<double> retired_reply(refinement_rows * 795u, 0.0);
            for (std::size_t row = 0; row < refinement_rows; ++row) {
                const std::size_t base = row * 795u;
                retired_reply[base] = 100;
                const auto first = refinement.begin() + row * 784u;
                std::transform(first, first + 784u, retired_reply.begin() + base + 1u,
                               [](const auto& value) { return value.template get<double>(); });
                retired_reply[base + 785u + 4u] = 1.0;
            }
            no_flip_in.tensors["eval_result"] = make_tensor({refinement_rows, 795}, std::move(retired_reply));

            const caliper_ui::UiPanelDrawOutput no_flip_out = run_coarse_batch(no_flip_in, false, true);
            CHECK_FALSE(no_flip_out.error_card);
            CHECK_MESSAGE(no_flip_out.error.ok(), no_flip_out.error.code << ": " << no_flip_out.error.message);
            bool saw_no_flip_alpha = false;
            for (const caliper_ui::UiStateWrite& sw : no_flip_out.state_writes) {
                if (sw.id == "flip_alpha" && sw.value.is_number() &&
                    std::fabs(sw.value.get<double>() - (-0.25)) < 1e-6) {
                    saw_no_flip_alpha = true;
                }
            }
            CHECK(saw_no_flip_alpha);
        }

        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }
}

TEST_CASE("ui_piece: the published Stroke Evidence pad records the exact read-only notice") {
    const auto mnist = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT) / "examples/mnist";
    const auto blueprint = toml::parse(read_text_file(
        mnist / "instruments/stroke_evidence/stroke_evidence.blueprint.toml"));
    const auto* programs = blueprint["program"].as_array();
    REQUIRE(programs);
    const auto program = std::find_if(programs->begin(), programs->end(), [](const toml::node& item) {
        const auto* table = item.as_table();
        return table && (*table)["id"].value_or<std::string>("") == "draw_pad_ui";
    });
    REQUIRE(program != programs->end());
    const auto& pad = *program->as_table();
    CHECK(pad["panel"].value_or<std::string>("") == "draw_pad");
    const auto pin = pad["piece"];
    REQUIRE(pin["from"].value_or<std::string>("") == "workspace");
    REQUIRE(pin["name"].value_or<std::string>("") == "digit_draw_pad");
    REQUIRE(pin["version"].value_or(0) == 10);

    const auto piece = mnist / "pieces/digit_draw_pad/10";
    const auto source = read_text_file(piece / "ui.luau");
    std::string manifest_hash;
    const auto hash = compute_ui_piece_hash(read_text_file(piece / "piece.toml"), source,
                                            nullptr, nullptr, &manifest_hash);
    REQUIRE(hash == manifest_hash);
    REQUIRE(hash == pin["hash"].value_or<std::string>(""));
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(source), vm.diagnostic().message);
    RecordingBackend backend;
    backend.next_button_click = true;
    caliper_ui::UiFrameInput input;
    input.width = 480;
    input.height = 620;
    input.can_evaluate = false;
    input.props["stroke"] = pen_props(nlohmann::json::object());

    SUBCASE("without a saved evaluation") {}
    SUBCASE("with a saved evaluation") {
        std::vector<double> result(795, 0.0);
        result[0] = 10;
        result[785 + 7] = 1.0;
        input.tensors["eval_result"] = {{1, 795}, "f32", result};
        set_evaluation_id(input, "eval_result", std::string(32, 'a'), {}, 10);
    }
    const auto out = vm.frame(input, backend);
    REQUIRE_MESSAGE(out.ok(), out.error.message);
    CHECK(out.commands.empty());
    CHECK(std::count_if(backend.calls.begin(), backend.calls.end(), [](const auto& call) {
        return call.kind == "text" && call.muted &&
               call.label == "Read-only view: model evaluation is unavailable.";
    }) == 1);
}

TEST_CASE("ui_piece: Draw pad and Stroke Evidence in a frozen view send nothing and show the stored result") {
    const auto root = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT) / "examples/mnist/pieces";
    const char* kReadOnly = "Read-only view: model evaluation is unavailable.";
    auto has_text = [](const RecordingBackend& backend, std::string_view needle) {
        return std::any_of(backend.calls.begin(), backend.calls.end(), [&](const auto& call) {
            return call.label.find(needle) != std::string::npos;
        });
    };
    // The pad.
    {
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(read_text_file(root / "digit_draw_pad/10/ui.luau")), vm.diagnostic().message);
        struct PadBackend final : RecordingBackend {
            std::vector<std::string> labels;
            bool click_clear = false;
            bool button(std::string_view label, float, float) override { return click_clear && label == "Clear"; }
            void progress_bar(float, std::optional<std::string_view> text) override {
                if (text) labels.emplace_back(*text);
            }
            void canvas_text(float, float, std::string_view t, std::uint32_t, bool) override { labels.emplace_back(t); }
        } backend;
        caliper_ui::UiFrameInput input;
        input.width = 480;
        input.height = 620;
        input.step = 12;
        input.can_evaluate = false;
        auto frame = [&]() {
            backend.labels.clear();
            backend.calls.clear();
            ++input.frame;
            auto out = vm.frame(input, backend);
            REQUIRE_MESSAGE(out.ok(), out.error.message);
            for (const auto& write : out.state_writes) input.states[write.id] = write.value;
            return out;
        };
        auto shows = [&](std::string_view text) {
            return std::any_of(backend.labels.begin(), backend.labels.end(),
                               [&](const std::string& label) { return label.find(text) != std::string::npos; });
        };
        // No stored result: the line, no waiting text, and a stamp or Clear sends nothing.
        input.states["stamp_digit"] = 3;
        backend.click_clear = true;
        auto out = frame();
        backend.click_clear = false;
        CHECK(out.commands.empty());
        CHECK(has_text(backend, kReadOnly));
        CHECK_FALSE(shows("Draw a digit"));
        CHECK_FALSE(shows("Waiting for"));
        // A stored result: its prediction shows with the note, and still nothing is sent.
        std::vector<double> stored(795, 0.0);
        stored[0] = 12;
        stored[785 + 3] = 0.75;
        stored[785 + 4] = 0.25;
        input.tensors["eval_result"] = {{1, 795}, "f32", stored, false, 1};
        set_evaluation_id(input, "eval_result", std::string(32, 'a'), {}, 12);
        out = frame();
        CHECK(out.commands.empty());
        CHECK(shows("75.0%"));
        CHECK(has_text(backend, kReadOnly));
    }
    // Frozen layer panels show the read-only notice without waiting text.
    for (const auto* piece : {"conv_layer_maps/5/ui.luau", "pool_and_channel_detail/6/ui.luau", "dense_layer_response/6/ui.luau"}) {
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(read_text_file(root / piece)), vm.diagnostic().message);
        RecordingBackend backend;
        caliper_ui::UiFrameInput input;
        input.width = 900;
        input.height = 620;
        input.can_evaluate = false;
        auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        CHECK(has_text(backend, kReadOnly));
        CHECK_FALSE(has_text(backend, "waiting"));
    }
    // Stroke Evidence.
    {
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(read_text_file(root / "stroke_evidence/6/ui.luau")), vm.diagnostic().message);
        struct EvBackend final : RecordingBackend {
            std::vector<std::string> labels;
            void canvas_text(float, float, std::string_view t, std::uint32_t, bool) override { labels.emplace_back(t); }
        } backend;
        caliper_ui::UiFrameInput input;
        input.width = 480;
        input.height = 620;
        input.can_evaluate = false;
        std::vector<double> row(795, 0.0);
        row[0] = 12;
        input.tensors["eval_result"] = {{1, 795}, "f32", row, false, 1};
        auto frame = [&]() {
            backend.labels.clear();
            ++input.frame;
            auto out = vm.frame(input, backend);
            REQUIRE_MESSAGE(out.ok(), out.error.message);
            return out;
        };
        auto shows = [&](std::string_view text) {
            return std::any_of(backend.labels.begin(), backend.labels.end(),
                               [&](const std::string& label) { return label.find(text) != std::string::npos; });
        };
        // No stored reply: the line where the map would be, no request, no waiting text.
        CHECK(frame().commands.empty());
        CHECK(shows("Read-only view:")); // the note wraps to the width of the map
        CHECK_FALSE(shows("Waiting for evidence"));
        CHECK_FALSE(shows("Draw a digit"));
        // A stored reply shows as it is, without the pad counting any input, and never as Updating.
        caliper_ui::UiCommandCall stored;
        stored.args = {{"tag", 5}, {"expand", {{"occlude", {{"size", 6}}}}}};
        input.tensors["eval_reply"] = scores_reply_for(stored, 12, 3, 2);
        const std::string source_id(32, 'a');
        set_evaluation_id(input, "eval_result", source_id);
        set_evaluation_id(input, "eval_reply", std::string(32, 'b'), source_id);
        CHECK(frame().commands.empty());
        CHECK(shows("Step 12"));
        CHECK_FALSE(shows("Updating"));
    }
}

TEST_CASE("ui_piece: a panel that reads the results of another panel shows only those of the run on screen") {
    const auto shows = [](const std::string& piece, caliper_ui::UiFrameInput input, const std::string& run,
                          const std::string& part) {
        const auto folder = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT) / "examples/mnist/pieces" / piece;
        // Each call is a window of its own, thus its script starts with the stored states.
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(read_text_file(std::filesystem::directory_iterator(folder)->path() / "ui.luau")),
                        vm.diagnostic().message);
        RecordingBackend backend;
        input.run = run;
        const auto out = vm.frame(input, backend);
        REQUIRE_MESSAGE(out.ok(), out.error.message);
        return std::any_of(backend.calls.begin(), backend.calls.end(), [&](const RecordedCall& c) {
            return c.kind == "text" && c.label.find(part) != std::string::npos;
        });
    };
    caliper_ui::UiFrameInput input;
    input.width = 480.0f;
    input.height = 720.0f;

    input.states = {{"score_run", "first"}, {"retained", true}, {"score_origin", "Probe 7 / Class 3"}, {"score_0", 0.9}};
    CHECK(shows("occlusion_probe_scores", input, "first", "Prior: Probe 7"));
    CHECK_FALSE(shows("occlusion_probe_scores", input, "second", "Prior: Probe 7"));

    input.states = {{"flip_scan", {"first", "100 1 32 72 linear", "0.48 4 9 0.5 3.8"}}};
    CHECK(shows("morph_digit_selector", input, "first", "(4 -> 9)"));
    CHECK_FALSE(shows("morph_digit_selector", input, "second", "(4 -> 9)"));
    CHECK(shows("morph_digit_selector", input, "second", "Scanning..."));
}

TEST_CASE("ui_piece: the page of the app window has the controls that write a state, and no read-only text") {
    const auto folder = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT) / "examples/mnist/pieces";
    struct Page final : RecordingBackend {
        std::string press;
        int disabled = 0;
        std::set<std::string> dead;
        bool take(std::string_view label) {
            if (disabled) dead.emplace(label);
            return label == press && !disabled;
        }
        bool button(std::string_view label, float, float) override { return take(label); }
        bool small_button(std::string_view label) override { return take(label); }
        std::vector<bool> blocks;
        void disabled_begin(bool on) override { blocks.push_back(on), disabled += on; }
        void disabled_end() override { disabled -= blocks.back(), blocks.pop_back(); }
        void canvas_text(float, float, std::string_view text, std::uint32_t, bool mono) override {
            RecordingBackend::text(text, false, mono);
        }
    };
    caliper_ui::UiFrameInput input;
    input.width = 640;
    input.height = 720;
    input.step = input.cursor.step = input.cursor.latest = 12;
    input.run = "first";
    input.run_state = "paused";
    for (int page = 0; page < 8; ++page)
        input.tensors["images_" + std::to_string(page)] = {{64, 784}, "f32", std::vector<double>(64 * 784, 0.25)};
    input.tensors["labels"] = {{1}, "f32", {7}};
    input.can_evaluate = false;
    for (const char* piece : {"conv_layer_maps", "dense_layer_response", "digit_draw_pad", "mnist_probe_scores", "mnist_transform_probe",
                              "morph_boundary_stage", "morph_digit_selector", "pool_and_channel_detail", "spatial_robustness",
                              "stroke_evidence"}) {
        CAPTURE(piece);
        caliper_ui::UiVm vm;
        const auto source = read_text_file(std::filesystem::directory_iterator(folder / piece)->path() / "ui.luau");
        REQUIRE_MESSAGE(vm.load(source), vm.diagnostic().message);
        for (const bool remote : {false, true}) {
            input.app_evaluates = remote;
            Page page;
            ++input.frame;
            const auto out = vm.frame(input, page);
            REQUIRE_MESSAGE(out.ok(), out.error.message);
            CHECK(out.commands.empty());
            if (!remote) continue;
            // The controls of the ink wait for the ink of the app window.
            const bool pad = std::string_view(piece) == "digit_draw_pad";
            std::set<std::string> waiting;
            if (pad) waiting = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "Center", "Clear"};
            CHECK(page.dead == waiting);
            CHECK(std::none_of(page.calls.begin(), page.calls.end(),
                               [](const auto& call) { return call.label.find("Read-only") != std::string::npos; }));
        }
    }

    // A press writes a state, and the piece of the app window acts on it.
    const auto press = [&](const char* piece, const char* label) {
        caliper_ui::UiVm vm;
        REQUIRE(vm.load(read_text_file(std::filesystem::directory_iterator(folder / piece)->path() / "ui.luau")));
        Page page;
        page.press = label;
        ++input.frame;
        std::map<std::string, nlohmann::json> written;
        for (const auto& write : vm.frame(input, page).state_writes) written[write.id] = write.value;
        return written;
    };
    CHECK(press("mnist_transform_probe", "Rescan").at("rescan_seq") == 1);
    CHECK(press("mnist_probe_scores", "Rescan").at("rescan_seq") == 1);
    CHECK(press("spatial_robustness", ">").at("probe_digit") == 1);
    input.app_evaluates = false;
    CHECK(press("digit_draw_pad", "5").count("stamp_digit") == 0);
    CHECK(press("mnist_transform_probe", "Rescan").count("rescan_seq") == 0);
    CHECK(press("mnist_probe_scores", "Rescan").count("rescan_seq") == 0);
}
