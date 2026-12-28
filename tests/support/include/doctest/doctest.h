// doctest with the text of a char pointer in each message and in each failed assertion.
//
// The library casts such a pointer to `const volatile void*`, and a stream before C++23 prints that type as the
// bool 1. DOCTEST_CONFIG_TREAT_CHAR_STAR_AS_STRING gives the text too, but it also puts quotation marks around each
// literal of a message and compares two pointers by their text.
//
// caliper_fetch_doctest() puts this folder before the folders of the library. Thus each source of a test program has
// the same specialization. The library supports a second include that adds its implementation, thus only the
// specialization has a guard.
#include <doctest.h>

#ifndef CALIPER_DOCTEST_CHAR_POINTER
#define CALIPER_DOCTEST_CHAR_POINTER

namespace doctest {

template <>
struct StringMaker<const char*> {
    static String convert(const char* text) { return text ? String(text) : toString(nullptr); }
};

template <>
struct StringMaker<char*> : StringMaker<const char*> {};

} // namespace doctest

#endif // CALIPER_DOCTEST_CHAR_POINTER
