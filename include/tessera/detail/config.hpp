#ifndef TESSERA_DETAIL_CONFIG_HPP
#define TESSERA_DETAIL_CONFIG_HPP

// Inlining policy for the lookup path.  Tessera currently supports GCC only.
//
// The short-string hash and the key comparison are force-inlined into every
// lookup.  The medium/long string paths and their dispatcher are deliberately
// kept out of the per-lookup instruction stream: short-key lookups never take
// the medium path, so inlining it there would only grow the hot code.

#define TESSERA_DETAIL_FORCE_INLINE inline __attribute__((always_inline))
#define TESSERA_DETAIL_NOINLINE __attribute__((noinline))

#endif // TESSERA_DETAIL_CONFIG_HPP
