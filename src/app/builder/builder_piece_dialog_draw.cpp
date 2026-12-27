// The same frame can show a refusal from the command that the dialog submitted.
#include "app/builder/builder_piece_dialog_draw.h"

#include "runtime/ui/control_press.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace caliper_host::piece_dialog_draw {

namespace {

constexpr const char* titles[] = {"Show Source", "Fork", "New Version", "Remove"};

}  // namespace

std::optional<PieceAction> menu(const BuilderPieceDialog& dialog, const Item& piece_item) {
    static constexpr const char* items[] = {"piece:show", "piece:fork", "piece:new", "piece:remove"};
    std::optional<PieceAction> chosen;
    if (ImGui::BeginPopup("Piece Actions")) {
        const bool workspace = dialog.pin().at("from") == "workspace";
        for (auto action : {PieceAction::source, PieceAction::fork, PieceAction::version, PieceAction::remove}) {
            const bool enabled = workspace || action == PieceAction::source || action == PieceAction::fork;
            const auto index = static_cast<int>(action);
            if (caliper_ui::ControlPress::item(items[index], titles[index], [&](auto id) {
                    return ImGui::MenuItem(id, nullptr, false, enabled);
                }, enabled)) {
                chosen = action;
            }
            piece_item(items[index]);
        }
        ImGui::EndPopup();
    }
    return chosen;
}

bool draw(BuilderPieceDialog& dialog, bool open, bool pending, const Item& piece_item, const Confirm& confirm) {
    const auto title = titles[static_cast<int>(dialog.action())];
    if (open) ImGui::OpenPopup(title);
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return false;
    const auto& pin = dialog.pin();
    ImGui::Text("%s @ %u (%s)", pin.at("name").get_ref<const std::string&>().c_str(),
                pin.at("version").get<unsigned>(), pin.at("from").get_ref<const std::string&>().c_str());
    ImGui::BeginDisabled(pending);
    if (dialog.action() == PieceAction::fork) {
        auto name = dialog.fork_name();
        caliper_ui::ControlPress::item("piece:name", "Workspace name", [&](auto id) {
            return ImGui::InputText(id, name.data(), name.size());
        });
        dialog.rename_fork(name);
        piece_item("piece:name");
        if (caliper_ui::pressed("piece:confirm-fork", ImGui::Button("Create Fork"))) confirm();
        piece_item("piece:confirm-fork");
    } else if (dialog.action() == PieceAction::remove) {
        ImGui::TextUnformatted("Remove this version from the workspace?");
        if (caliper_ui::pressed("piece:confirm-remove", ImGui::Button("Remove Version"))) confirm();
        piece_item("piece:confirm-remove");
    } else {
        const bool edit = dialog.action() == PieceAction::version;
        if (ImGui::BeginTabBar("Source files")) {
            auto file_tab = [&](const char* filename, const std::string& source, const std::string* part) {
                const std::string name = std::string("piece:file:") + filename;
                const bool selected = ImGui::BeginTabItem(filename);
                if (caliper_ui::pressed(name, false))
                    ImGui::TabBarQueueFocus(ImGui::GetCurrentContext()->CurrentTabBar, filename);
                piece_item(name);
                if (!selected) return;
                const auto avail = ImGui::GetIO().DisplaySize;
                ImGui::BeginChild("Source", ImVec2(avail.x * 0.55f, avail.y * 0.45f),
                                  ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
                ImGui::TextUnformatted(source.data(), source.data() + source.size());
                ImGui::EndChild();
                if (caliper_ui::pressed("piece:copy-source",
                        ImGui::Button("Copy Source"))) ImGui::SetClipboardText(source.c_str());
                piece_item("piece:copy-source");
                if (part) {
                    ImGui::SameLine();
                    if (caliper_ui::pressed("piece:use-clipboard", ImGui::Button("Use Clipboard"))) {
                        if (const char* text = ImGui::GetClipboardText()) dialog.replace_file(*part, text);
                    }
                    piece_item("piece:use-clipboard");
                }
                ImGui::EndTabItem();
            };
            file_tab("piece.toml", dialog.manifest(), nullptr);
            if (auto files = dialog.source().find("files"); files != dialog.source().end()) {
                for (auto& [part, source] : files->items()) {
                    const auto file = part == "ui" ? "ui.luau" : part + ".wgsl";
                    file_tab(file.c_str(), source.get_ref<const std::string&>(), edit ? &part : nullptr);
                }
            }
            ImGui::EndTabBar();
        }
        if (edit) {
            if (caliper_ui::pressed("piece:confirm-version",
                    ImGui::Button("Create Version"))) confirm();
            piece_item("piece:confirm-version");
        }
    }
    return true;
}

void finish(PieceAction action, const caliper_builder::Error& error, bool changed, const Item& piece_item) {
    if (error) {
        ImGui::TextWrapped("%s", error.message.c_str());
        piece_item("piece:refusal");
    }
    if (caliper_ui::pressed("piece:close", ImGui::Button(action == PieceAction::source ? "Close" : "Cancel")) || changed)
        ImGui::CloseCurrentPopup();
    piece_item("piece:close");
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

}  // namespace caliper_host::piece_dialog_draw
