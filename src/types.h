#ifndef ZELDA3_TYPES_H_
#define ZELDA3_TYPES_H_

#include <stdint.h>
#include <stdlib.h>
#include <stdbool.h>

// Build time config options
enum {
  kEnableLargeScreen = 1,
  // How much extra spacing to add on the sides. 112 fills the PSP's 480-pixel
  // width (256 + 2 * 112).
  kPpuExtraLeftRight = kEnableLargeScreen ? 112 : 0,
};

typedef uint8_t uint8;
typedef int8_t int8;
typedef uint16_t uint16;
typedef int16_t int16;
typedef uint32_t uint32;
typedef int32_t int32;
typedef uint64_t uint64;
typedef int64_t int64;
typedef unsigned int uint;

// SNES RAM and asset streams contain words at arbitrary byte offsets.
// Keep normal integer alignment for native structures and renderer buffers.
typedef uint16 Unaligned16 __attribute__((aligned(1), may_alias));
typedef uint32 Unaligned32 __attribute__((aligned(1), may_alias));

#define arraysize(x) sizeof(x)/sizeof(x[0])
#define sign8(x) ((x) & 0x80)
#define sign16(x) ((x) & 0x8000)
#define load24(x) ((*(Unaligned32*)&(x))&0xffffff)

#define countof(a) (sizeof(a)/sizeof(*(a)))
#define NORETURN
#define FORCEINLINE inline
#define NOINLINE

#ifdef PSP
// PHAT: PSP GU textures are faster as 16-bit ABGR1555. PPU colors use 5-bit
// channels natively, so the software renderer can write them directly.
typedef uint16_t ScreenPixel;
enum { kScreenPixelBytes = 2 };
static FORCEINLINE ScreenPixel PackRGBColor(uint32 rgb) {
  uint32 r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
  return (ScreenPixel)(0x8000 | (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10));
}
#else
typedef uint32_t ScreenPixel;
enum { kScreenPixelBytes = 4 };
static FORCEINLINE ScreenPixel PackRGBColor(uint32 rgb) { return rgb; }
#endif

#ifdef _DEBUG
#define kDebugFlag 1
#else
#define kDebugFlag 0
#endif

static FORCEINLINE uint16 abs16(uint16 t) { return sign16(t) ? -t : t; }
static FORCEINLINE uint8 abs8(uint8 t) { return sign8(t) ? -t : t; }
static FORCEINLINE int IntMin(int a, int b) { return a < b ? a : b; }
static FORCEINLINE int IntMax(int a, int b) { return a > b ? a : b; }
static FORCEINLINE uint UintMin(uint a, uint b) { return a < b ? a : b; }
static FORCEINLINE uint UintMax(uint a, uint b) { return a > b ? a : b; }

#define BYTE(x) (*(uint8*)&(x))
#define HIBYTE(x) (((uint8*)&(x))[1])
#define WORD(x) (*(Unaligned16*)&(x))
#define DWORD(x) (*(Unaligned32*)&(x))
#define XY(x, y) ((y)*64+(x))

#ifndef swap16
static inline uint16 swap16(uint16 v) { return (v << 8) | (v >> 8); }
#endif

typedef struct Point16U {
  uint16 x, y;
} Point16U;

typedef struct PointU8 {
  uint8 x, y;
} PointU8;

typedef struct Pair16U {
  uint16 a, b;
} Pair16U;

typedef struct PairU8 {
  uint8 a, b;
} PairU8;

typedef struct ProjectSpeedRet {
  uint8 x, y;
  uint8 xdiff, ydiff;
} ProjectSpeedRet;

typedef struct OamEnt {
  uint8 x, y, charnum, flags;
} OamEnt;

typedef struct MemBlk {
  const uint8 *ptr;
  size_t size;
} MemBlk;
MemBlk FindIndexInMemblk(MemBlk data, size_t i);

void NORETURN Die(const char *error);

#endif  // ZELDA3_TYPES_H_
