#include "fw_api.h"
#include "fw_types.h"

void menu_render_frame(void) {
  int32_t checkFailed = FW_CALL(int32_t, (uint32_t), SystemMenu_CheckPrereq, kButtonMenu);
  uint8_t *closeFlag = FW_PTR(uint8_t *, g_menuCloseFlag);
  int32_t bHeld = FW_CALL(int32_t, (uint32_t), IsButtonHeld, kButtonB);

  if (checkFailed != 0 || *closeFlag != 0 || bHeld != 0) {
    FW_CALL(void, (void), StopIconAnimation);
    FW_CALL(void, (uint32_t), SystemMenu_StartCloseTransition, 1);
    *closeFlag = 0;
    return;
  }

  FillRectFn fillRect = FW_PTR(FillRectFn, Graphics_FillRect_WithOffsetAndContext);
  DimOverlayFn dimOverlay = FW_PTR(DimOverlayFn, SystemMenu_DimOverlay);

  void *ctx = FW_CALL(void *, (void), Graphics_GetCurrentContext);
  int8_t transitionPhase = *FW_PTR(int8_t *, g_menuTransitionPhase);
  int16_t panelXBase = *FW_PTR(int16_t *, g_menuPanelXBase);
  uint8_t *bgDescriptor = FW_PTR(uint8_t *, g_menuBgPanelDescriptor);
  uint32_t bgBitmapHandle = *(uint32_t *)(bgDescriptor + 0x38);
  int16_t iconRowSlide = *FW_PTR(int16_t *, g_iconRowSlidePosition);

  FW_CALL(void, (void *, uint32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t), Graphics_DrawBitmap_WithOffsetAndContext, ctx, bgBitmapHandle, 0, 0, 0, 0, 0);

  if (transitionPhase == 0) {
    dimOverlay(ctx, 200, 0.5f);

    fillRect(ctx, (int32_t)panelXBase + 200, 0, 200, 0xf0, kColorWhite);
    fillRect(ctx, (int32_t)panelXBase + 200, 0, 2, 0xf0, kColorBlack);
  } else {
    float liveDimIntensity = *FW_PTR(float *, g_menuDimIntensity);
    dimOverlay(ctx, 400, liveDimIntensity);

    // No const array support yet
    int32_t quad[8];
    quad[0] = (int32_t)panelXBase + 200;
    quad[1] = 0;
    quad[2] = (int32_t)iconRowSlide;
    quad[3] = 240;
    quad[4] = 1000;
    quad[5] = 240;
    quad[6] = 1000;
    quad[7] = 0;

    FW_CALL(void, (void *, int32_t, int32_t *, LCDPolygonFillRule, int32_t), Graphics_DrawPolygon_WithOffsetAndContext, ctx, 4, quad, kPolygonFillEvenOdd, 0);
  }

  uint8_t iconRowFlags = *FW_PTR(uint8_t *, g_menuIconRowFlags);

  // clock
  if ((iconRowFlags & 0x24) != 0) {
    DrawTextFn drawText = FW_PTR(DrawTextFn, Graphics_DrawText);
    StrLenFn strLen = FW_PTR(StrLenFn, StrLen);
    FormatStringBufferFn formatStringBuffer = FW_PTR(FormatStringBufferFn, FormatStringBuffer);

    int32_t clockX = (int32_t)iconRowSlide + 14;
    fillRect(ctx, clockX, 0xd7, 0x3a, 0x14, kColorWhite);

    uint8_t timeBuf[24];
    FW_CALL(void, (void *), SystemMenu_GetTime, timeBuf);
    uint8_t hour = timeBuf[5];
    uint8_t minute = timeBuf[6];
    uint8_t second = timeBuf[7];

    int32_t colonBlinkOn = (second & 1) == 0;

    int32_t hour12 = (int32_t)hour % 12;
    if (hour12 == 0) hour12 = 12;

    char textBuf[8];
    void *font = *FW_PTR(void **, g_statusBarFontHandle);
    void *hourFmt = FW_PTR(void *, g_hourFormatStr);
    formatStringBuffer(textBuf, 8, hourFmt, hour12);
    int32_t hourLen = strLen(textBuf);
    int32_t hourWidth = drawText(ctx, font, textBuf, hourLen, kASCIIEncoding, clockX, 0xd7, 0, 1, 0, kWrapClip);

    if (colonBlinkOn) {
      void *colonStr = FW_PTR(void *, g_colonStr);
      FW_CALL(void, (void *, void *), StrCopy, textBuf, colonStr);
      int32_t colonLen = strLen(textBuf);
      int32_t colonX = clockX + hourWidth + 3;
      font = *FW_PTR(void **, g_statusBarFontHandle);
      drawText(ctx, font, textBuf, colonLen, kASCIIEncoding, colonX, 0xd7, 0, 1, 0, kWrapClip);
    }

    void *minFmt = FW_PTR(void *, g_minuteFormatStr);
    formatStringBuffer(textBuf, 8, minFmt, (int32_t)minute);
    int32_t minLen = strLen(textBuf);
    int32_t minX = clockX + hourWidth + 8;
    font = *FW_PTR(void **, g_statusBarFontHandle);
    drawText(ctx, font, textBuf, minLen, kASCIIEncoding, minX, 0xd7, 0, 1, 0, kWrapClip);
  }

  if ((iconRowFlags & 0x28) != 0) {
    int32_t batteryBgX = (int32_t)iconRowSlide + 0x4d;
    fillRect(ctx, batteryBgX, 0xd7, 0x7d, 0x19, kColorWhite);

    uint32_t batteryIconValue = *FW_PTR(uint32_t *, g_batteryIconHandle);
    float batteryRawPercent = FW_CALL(float, (void), SystemMenu_GetBatteryPercent);
    union {
      float f;
      int32_t i;
    } batteryPctUnion;
    batteryPctUnion.f = batteryRawPercent / 100.0f;
    float batteryPct = batteryPctUnion.f;
    int32_t batteryPctBits = batteryPctUnion.i;
    int32_t batteryIconX = (int32_t)iconRowSlide + 0xca;

    FW_CALL(
      void,
      (void *, int32_t, int32_t, int32_t, float, uint32_t, int32_t),
      SystemMenu_DrawScrollingIconLabel,
      ctx,
      batteryIconX,
      0xd9,
      batteryPctBits,
      batteryPct,
      batteryIconValue,
      0
    );
  }
}
