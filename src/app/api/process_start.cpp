#include "app/api/process_start.h"
#include "core/command_keys.gen.h"
#include "app/api/app_api.h"
#include "protocol/caliper_codes.gen.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "protocol/net/json.h"

namespace caliper_host {

namespace cmd = caliper_builder::cmd;

std::string launch_pending_json(const std::string& id, const std::string& version, const std::string& status,
                                const std::string& note) {
    caliper_net::Json j = caliper_net::Json::object();
    j.set(cmd::AppLaunchResult::kId, id);
    j.set(cmd::AppLaunchResult::kVersion, version);
    j.set(cmd::AppLaunchResult::kStatus, status);
    j.set(cmd::AppLaunchResult::kAlreadyOpen, false);
    j.set(cmd::AppLaunchResult::kNote, note);
    return j.dump();
}

std::string launched_json(const std::string& id, const std::string& version, bool already_open) {
    caliper_net::Json j = caliper_net::Json::object();
    j.set(cmd::AppLaunchResult::kId, id);
    j.set(cmd::AppLaunchResult::kVersion, version);
    j.set(cmd::AppLaunchResult::kStatus, "ACTIVE");
    j.set(cmd::AppLaunchResult::kAlreadyOpen, already_open);
    return j.dump();
}

std::optional<std::string> started_library(const InstrumentEntry& entry, bool on_page) {
    const bool already_open = on_page && entry.status == InstrumentStatus::Active;
    const bool can_start = entry.status == InstrumentStatus::Ready || entry.process_fault;
    if (entry.manifest.kind == InstrumentKind::Blueprint || already_open || !can_start) return std::nullopt;
    return entry.dylib_path;
}

LaunchOutcome launch_library(const InstrumentLoader& loader, int index, bool on_page,
                             const std::function<std::optional<bool>()>& open_page) {
    const InstrumentEntry& entry = loader.at(index);
    const auto& id = entry.manifest.id;
    const auto& version = entry.manifest.version;
    const bool already_open = on_page && entry.status == InstrumentStatus::Active;
    if (!already_open) {
        if (!started_library(entry, on_page)) {
            return {409, id + " cannot be launched (" + instrument_status_word(entry.status) + "): " + entry.status_text,
                    entry.refusal_code.empty() ? caliper_codes::kAppLaunchRefused : entry.refusal_code};
        }
        if ((entry.process_fault && entry.process && !entry.process->reaped()) ||
            loader.has_closing_catalog_entry(entry))
            return {409, "The previous instrument process is still closing.", caliper_codes::kAppLaunchRefused};
        const auto opened = open_page();
        if (!opened)
            return {200, launch_pending_json(id, version, "PENDING", "Waiting for instrument cleanup."), ""};
        if (!*opened)
            return {409, id + " failed to launch: " + entry.status_text, caliper_codes::kAppLaunchFailed};
    }
    if (entry.process && entry.process->waiting())
        return {200, launch_pending_json(id, version, "PENDING", "The app is waiting for an instrument frame."), ""};
    return {200, launched_json(id, version, already_open), ""};
}

} // namespace caliper_host
