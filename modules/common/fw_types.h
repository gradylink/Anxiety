#ifndef ANXIETY_FW_TYPES_H
#define ANXIETY_FW_TYPES_H

#include <stdint.h>

typedef enum {
  kButtonLeft = (1 << 0),
  kButtonRight = (1 << 1),
  kButtonUp = (1 << 2),
  kButtonDown = (1 << 3),
  kButtonB = (1 << 4),
  kButtonA = (1 << 5),
  kButtonMenu = (1 << 6),
  // TODO: Figure out if a "kButtonLock = (1 << 7)" exists and should be added
} PDButtons;

typedef enum {
  kDrawModeCopy,
  kDrawModeWhiteTransparent,
  kDrawModeBlackTransparent,
  kDrawModeFillWhite,
  kDrawModeFillBlack,
  kDrawModeXOR,
  kDrawModeNXOR,
  kDrawModeInverted
} LCDBitmapDrawMode;

typedef enum { kBitmapUnflipped, kBitmapFlippedX, kBitmapFlippedY, kBitmapFlippedXY } LCDBitmapFlip;

typedef enum { kColorBlack, kColorWhite, kColorClear, kColorXOR } LCDSolidColor;

typedef enum { kLineCapStyleButt, kLineCapStyleSquare, kLineCapStyleRound } LCDLineCapStyle;

typedef enum { kASCIIEncoding, kUTF8Encoding, k16BitLEEncoding } PDStringEncoding;

typedef enum { kPolygonFillNonZero, kPolygonFillEvenOdd } LCDPolygonFillRule;

typedef enum {
  kWrapClip,
  kWrapCharacter,
  kWrapWord,
} PDTextWrappingMode;

typedef enum { kAlignTextLeft, kAlignTextCenter, kAlignTextRight } PDTextAlignment;

typedef enum {
  kSystemMenuItemPlain = 0,
  kSystemMenuItemCheckbox = 1,
  kSystemMenuItemList = 2,
} SystemMenuItemType;

typedef struct SystemMenuValueList {
  char **labels;
  uint32_t count;
} SystemMenuValueList;

typedef struct PtrArray {
  void **items;
  uint32_t count;
  uint32_t capacity;
} PtrArray;

typedef struct SystemMenuItem {
  uint8_t type;          /// SystemMenuItemType
  uint8_t _unknown[0xb]; // TODO: figure out what this is
  int32_t value;
  SystemMenuValueList *list;
} SystemMenuItem;

typedef struct LuaMenuItem {
  uint8_t type; /// SystemMenuItemType
  char *title;
  char *titleLower;
  int32_t value;
  SystemMenuValueList *list;
  uint8_t dirty;
  void *childListPtr;
  int32_t luaCallbackRef;
  void *callback;
  void *userdata;
  uint32_t refCount;
} LuaMenuItem;

typedef struct LuaMenuItemList {
  LuaMenuItem **items;
  uint32_t count;
  uint32_t capacity;
  uint32_t capFlag;
} LuaMenuItemList;

typedef void (*FillRectFn)(void *ctx, int32_t x, int32_t y, int32_t w, int32_t h, LCDSolidColor color);
typedef void (*SetClipRectFn)(void *ctx, int32_t x0, int32_t x1, int32_t y0, int32_t y1);
typedef void (*DimOverlayFn)(void *ctx, int32_t width, float intensity);
typedef int32_t (*StrLenFn)(void *str);
typedef void (*FormatStringBufferFn)(void *buf, int32_t bufSize, void *fmt, int32_t value);
typedef void (*ConfirmHandlerFn)(void);
typedef int32_t (*DrawTextFn)(
  void *ctx,
  void *font,
  void *text,
  int32_t len,
  PDStringEncoding encoding,
  int32_t x,
  int32_t y,
  int32_t leadingLeft,
  int32_t leadingTop,
  int32_t tracking,
  PDTextWrappingMode wrap
);

#endif
