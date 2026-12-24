#ifndef TESSERA_DETAIL_CONFIG_HPP
#define TESSERA_DETAIL_CONFIG_HPP

// Inlining policy for the lookup path.
//
// The short-string hash and the key comparison are force-inlined into every
// lookup.  The medium/long string paths and their dispatcher are deliberately
// kept out of the per-lookup instruction stream: short-key lookups never take
// the medium path, so inlining it there would only grow the hot code.

#if defined(_MSC_VER)
#define TESSERA_DETAIL_FORCE_INLINE __forceinline
#define TESSERA_DETAIL_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define TESSERA_DETAIL_FORCE_INLINE inline __attribute__((always_inline))
#define TESSERA_DETAIL_NOINLINE __attribute__((noinline))
#else
#define TESSERA_DETAIL_FORCE_INLINE inline
#define TESSERA_DETAIL_NOINLINE
#endif

#endif // TESSERA_DETAIL_CONFIG_HPP
