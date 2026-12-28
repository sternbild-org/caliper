// The vector tests draw into an isolated ImGui context and inspect its vertices.
#pragma once

#include <doctest/doctest.h>
#include <imgui.h>

#include <cmath>
#include <limits>

#define CHECK_NEAR(actual, expected, abs_tol) \
    CHECK(std::fabs(static_cast<double>(actual) - static_cast<double>(expected)) <= static_cast<double>(abs_tol))

namespace vector_test {

struct HeadlessVectorImGui {
    ImGuiContext* ctx = nullptr;

    explicit HeadlessVectorImGui(bool allow_vtx_offset = true);
    ~HeadlessVectorImGui();
    ImDrawList* begin_window();
    void end_window();
};

struct Bounds2D {
    float min_x = std::numeric_limits<float>::infinity();
    float min_y = std::numeric_limits<float>::infinity();
    float max_x = -std::numeric_limits<float>::infinity();
    float max_y = -std::numeric_limits<float>::infinity();
    int count = 0;
};

Bounds2D emitted_vertex_bounds(const ImDrawList* dl, int vtx_start);
bool all_emitted_vertices_finite(const ImDrawList* dl, int vtx_start);

}  // namespace vector_test
