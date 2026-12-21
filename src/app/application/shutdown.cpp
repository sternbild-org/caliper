// Release the services of Caliper App in shutdown order.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include "core/jobs/job_system.h"
#include "core/platform/mouse_latency.h"
#include "runtime/embed/core_lifecycle.h"
#include "runtime/embed/embed_core.h"
#include "runtime/instrument_host/host_services.h"
#include <GLFW/glfw3.h>

void CaliperApp::cleanup() {
    // The side chat's agent first, while the API it calls still answers.
    // Then the API: calls still waiting for a frame get 503. Then the
    // builder session: its worker, its journal and its database close
    // here, before the host's own stores.
    chat_->shutdown();
#if CALIPER_WITH_BUILDER
    for (auto& [_, probe] : demo_feature_probes_) probe.shutdown();
    agent_settings_.shutdown();
#endif
    api_.stop();
    api_.set_command_gateway(nullptr);
    session_->set_panel_renderer(nullptr);
    providers_.close(*session_);   // before the session and the host's stores
#if CALIPER_WITH_BUILDER
    close_runner();   // every managed run's process ends here, by its process id
#endif
    approvals_->close();
    if (live_.core()) caliper_live_set_event_tap(live_.core(), {});
    session_->set_run_link(nullptr);   // before the attachment goes
#if CALIPER_WITH_BUILDER
    session_->set_program_host(nullptr);
    session_->set_draw_host(nullptr);
#endif
    session_->close();
    // Workers FIRST: a job may hold a pointer into instrument state, so
    // every worker must be joined before close_all() destroys that state
    // (the 139-at-exit was a worker touching a freed instrument
    // mid-teardown). Stores are still open here, so a finishing worker's
    // last metrics writes land safely.
    caliper_host::host_job_system().cancel_all_and_join();
    loader_->close_all();
    caliper_host::set_dock_hint_sink(nullptr, nullptr);
    // An attached session's views go while the bridge still has the
    // renderer; the loop ended after rendering the last frame that drew
    // them. Quitting while attached, on any page, is a detach.
    live_.detach();
    note_live_events();   // "detached"
    // Instruments are torn down first (they may release bridge textures
    // while the renderer is still live); THEN drop the renderer from the
    // bridge before renderer teardown, so no bridge thunk touches a
    // destroyed renderer.
    caliper_host::services_set_renderer(nullptr);
    // Close the DuckDB stores NOW — leaving them to static destructors
    // races DuckDB's globals and aborts in malloc at exit.
    caliper_host::services_shutdown();
    caliper_host::mouse_latency_stop();
    renderer_->shutdown();
    // The blueprint page's textures were the renderer's to destroy; their
    // records go while the UI context still exists.
    blueprint_page_->shutdown();
    caliper_host::core_destroy_ui_context();
    if (window_) glfwDestroyWindow(window_);
    glfwTerminate();
}
