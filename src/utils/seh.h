#pragma once
// Structured-exception guard for code running inside game hooks: an access violation in plugin code must
// disable the failing subsystem, not crash Euro Truck Simulator 2.

#include <type_traits>

namespace rr {

using GuardedFn = void (*)(void* context);

// Runs fn(context) under __try/__except. Returns false when a structured exception was caught; the exception
// code is written to *exceptionCode. C++ exceptions are caught too (they surface as SEH code 0xE06D7363).
bool GuardedCall(GuardedFn fn, void* context, unsigned long* exceptionCode = nullptr);

// Convenience for lambdas: GuardedInvoke([&]{ ... });
template <class F>
bool GuardedInvoke(F&& f, unsigned long* exceptionCode = nullptr) {
    using Fn = std::remove_reference_t<F>;
    return GuardedCall([](void* ctx) { (*static_cast<Fn*>(ctx))(); }, const_cast<void*>(static_cast<const void*>(&f)), exceptionCode);
}

} // namespace rr
