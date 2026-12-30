// Exercise docking with the real chat fault list and Dear ImGui mouse input.
#include "app/builder/chat_display.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/layout_rect.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cstdint>
#include <string>
#include <vector>

namespace {
using namespace caliper_host;

constexpr WidgetRect kPane{0, 0, 600, 700};
constexpr char kFaultList[] = "##chat.diagnostics";
constexpr char kLossView[] = "Loss";
constexpr char kWeightsView[] = "Weights";

struct FaultSource : ChatViewSource {
    ChatHeader header() const override { return {}; }
    ChatState state() const override { return ChatState::no_agent; }
    const std::vector<ChatItem>& items() const override { return conversation; }
    std::uint64_t trim_stamp() const override { return 0; }
    const std::vector<caliper_builder::Error>& faults() const override { return errors; }

    std::vector<ChatItem> conversation;
    std::vector<caliper_builder::Error> errors{{"protocol.error", "Invalid protocol message."}};
};

struct NoActions : ChatViewActions {
    bool send(const std::string&) override { return false; }
    void cancel() override {}
    void answer(std::uint64_t, const std::string&) override {}
    void show_approval(const std::string&) override {}
};

class DockDriver {
public:
    DockDriver() : context_(ImGui::CreateContext()) {
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        // Fit the chat and both floating views without overlap.
        io.DisplaySize = {1700, kPane.h};
        look_.ui = look_.mono = io.Fonts->AddFontDefault();
    }

    ~DockDriver() { ImGui::DestroyContext(context_); }

    void open_fault_list() {
        frame();
        REQUIRE(ImGui::FindWindowByName(kFaultList) == nullptr);
        const auto input = chat_pane_input(source_, source_.header(), chat_.parts(), chat_.text(), kPane);
        const auto metrics = ChatLayoutMetrics::for_text_scale(look_.text_scale);
        const auto badge = layout_chat_pane(input, metrics, chat_view_measure(look_)).faults;
        REQUIRE_FALSE(badge.empty());

        move_mouse({badge.x + badge.w * 0.5f, badge.y + badge.h * 0.5f});
        mouse_button(true);
        mouse_button(false);
        REQUIRE(ImGui::FindWindowByName(kFaultList));
        frame(); // Begin uses the content size from the list's first draw.
        window(kFaultList);
    }

    void drag(const char* source_name, const char* target_name, bool should_dock) {
        auto& source = window(source_name);
        auto& target = window(target_name);
        REQUIRE(source.DockNode == nullptr);
        REQUIRE(target.DockNode == nullptr);

        // ImGui starts a docking drag in the top strip, even without a title bar.
        ImVec2 start = source.Rect().GetCenter();
        start.y = source.Pos.y + ImGui::GetFrameHeight() * 0.5f;
        ImVec2 drop;
        REQUIRE(ImGui::DockContextCalcDropPosForDocking(
            &target, nullptr, &source, nullptr, ImGuiDir_None, false, &drop));

        move_mouse(start);
        mouse_button(true);
        move_mouse(drop);
        REQUIRE(context_->MovingWindow == &source);
        // ImGui uses the previous frame's acceptance to preview the drop.
        frame();
        REQUIRE(context_->HoveredWindowUnderMovingWindow == &target);
        CHECK_MESSAGE((context_->DragDropAcceptIdCurr == target.ID) == should_dock, "The target accepts the drag");

        mouse_button(false);
        CHECK_MESSAGE((context_->DockContext.Requests.Size != 0) == should_dock, "The drop queues a dock request");
        const auto share_node = [&] { return source.DockNode && source.DockNode == target.DockNode; };
        ImGui::NewFrame();
        CHECK_MESSAGE(share_node() == should_dock, "The windows share a dock node before the draw");
        draw();
        CHECK_MESSAGE(share_node() == should_dock, "The windows share a dock node after the draw");
        frame();
        CHECK_MESSAGE(share_node() == should_dock, "The windows share a dock node after the following draw");
    }

private:
    static ImGuiWindow& window(const char* name) {
        auto* result = ImGui::FindWindowByName(name);
        REQUIRE(result);
        REQUIRE_FALSE(result->Hidden);
        return *result;
    }

    static void draw_view(const char* name, float x) {
        ImGui::SetNextWindowPos({x, 100}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({400, 400}, ImGuiCond_FirstUseEver);
        ImGui::Begin(name);
        ImGui::End();
    }

    void move_mouse(const ImVec2& position) {
        ImGui::GetIO().AddMousePosEvent(position.x, position.y);
        frame();
    }

    void mouse_button(bool down) {
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        frame();
    }

    void frame() {
        ImGui::NewFrame();
        draw();
    }

    void draw() {
        ImGui::SetNextWindowPos({kPane.x, kPane.y});
        ImGui::SetNextWindowSize({kPane.w, kPane.h});
        ImGui::Begin("Chat", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking);
        chat_.draw(ImRect(kPane.x, kPane.y, kPane.right(), kPane.bottom()), look_, source_, actions_);
        ImGui::End();
        draw_view(kLossView, 700);
        draw_view(kWeightsView, 1200);
        ImGui::Render();
        // Acknowledge font textures as the renderer would.
        for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
            if (texture->Status == ImTextureStatus_WantCreate || texture->Status == ImTextureStatus_WantUpdates) {
                texture->SetTexID(static_cast<ImTextureID>(1));
                texture->SetStatus(ImTextureStatus_OK);
            } else if (texture->Status == ImTextureStatus_WantDestroy) {
                texture->SetTexID(ImTextureID_Invalid);
                texture->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    }

    ImGuiContext* context_;
    BlueprintLook look_;
    ChatView chat_;
    FaultSource source_;
    NoActions actions_;
};
}  // namespace

TEST_CASE("The chat fault list stays out of view groups in either drag direction") {
    DockDriver driver;
    driver.open_fault_list();

    SUBCASE("view onto list") { driver.drag(kLossView, kFaultList, false); }
    SUBCASE("list onto view") { driver.drag(kFaultList, kLossView, false); }
    SUBCASE("view onto view") { driver.drag(kLossView, kWeightsView, true); }
}
