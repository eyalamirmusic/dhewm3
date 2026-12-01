// this source file includes the implementation of stb_vorbis
// having it in a separate source file allows optimizing it in debug builds (for faster load times)
// without hurting the debugability of the source files it's used in

// (I'm doing this instead of renaming stb_vorbis.h to stb_vorbis.c so the configuration
//  like STB_VORBIS_BIG_ENDIAN etc can be done here in code)

#if D3_IS_BIG_ENDIAN
  #define STB_VORBIS_BIG_ENDIAN
#endif
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API // we're using the pulldata API
#if defined(_MSC_VER) && defined(__clang__)
  // stb_vorbis takes a bare __forceinline for anything with _MSC_VER, which in C
  // gives its helpers external linkage while they read static tables - clang-cl
  // warns about that (-Wstatic-in-inline). Use what it gives clang everywhere else.
  #define STB_FORCEINLINE static __inline __attribute__((always_inline))
#endif
#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Wtautological-compare"
#endif
#include "stb_vorbis.h"
#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic pop
#endif
