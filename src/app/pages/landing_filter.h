// Match every command term against the text of a start screen row.
// The caller supplies the fields in display order. An empty filter matches every row.
#pragma once

#include <string>
#include <vector>

namespace caliper_host {

std::vector<std::string> split_filter_terms(const std::string& command);
bool matches_filter_terms(const std::vector<std::string>& terms, const std::string& fields);

}  // namespace caliper_host
