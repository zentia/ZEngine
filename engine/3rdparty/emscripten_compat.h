#pragma once

// Emscripten clang does not implicitly provide the declarations these puerts
// headers rely on: PString.h calls malloc/free, TypeInfo.hpp uses
// std::is_fundamental. Included via -include for the PuertsCore target only,
// so libc++'s swap() does not become ambiguous with EASTL's global swap.
#include <stdlib.h>

#ifdef __cplusplus
#include <type_traits>
#endif
