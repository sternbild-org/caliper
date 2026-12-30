// Exercise list selection, sort changes and action requests without a loader.
#include "app/pages/landing_instrument_model.h"

#include <doctest/doctest.h>

TEST_CASE("the instrument list resolves a pending selection and reports each sort change once") {
    LandingInstrumentModel instruments;
    instruments.request_selection(2);
    CHECK(instruments.selected_index() == 2);
    instruments.resolve_selection(nullptr);
    CHECK(instruments.selected_index() == -1);
    CHECK_FALSE(instruments.set_sort(LandingInstrumentModel::kTag, false));
    CHECK(instruments.set_sort(LandingInstrumentModel::kName, true));
    CHECK_FALSE(instruments.set_sort(LandingInstrumentModel::kName, true));

    instruments.request_restart(1);
    instruments.request_launch(2);
    CHECK(instruments.take_launch() == 2);
    CHECK(instruments.take_launch() == -1);
    CHECK(instruments.take_restart() == 1);
    CHECK(instruments.take_restart() == -1);
}
