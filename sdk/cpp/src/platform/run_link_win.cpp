#include "platform/run_link.h"
#include <windows.h>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <thread>

namespace caliper::detail {
namespace fs = std::filesystem;
std::string read_env_var(const char* name) {
    char* value = nullptr;
    size_t len = 0;
    if (_dupenv_s(&value, &len, name) != 0 || !value) return {};
    std::string out(value);
    std::free(value);
    return out;
}

LinkResult publish_link(const fs::path& tmp, const fs::path& target, const std::string& content,
                        std::string* err) {
    std::error_code ec;
    if (fs::exists(tmp, ec)) return LinkResult::collision;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (err) *err = "could not open temporary file " + tmp.u8string();
            return LinkResult::failed;
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            fs::remove(tmp, ec);
            if (err) *err = "failed writing temporary file " + tmp.u8string();
            return LinkResult::failed;
        }
    }
    const std::wstring tmp_w = tmp.wstring();
    const std::wstring target_w = target.wstring();
    bool moved = false;
    // A reader without FILE_SHARE_DELETE can temporarily prevent replacement.
    for (int retry = 0; retry < 5; ++retry) {
        if (MoveFileExW(tmp_w.c_str(), target_w.c_str(), MOVEFILE_REPLACE_EXISTING) != 0) {
            moved = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!moved) {
        fs::remove(tmp, ec);
        if (err) *err = "failed replacing " + target.u8string();
        return LinkResult::failed;
    }
    return LinkResult::published;
}
}
