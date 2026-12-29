// The manifest describes the original source when the dialog opens.
#include "app/builder/builder_piece_dialog.h"

#include "core/blueprint/format.h"

#include <cstdio>
#include <utility>

namespace caliper_host {

namespace bp = caliper_builder::blueprint;

void BuilderPieceDialog::propose_fork() {
    const std::string name = pin_.at("name");
    const std::string suffix = "_copy";
    const std::string proposed = name.substr(0, bp::piece_limits::kNameMax - suffix.size()) + suffix;
    std::snprintf(fork_name_.data(), fork_name_.size(), "%s", proposed.c_str());
}

void BuilderPieceDialog::set_source(nlohmann::json source) {
    source_ = std::move(source);
}

void BuilderPieceDialog::prepare_manifest() {
    const auto parsed = bp::piece_from_json_value(source_);
    manifest_ = bp::piece_to_toml(parsed.piece);
}

void BuilderPieceDialog::replace_file(const std::string& part, const char* text) {
    source_.at("files").at(part).get_ref<std::string&>() = text;
}

}  // namespace caliper_host
