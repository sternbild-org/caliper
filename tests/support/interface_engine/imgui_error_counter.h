// Counts the errors that ImGui reports to the current context, and keeps the text of the first one.
#pragma once

#include <imgui.h>
#include <imgui_internal.h>

#include <string>

namespace caliper_ui::test {

struct ImGuiErrorCounter {
    ImGuiContext* ctx = nullptr;
    ImGuiErrorCallback prev_cb = nullptr;
    void* prev_ud = nullptr;
    bool prev_assert = true;
    int count = 0;
    std::string first_message;

    ImGuiErrorCounter() {
        ctx = ImGui::GetCurrentContext();
        if (ctx) {
            prev_cb = ctx->ErrorCallback;
            prev_ud = ctx->ErrorCallbackUserData;
            prev_assert = ctx->IO.ConfigErrorRecoveryEnableAssert;
            ctx->IO.ConfigErrorRecoveryEnableAssert = false;
            ctx->ErrorCallback = &on_error;
            ctx->ErrorCallbackUserData = this;
        }
    }

    ~ImGuiErrorCounter() {
        if (ctx) {
            ctx->ErrorCallback = prev_cb;
            ctx->ErrorCallbackUserData = prev_ud;
            ctx->IO.ConfigErrorRecoveryEnableAssert = prev_assert;
        }
    }

    static void on_error(ImGuiContext*, void* ud, const char* msg) {
        auto* self = static_cast<ImGuiErrorCounter*>(ud);
        if (!self)
            return;
        ++self->count;
        if (self->first_message.empty() && msg)
            self->first_message = msg;
    }
};

}  // namespace caliper_ui::test
