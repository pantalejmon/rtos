/*
 * stbtt_float.h — matematyka dla Tiny TTF (stb_truetype) na float zamiast double.
 *
 * FPU Cortex-M7 w STM32F746 liczy sprzętowo tylko pojedynczą precyzję (float).
 * Domyślnie stb_truetype woła sqrt/floor/ceil na double — te liczy biblioteka
 * programowo, kilkadziesiąt razy wolniej. Dołączane tylko do lv_tiny_ttf.c
 * (gui/CMakeLists.txt, opcja -include), zanim stb_truetype zdefiniuje swoje.
 */
#ifndef STBTT_FLOAT_H
#define STBTT_FLOAT_H

#include <math.h>

#define STBTT_ifloor(x)    ((int)floorf(x))
#define STBTT_iceil(x)     ((int)ceilf(x))
#define STBTT_sqrt(x)      sqrtf(x)
#define STBTT_pow(x, y)    powf(x, y)
#define STBTT_fmod(x, y)   fmodf(x, y)
#define STBTT_cos(x)       cosf(x)
#define STBTT_acos(x)      acosf(x)
#define STBTT_fabs(x)      fabsf(x)

#endif /* STBTT_FLOAT_H */
