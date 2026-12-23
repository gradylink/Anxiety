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

  void *ctx = FW_CALL(void *, (void), Graphics_GetCurrentContext);
  int8_t transitionPhase = *FW_PTR(int8_t *, g_menuTransitionPhase);
  int16_t slidePos = *FW_PTR(int16_t *, g_menuSlidePosition);
  int16_t panelXBase = *FW_PTR(int16_t *, g_menuPanelXBase);
  uint8_t *bgDescriptor = FW_PTR(uint8_t *, g_menuBgPanelDescriptor);
  uint32_t bgBitmapHandle = *(uint32_t *)(bgDescriptor + 0x38);
  int16_t iconRowSlide = *FW_PTR(int16_t *, g_iconRowSlidePosition);

  FW_CALL(
    void,
    (void *, uint32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t),
    Graphics_DrawBitmap_WithOffsetAndContext,
    ctx,
    bgBitmapHandle,
    -(int32_t)slidePos,
    0,
    0,
    0,
    0
  );

  if (transitionPhase == 0) {
    FW_CALL(void, (void *, int32_t, float), SystemMenu_DimOverlay, ctx, 200, 0.5f);

    FW_CALL(void, (void *, int32_t, int32_t, int32_t, int32_t, uint32_t), Graphics_FillRect_WithOffsetAndContext, ctx, (int32_t)panelXBase + 200, 0, 200, 0xf0, 1);
    FW_CALL(void, (void *, int32_t, int32_t, int32_t, int32_t, uint32_t), Graphics_FillRect_WithOffsetAndContext, ctx, (int32_t)panelXBase + 200, 0, 2, 0xf0, 0);
  } else {
    float liveDimIntensity = *FW_PTR(float *, g_menuDimIntensity);
    FW_CALL(void, (void *, int32_t, float), SystemMenu_DimOverlay, ctx, 400, liveDimIntensity);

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

    FW_CALL(void, (void *, int32_t, int32_t *, int32_t, int32_t), Graphics_DrawPolygon_WithOffsetAndContext, ctx, 4, quad, 1, 0);
  }
}
