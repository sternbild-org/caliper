#include "protocol/net/platform/decimal.h"

#include <locale.h>
#include <stdlib.h>

namespace caliper_net {

double strtod_c(const char* text, char** end) {
    static const _locale_t locale = _create_locale(LC_NUMERIC, "C");
    return _strtod_l(text, end, locale);
}

}
