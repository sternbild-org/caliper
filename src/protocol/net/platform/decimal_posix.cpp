#include "protocol/net/platform/decimal.h"

#include <locale.h>
#include <stdlib.h>
#if __has_include(<xlocale.h>)
// Some C libraries declare strtod_l only in the extended locale header.
#include <xlocale.h>
#endif

namespace caliper_net {

double strtod_c(const char* text, char** end) {
    static const locale_t locale = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    return strtod_l(text, end, locale);
}

}
