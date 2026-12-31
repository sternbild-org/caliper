// The worker only sees the copied inputs and the device's private factory.
#include "runtime/draw/scene_compiler.h"

#include "compute/programs/sandbox.h"
#include "protocol/base/load_log.h"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

namespace caliper_draw {
namespace gfx = caliper_gfx;

SceneFactory scene_compile_factory(gfx::Backend& backend) {
    auto factory = backend.program_factory();
    if (!factory) return {};
    return {
        [](const auto&, const auto& translate) {
            caliper_load::Span span{"shader.translate", "scene"};
            return translate();
        },
        [factory](const auto& desc, auto& error) { return factory->program(desc, error); },
        [factory](const auto& desc, const auto& program, auto& error) { return factory->render(desc, program, error); },
        [factory](const auto& desc, const auto& program, auto& error) { return factory->compute(desc, program, error); }
    };
}

struct SceneCompile::State {
    std::mutex mutex;
    std::condition_variable changed;
    std::shared_ptr<const SceneResult> ready;

    void publish(std::shared_ptr<const SceneResult> result) {
        std::lock_guard lock(mutex);
        ready = std::move(result);
        changed.notify_all();
    }
};

std::shared_ptr<const SceneResult> SceneCompile::result() const {
    std::lock_guard lock(state_->mutex);
    return state_->ready;
}

void SceneCompile::wait() const {
    std::unique_lock lock(state_->mutex);
    state_->changed.wait(lock, [&] { return bool(state_->ready); });
}

struct SceneCompiler::Impl {
    SceneFactory factory;
    std::function<void()> notify;
    std::mutex mutex;
    std::condition_variable changed;
    bool stopped = false;
    struct Work {
        std::weak_ptr<SceneCompile> ticket;
        Build build;
    };
    std::deque<Work> queue;
    std::map<std::string, std::weak_ptr<SceneCompile>> requests;
    std::thread worker;

    void run() {
        for (;;) {
            Work work;
            {
                std::unique_lock lock(mutex);
                changed.wait(lock, [&] { return stopped || !queue.empty(); });
                if (stopped) return;
                work = std::move(queue.front());
                queue.pop_front();
            }
            if (work.ticket.expired()) continue;
            auto result = std::make_shared<SceneResult>(work.build(factory));
            {
                std::lock_guard lock(mutex);
                if (stopped) return;
                auto ticket = work.ticket.lock();
                if (!ticket) continue;
                ticket->state_->publish(std::move(result));
            }
            if (notify) notify();
        }
    }
};

SceneCompiler::SceneCompiler(SceneFactory factory, std::function<void()> notify)
    : impl_(std::make_unique<Impl>()) {
    impl_->factory = std::move(factory);
    impl_->notify = std::move(notify);
    impl_->worker = std::thread([this] { impl_->run(); });
}

SceneCompiler::~SceneCompiler() {
    device_lost();
    join();
}

SceneTicket SceneCompiler::request(std::string key, Build build) {
    auto& m = *impl_;
    std::lock_guard lock(m.mutex);
    if (m.stopped) return {};
    // Dropping the last view also removes a queued build and its copies on the next request.
    for (auto it = m.requests.begin(); it != m.requests.end();) {
        if (it->second.expired()) it = m.requests.erase(it);
        else ++it;
    }
    m.queue.erase(std::remove_if(m.queue.begin(), m.queue.end(),
                                  [](const auto& w) { return w.ticket.expired(); }), m.queue.end());
    auto& entry = m.requests[std::move(key)];
    if (auto other = entry.lock()) return other;
    auto ticket = std::make_shared<SceneCompile>();
    ticket->state_ = std::make_shared<SceneCompile::State>();
    entry = ticket;
    m.queue.push_back({ticket, std::move(build)});
    m.changed.notify_one();
    return ticket;
}

SceneTicket SceneCompiler::generated(const gfx::ProgramDesc& program) {
    return request(std::string("generated/") + program.label, [program](const SceneFactory& factory) {
        SceneResult result;
        auto& pass = result.passes.emplace_back();
        auto& error = result.error;
        pass.program = factory.program(program, error.message);
        if (pass.program.object)
            pass.pipelines[0] = factory.compute({{}, program.entries[0].name, program.label},
                                                pass.program, error.message);
        if (!pass.pipelines[0].object) error.code = caliper_builder::programs::kProgramLayerRefused;
        return result;
    });
}

void SceneCompiler::device_lost() {
    auto& m = *impl_;
    std::lock_guard lock(m.mutex);
    if (m.stopped) return;
    m.stopped = true;
    m.queue.clear();
    auto loss = std::make_shared<SceneResult>();
    loss->error = {caliper_builder::programs::kProgramLayerRefused, "The graphics device closed.", {}};
    for (auto& [key, weak] : m.requests)
        if (auto ticket = weak.lock()) ticket->state_->publish(loss);
    m.requests.clear();
    m.changed.notify_all();
}

void SceneCompiler::join() {
    if (impl_->worker.joinable()) impl_->worker.join();
}

SceneCompiler* scene_compiler(gfx::Backend& backend) {
    if (backend.compiler) return static_cast<SceneCompiler*>(backend.compiler.get());
    const auto device = backend.compile_device();
    if (!device) return nullptr;
    static std::mutex mutex;
    static std::map<const void*, std::weak_ptr<SceneCompiler>> devices;
    std::lock_guard lock(mutex);
    for (auto it = devices.begin(); it != devices.end();) {
        if (it->second.expired()) it = devices.erase(it);
        else ++it;
    }
    auto& weak = devices[device];
    auto service = weak.lock();
    if (!service) {
        service = std::make_shared<SceneCompiler>(scene_compile_factory(backend));
        weak = service;
    }
    backend.compiler = service;
    return service.get();
}

}  // namespace caliper_draw
