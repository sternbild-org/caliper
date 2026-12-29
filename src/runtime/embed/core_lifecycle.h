// These functions create and destroy the UI contexts for native hosts.
// Native hosts share the renderer factory and the UI context lifecycle.
#pragma once

#include "runtime/renderer/renderer_factory.h"  // IWYU pragma: export

// CaliperApp::initialize() and cleanup() in src/app/application/application.cpp
// use the same renderer and context lifecycle as each embedder of libcaliper.
// The host owns the GLFWwindow, the event loop and its chrome.
//
// ORDERING IS LOAD-BEARING (docs/instruments/rendering.md): the ImGui contexts
// must exist before HostRenderer::init() wires the ImGui backend; the contexts
// are destroyed AFTER HostRenderer::shutdown(). Do not reorder — every
// documented reordering crashes (MTLTexture UAF / ImGui-backend teardown).
namespace caliper_host {

// Creates the instrument-canvas ImGui/ImPlot/ImPlot3D contexts and sets the base
// config flags (keyboard nav + docking). MUST run before renderer->init().
// Host chrome styling (StyleColorsDark/style_ui) is applied by the host AFTER
// this returns, so the ordering relative to the renderer is preserved.
void core_create_ui_context();

// Destroys the ImPlot3D/ImPlot/ImGui contexts in reverse creation order. Runs
// during host cleanup AFTER renderer->shutdown().
void core_destroy_ui_context();

}  // namespace caliper_host
