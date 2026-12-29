// A reader can check a decoded document or one field with the same schema.
#include "core/commands/checked_input.h"
#include "core/commands/input_rows.gen.h"
#include "protocol/caliper_codes.gen.h"

#include <doctest/doctest.h>

TEST_CASE("a field check preserves the validator's path and the reader's refusal code") {
    namespace manifest = caliper_builder::inputs::instrument_manifest;
    const auto& input = manifest::schema();
    // The data stamp reserves zero for an absent schema.
    CHECK(input.check("", {{"data", {{"schema", 1}}}}).ok());
    const auto document = input.check("", {{"data", {{"schema", 0}}}});
    CHECK(document.where == "instrument_manifest.data.schema");
    const auto field = input.check(manifest::kDataSchema, 0);
    CHECK(field.code == caliper_codes::kInstrumentBadManifest);
    CHECK(field.where == "data.schema");
    CHECK(field.message == "data.schema must be at least 1.");
    CHECK(input.check("data.missing", 1).code == caliper_codes::kCommandBadSchema);
}

TEST_CASE("a faulty input declaration keeps the schema error code") {
    for (const auto* text : {"{", R"({"type":"invalid"})"}) {
        const caliper_builder::InputSchema input("manifest", caliper_codes::kInstrumentBadManifest, text);
        CHECK(input.check("", 1).code == caliper_codes::kCommandBadSchema);
    }
}
