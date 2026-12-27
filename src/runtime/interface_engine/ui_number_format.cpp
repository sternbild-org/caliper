// Both argument types use the same flags, width and precision rules.
#include "runtime/interface_engine/ui_number_format.h"

#include <cstddef>
#include <string_view>

namespace caliper_ui {
namespace {

bool valid_format(std::string_view fmt, std::string_view conversions) {
    constexpr std::size_t kMaxFormatBytes = 32;
    if (fmt.size() > kMaxFormatBytes)
        return false;
    if (fmt.find('\0') != std::string_view::npos)
        return false;

    int count = 0;
    std::size_t i = 0;
    while (i < fmt.size()) {
        if (fmt[i] != '%') {
            ++i;
            continue;
        }
        if (i + 1 >= fmt.size())
            return false;
        if (fmt[i + 1] == '%') {
            i += 2;
            continue;
        }

        ++count;
        if (count > 1)
            return false;
        ++i;

        // Flags: [-+ #0]*
        while (i < fmt.size() &&
               (fmt[i] == '-' || fmt[i] == '+' || fmt[i] == ' ' || fmt[i] == '#' || fmt[i] == '0')) {
            ++i;
        }

        // Optional width: [0-9]{0,2}
        int width_digits = 0;
        while (i < fmt.size() && fmt[i] >= '0' && fmt[i] <= '9') {
            ++width_digits;
            if (width_digits > 2)
                return false;
            ++i;
        }

        // Optional precision: (\.[0-9]{1,2})?
        if (i < fmt.size() && fmt[i] == '.') {
            ++i;
            int prec_digits = 0;
            while (i < fmt.size() && fmt[i] >= '0' && fmt[i] <= '9') {
                ++prec_digits;
                if (prec_digits > 2)
                    return false;
                ++i;
            }
            if (prec_digits == 0)
                return false;
        }

        if (i >= fmt.size() || conversions.find(fmt[i]) == std::string_view::npos)
            return false;
        ++i;
    }

    return true;
}

}  // namespace

bool validate_ui_numeric_format(std::string_view fmt) {
    return valid_format(fmt, "fFeEgG");
}

bool validate_ui_int_format(std::string_view fmt) {
    return valid_format(fmt, "di");
}

}  // namespace caliper_ui
