#ifndef RR_COMPAT_HLSLI
#define RR_COMPAT_HLSLI
// Lets a header be compiled both by fxc (HLSL) and by the C++ compiler.
// Shared headers wrap their content in RR_NAMESPACE_BEGIN / RR_NAMESPACE_END and use RR_FN / RR_INOUT.

#ifdef __cplusplus
#include "utils/hlsl_types.h"
#define RR_FN inline
#define RR_INOUT(T) T&
#define RR_OUT(T) T&
#define RR_CONST static constexpr
#define RR_NAMESPACE_BEGIN namespace rr::hlsl {
#define RR_NAMESPACE_END }
#else
#define RR_FN
#define RR_INOUT(T) inout T
#define RR_OUT(T) out T
#define RR_CONST static const
#define RR_NAMESPACE_BEGIN
#define RR_NAMESPACE_END
#endif

#endif
