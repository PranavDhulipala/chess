// A tiny shared library built in four versions, to prove that
// tools/abi_check.sh tells compatible changes from breaking ones (Linux only;
// tests/api/CMakeLists.txt builds it and runs the checks).
//
//   (none)              v1: the baseline
//   ABI_DEMO_ADD        v2: adds a function                   -> compatible
//   ABI_DEMO_REMOVE     v2: removes a function                -> breaking
//   ABI_DEMO_SIGNATURE  v2: changes a parameter type          -> breaking
//                           (int -> long: same source for most callers,
//                           but a different mangled name)

#define ABI_DEMO_API __attribute__((visibility("default")))

namespace abi_demo {

ABI_DEMO_API int version() { return 1; }

#if defined(ABI_DEMO_SIGNATURE)
ABI_DEMO_API long scale(long x) { return 2 * x; }
#else
ABI_DEMO_API int scale(int x) { return 2 * x; }
#endif

#if !defined(ABI_DEMO_REMOVE)
ABI_DEMO_API int legacy(int x) { return x + 1; }
#endif

#if defined(ABI_DEMO_ADD)
ABI_DEMO_API int added_later(int x) { return x - 1; }
#endif

ABI_DEMO_API extern const int answer;
const int answer = 42;

}  // namespace abi_demo
