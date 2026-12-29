// Use the same byte folding for the command and the candidate fields.
#include "app/pages/landing_filter.h"

#include <cctype>

namespace caliper_host {
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

}  // namespace

std::vector<std::string> split_filter_terms(const std::string& command) {
    std::vector<std::string> terms;
    const std::string needle = lower(command);
    size_t i = 0;
    while (i < needle.size()) {
        while (i < needle.size() && std::isspace((unsigned char)needle[i])) ++i;
        size_t j = i;
        while (j < needle.size() && !std::isspace((unsigned char)needle[j])) ++j;
        if (j > i) terms.push_back(needle.substr(i, j - i));
        i = j;
    }
    return terms;
}

bool matches_filter_terms(const std::vector<std::string>& terms, const std::string& fields) {
    const std::string hay = lower(fields);
    for (const auto& term : terms)
        if (hay.find(term) == std::string::npos) return false;
    return true;
}

}  // namespace caliper_host
