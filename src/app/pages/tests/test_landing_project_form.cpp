// Use a chooser callback with no native dialog.
#include "app/pages/landing_project_form.h"

#include "app/pages/landing_recent_model.h"
#include "app/platform/folder_picker.h"

#include <doctest/doctest.h>

#include <functional>
#include <string>

TEST_CASE("a late folder answer cannot replace the result of a later project request") {
    LandingRecentModel projects;
    LandingProjectForm form;
    std::function<void(const std::string&)> answer;
    auto choose = [&](const caliper_host::FolderRequest&, auto done) { answer = done; };
    form.request_folder(choose, LandingProjectForm::FolderFor::location, {});
    REQUIRE(answer);
    const auto first = answer;
    REQUIRE(form.choose_folder("first"));
    if (auto folder = form.take_folder_answer()) projects.request_open(*folder);
    CHECK(form.location() == "first");

    form.request_folder(choose, LandingProjectForm::FolderFor::location, {});
    first("late");
    if (auto folder = form.take_folder_answer()) projects.request_open(*folder);
    CHECK(form.waiting());
    CHECK(form.location() == "first");
    answer("second");
    if (auto folder = form.take_folder_answer()) projects.request_open(*folder);
    CHECK_FALSE(form.waiting());
    CHECK(form.location() == "second");
    CHECK(projects.take_open().empty());
}
