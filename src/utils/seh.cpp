#include "utils/seh.h"

#include <windows.h>

namespace rr {

bool GuardedCall(GuardedFn fn, void* context, unsigned long* exceptionCode) {
    __try {
        fn(context);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (exceptionCode) *exceptionCode = GetExceptionCode();
        return false;
    }
}

} // namespace rr
