//////////////////////////////////////////////////////////////////////

#include "gerber_error.h"

namespace gerber_lib
{
    //////////////////////////////////////////////////////////////////////

    char const *get_error_text(gerber_error_code error_code)
    {
        switch(error_code) {
        case ok:
            return "ok";
#undef GERBER_ERROR_CODES
#undef GERBER_ERROR_CODE
#define GERBER_ERROR_CODE(a) case error_##a: return #a;
#include "gerber_error_codes.h"
            GERBER_ERROR_CODES
        default:
            return "?";
        }
    }
}    // namespace gerber_lib
