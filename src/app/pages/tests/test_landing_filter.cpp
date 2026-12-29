// Check command terms across the fields of one start screen row.
#include "app/pages/landing_filter.h"

#include <doctest/doctest.h>

using caliper_host::matches_filter_terms;
using caliper_host::split_filter_terms;

TEST_CASE("a start screen row must contain every term in any field") {
    const auto terms = split_filter_terms("  trAIN\tEMB  ");
    CHECK(matches_filter_terms(terms, "Embedding\ntrain-1"));
    CHECK_FALSE(matches_filter_terms(terms, "Embedding\nrun-1"));
    CHECK_FALSE(matches_filter_terms(split_filter_terms("ab"), "a\nb"));
}

TEST_CASE("a blank start screen command matches an empty row") {
    const auto terms = split_filter_terms(" \t\n");
    CHECK(terms.empty());
    CHECK(matches_filter_terms(terms, ""));
}
