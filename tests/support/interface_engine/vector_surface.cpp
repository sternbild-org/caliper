// Each case owns its ImGui context until its last draw.
#include "vector_surface.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

namespace vector_test {

HeadlessVectorImGui::HeadlessVectorImGui(bool allow_vtx_offset) {
    ctx = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(1280.0f, 720.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = false;
    io.ConfigErrorRecoveryEnableDebugLog = false;
    if (allow_vtx_offset)
        io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;

    unsigned char* pixels = nullptr;
    int w = 0;
    int h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    io.Fonts->SetTexID(static_cast<ImTextureID>(1));
}

HeadlessVectorImGui::~HeadlessVectorImGui() {
    if (ImGui::GetCurrentContext() && ImGui::GetCurrentContext()->WithinFrameScope)
        ImGui::EndFrame();
    ImGui::DestroyContext(ctx);
}

ImDrawList* HeadlessVectorImGui::begin_window() {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1280.0f, 720.0f));
    ImGui::Begin("##vector_test", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
    return ImGui::GetWindowDrawList();
}

void HeadlessVectorImGui::end_window() {
    ImGui::End();
    ImGui::EndFrame();
}

Bounds2D emitted_vertex_bounds(const ImDrawList* dl, int vtx_start) {
    Bounds2D b;
    for (int i = vtx_start; i < dl->VtxBuffer.Size; ++i) {
        const ImVec2 p = dl->VtxBuffer[i].pos;
        b.min_x = std::min(b.min_x, p.x);
        b.min_y = std::min(b.min_y, p.y);
        b.max_x = std::max(b.max_x, p.x);
        b.max_y = std::max(b.max_y, p.y);
        ++b.count;
    }
    return b;
}

bool all_emitted_vertices_finite(const ImDrawList* dl, int vtx_start) {
    for (int i = vtx_start; i < dl->VtxBuffer.Size; ++i) {
        const ImVec2 p = dl->VtxBuffer[i].pos;
        if (!std::isfinite(p.x) || !std::isfinite(p.y))
            return false;
    }
    return true;
}

}  // namespace vector_test
