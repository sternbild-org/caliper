#include "platform/producer.h"
#include <dlfcn.h>
#include <filesystem>
#include <type_traits>
#include <vector>

namespace caliper::detail {
namespace { void producer_loader_anchor() {} }

bool resolve_producer(ProducerApi& result, std::string* err_out) {
    std::vector<std::string> candidates;
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&producer_loader_anchor), &info) && info.dli_fname) {
        std::filesystem::path self_dir = std::filesystem::path(info.dli_fname).parent_path();
        candidates.push_back((self_dir / "libcaliper_producer.dylib").string());
        candidates.push_back((self_dir / "cpp" / "libcaliper_producer.dylib").string());
        candidates.push_back((self_dir.parent_path() / "lib" / "libcaliper_producer.dylib").string());
        candidates.push_back((self_dir.parent_path() / "cpp" / "libcaliper_producer.dylib").string());
    }
    candidates.emplace_back("libcaliper_producer.dylib");

    void* handle = nullptr;
    std::string last_err;
    for (const std::string& path : candidates) {
        handle = dlopen(path.c_str(), RTLD_LAZY | RTLD_LOCAL);
        if (handle) break;
        const char* e = dlerror();
        if (e) last_err = e;
    }
    if (!handle) {
        if (err_out) *err_out = "Unable to load libcaliper_producer.dylib: " + last_err;
        return false;
    }

    auto sym = [&](const char* name, auto& fn) -> bool {
        void* p = dlsym(handle, name);
        if (!p) {
            if (err_out) *err_out = std::string("Missing symbol in libcaliper_producer.dylib: ") + name;
            return false;
        }
        fn = reinterpret_cast<std::decay_t<decltype(fn)>>(p);
        return true;
    };

    ProducerApi api{};
    api.lib = handle;
    const bool ok = sym("caliper_producer_abi_version", api.abi_version) &&
                    sym("caliper_producer_create", api.create) &&
                    sym("caliper_producer_import", api.import_tensor) &&
                    sym("caliper_producer_release", api.release) &&
                    sym("caliper_producer_compile", api.compile) &&
                    sym("caliper_producer_prepare", api.prepare) &&
                    sym("caliper_producer_rebind", api.rebind) &&
                    sym("caliper_producer_run", api.run) &&
                    sym("caliper_producer_read_output", api.read_output) &&
                    sym("caliper_producer_set_params", api.set_params) &&
                    sym("caliper_producer_read_status", api.read_status) &&
                    sym("caliper_producer_remove", api.remove) &&
                    sym("caliper_producer_destroy", api.destroy) &&
                    sym("caliper_producer_reaping", api.reaping) &&
                    sym("caliper_producer_error_free", api.error_free) &&
                    sym("caliper_producer_compile_derive", api.compile_derive) &&
                    sym("caliper_producer_read_resource", api.read_resource) &&
                    sym("caliper_producer_buffer_contents", api.buffer_contents) &&
                    sym("caliper_producer_buffer_length", api.buffer_length);
    if (!ok) {
        dlclose(handle);
        return false;
    }
    if (api.abi_version() != CALIPER_PRODUCER_ABI_VERSION) {
        dlclose(handle);
        if (err_out) *err_out = "libcaliper_producer.dylib ABI version mismatch";
        return false;
    }
    result = api;
    return true;
}
}
