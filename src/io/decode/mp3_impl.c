/* the one TU that actually compiles minimp3.h's implementation --
 * mp3.c #includes minimp3.h too, but only gets its declarations
 * (minimp3.h's own include guard around the impl section is
 * `#if defined(MINIMP3_IMPLEMENTATION) && ...`, which only this file
 * defines). Kept as its own translation unit, not folded into mp3.c, so
 * mp3.c's warning posture isn't coupled to a vendored header's -- same
 * split stb_image_impl.c already uses for vendor/stb/stb_image.h. */

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif

#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
