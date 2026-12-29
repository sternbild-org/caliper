// BuilderImport keeps the file reply, its sources, loader names and refusals on the frame thread.
#pragma once

#include "app/builder/builder_pane.h"

#include <future>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace caliper_host {

class BuilderImport {
public:
    struct Reply {
        bool ok;
        caliper_builder::Error error;
    };

    void clear_refusals() { refused_.clear(); }
    void start(std::future<caliper_builder::CommandResult> reply);
    bool pending() const { return request_.has_value(); }
    std::optional<Reply> finish();

    const std::vector<std::string>& fresh() const { return fresh_; }
    const std::vector<BuilderPane::Refused>& refused() const { return refused_; }
    std::string loader(const std::string& catalog) const;
    std::vector<std::string> catalog(const std::string& loader) const;

private:
    std::optional<std::future<caliper_builder::CommandResult>> request_;
    std::vector<std::string> fresh_;
    std::map<std::string, std::string> loaders_;
    std::vector<BuilderPane::Refused> refused_;
};

}  // namespace caliper_host
