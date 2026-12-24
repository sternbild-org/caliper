#include "core/platform/crash_guard.h"
#include "core/platform/fault_text.h"
#include <cstring>
#include <exception>

namespace caliper_host {
namespace {
constexpr const char* kSehPrefix = "SEH exception 0x";
constexpr size_t kSehDigits = 8;   // %08lX of a 32-bit exception code
constexpr const char* kCxxText = "C++ exception";

bool ends_with(const std::string& s, const char* tail) {
    const size_t n = std::strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}
} // namespace

FaultKind fault_kind_of(const std::string& fault) {
    if (fault.empty()) return FaultKind::None;
    // A signal's text always ends the reason, whatever came before it (a job
    // label may say anything), so a match there is a signal however much of
    // the rest reads like an exception.
    for (const char* t : kSignalTexts)
        if (ends_with(fault, t)) return FaultKind::Signal;
    const size_t seh = std::strlen(kSehPrefix) + kSehDigits;
    if (fault.size() >= seh &&
        fault.compare(fault.size() - seh, std::strlen(kSehPrefix), kSehPrefix) == 0)
        return FaultKind::Signal;
    return fault.find(kCxxText) != std::string::npos ? FaultKind::Exception
                                                     : FaultKind::Signal;
}
} // namespace caliper_host
