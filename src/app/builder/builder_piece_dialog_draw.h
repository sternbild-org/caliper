// The piece dialog view reports menu choices and confirmations on the frame thread.
// The pane supplies item registration and handles requests before the view draws the result.
#pragma once

#include "app/builder/builder_piece_dialog.h"
#include "core/error.h"

#include <functional>
#include <optional>
#include <string>

namespace caliper_host::piece_dialog_draw {

using Item = std::function<void(const std::string&)>;
using Confirm = std::function<void()>;

std::optional<PieceAction> menu(const BuilderPieceDialog& dialog, const Item& piece_item);
bool draw(BuilderPieceDialog& dialog, bool open, bool pending, const Item& piece_item, const Confirm& confirm);
void finish(PieceAction action, const caliper_builder::Error& error, bool changed, const Item& piece_item);

}  // namespace caliper_host::piece_dialog_draw
