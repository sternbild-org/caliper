#include "app/pages/tests/recent_support.h"

TEST_CASE("new project: a drive prefix cannot leave the selected folder") {
    TempDir t("create");
    std::string folder, why;
    CHECK_FALSE(caliper_host::create_project_folder("D:Example", t.str(""), &folder, &why));
}
