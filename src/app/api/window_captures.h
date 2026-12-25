#pragma once
// ============================================================================
// window_captures.h: Caliper API's GET /v0/capture.png in the app's window
// (application/frame_loop.cpp). The API hands the frame thread a Capture call at the start of a
// frame; here it waits for the renderer's read-back of a presented frame
// (HostRenderer::window_capture_request / window_capture_poll):
//
//   before_frame()  before new_frame(): the calls that wait arm a read-back of
//                   the frame about to be drawn, unless one is in flight (they
//                   then wait for the next one);
//   after_frame()   after render(): a finished read-back answers every call it
//                   serves, with the frame's pixels at the framebuffer's size.
//                   It returns the calls that no frame has drawn yet.
//
// The frame loop never waits. The copy completes on the GPU and a later frame
// picks it up. The API's own deadline (504 after frame_timeout_ms) ends only a
// call that no frame draws, for example while the window has no drawable. A
// renderer that cannot read its window back answers 501. Header-only.
// ============================================================================
#include "app/api/command_gateway.h"
#include "runtime/renderer/host_renderer.h"

#include <deque>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace caliper_host {

class WindowCaptures {
public:
    using Done = std::function<void(uint64_t ticket, uint32_t w, uint32_t h, std::vector<uint8_t> rgba)>;
    using Fail = std::function<void(uint64_t ticket, int status, const std::string& message)>;

    // The answer to a capture when the renderer cannot read its window back.
    static std::string unsupported(const char* renderer_name) {
        return std::string("the ") + renderer_name +
               " renderer cannot read the window's frame back; start the app windowless with "
               "caliper shot --api to capture its frame";
    }

    // A Capture call taken this frame.
    void add(uint64_t ticket, caliper_api::CaptureContent content) { waiting_.push_back({ticket, content}); }
    bool serves(uint64_t ticket) const {
        return std::find(serving_.begin(), serving_.end(), ticket) != serving_.end();
    }
    bool page_only() const { return !serving_.empty() && content_ == caliper_api::CaptureContent::page; }
    // Calls not answered yet.
    size_t pending() const { return waiting_.size() + serving_.size(); }

    void before_frame(HostRenderer& r, const Fail& fail, HostRenderer::PageDraw page,
                      std::function<void()> selected = {}) {
        if (waiting_.empty() || !serving_.empty()) return;
        const bool restricted = waiting_.front().content == caliper_api::CaptureContent::page;
        if (!restricted) page = {};
        if (selected && (!restricted || page)) {
            page = [page = std::move(page), selected = std::move(selected)] {
                selected();
                return page ? page() : nullptr;
            };
        }
        if ((restricted && !page) || !r.window_capture_request(std::move(page))) {
            for (const auto& t : waiting_) fail(t.id, 501, unsupported(r.name()));
            waiting_.clear();
            return;
        }
        // A readback serves only adjacent requests for the same image.
        content_ = waiting_.front().content;
        while (!waiting_.empty() && waiting_.front().content == content_) {
            serving_.push_back(waiting_.front().id);
            waiting_.pop_front();
        }
    }

    std::vector<uint64_t> after_frame(HostRenderer& r, const Done& done, const Fail& fail) {
        std::vector<uint64_t> undrawn;
        for (const auto& t : waiting_) undrawn.push_back(t.id);
        if (serving_.empty()) return undrawn;
        std::vector<uint8_t> px;
        int w = 0, h = 0;
        const HostRenderer::WindowCapture got = r.window_capture_poll(&px, &w, &h);
        if (got == HostRenderer::WindowCapture::Pending) return undrawn;
        if (got == HostRenderer::WindowCapture::Armed) {
            undrawn.insert(undrawn.end(), serving_.begin(), serving_.end());
            return undrawn;
        }
        std::vector<uint64_t> served;
        served.swap(serving_);
        if (got != HostRenderer::WindowCapture::Ready || w <= 0 || h <= 0 ||
            px.size() != (size_t)w * (size_t)h * 4) {
            std::string why;
            if (got == HostRenderer::WindowCapture::Failed) why = r.window_capture_failure();
            else if (got == HostRenderer::WindowCapture::None) why = "no read-back was in flight";
            else why = "the read-back held " + std::to_string(px.size()) + " bytes for " + std::to_string(w) + "x" +
                       std::to_string(h);
            for (uint64_t t : served)
                fail(t, 500, std::string("could not read the window's frame back from the ") + r.name() +
                                 " renderer" + (why.empty() ? std::string() : ": " + why));
            return undrawn;
        }
        for (size_t i = 0; i < served.size(); ++i)
            done(served[i], (uint32_t)w, (uint32_t)h, i + 1 == served.size() ? std::move(px) : px);
        return undrawn;
    }

private:
    struct Request {
        uint64_t id;
        caliper_api::CaptureContent content;
    };
    std::deque<Request> waiting_;
    caliper_api::CaptureContent content_ = caliper_api::CaptureContent::page;
    std::vector<uint64_t> serving_;   // served by the read-back in flight
};

}  // namespace caliper_host
