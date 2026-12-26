// The embed log callback and the render thread write to the same ring.
#include "log_ring.h"

#include <cstdio>
#include <cstring>
#include <utility>

namespace caliper_py {

LogRing::LogRing(const char* echo) : echo_(echo && *echo && std::strcmp(echo, "0") != 0) {}

void LogRing::receive(void* data, int level, const char* msg) {
    static_cast<LogRing*>(data)->push(level, msg);
}

void LogRing::push(int level, const char* msg) {
    static const char* kTag[] = {"debug", "info", "warn", "error"};
    std::string s = std::string(kTag[(level >= 0 && level <= 3) ? level : 1]) + ": " +
                    (msg ? msg : "");
    if (echo_) std::fprintf(stderr, "[caliper] %s\n", s.c_str());
    std::lock_guard<std::mutex> lk(mu_);
    lines_.push_back(std::move(s));
    while (lines_.size() > kCapacity) lines_.pop_front();
}

std::vector<std::string> LogRing::lines() const {
    std::lock_guard<std::mutex> lk(mu_);
    return {lines_.begin(), lines_.end()};
}

std::string LogRing::last() const {
    std::lock_guard<std::mutex> lk(mu_);
    return lines_.empty() ? std::string() : lines_.back();
}

}  // namespace caliper_py
