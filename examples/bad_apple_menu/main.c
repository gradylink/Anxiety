#include "fw_api.h"
#include "fw_libc.h"
#include "fw_types.h"

#define VIDEO_W 192
#define VIDEO_H 144
#define VIDEO_ROW_BYTES (VIDEO_W / 8)
#define VIDEO_FRAME_BYTES (VIDEO_ROW_BYTES * VIDEO_H)
#define VIDEO_FPS 20
#define VIDEO_DRAW_X 205
#define VIDEO_DRAW_Y 48

#define VIDEO_PATH "/BadApple/video.bin"
#define AUDIO_PATH "/BadApple/audio.pda"

#define BADAPPLE_CANARY_MAGIC 0xb4a9a11eu

static void ensure_initialized(void) {
  uint32_t *canary = FW_RAM_PTR(uint32_t *, badAppleCanary, 4);
  uint32_t *lastTick = FW_RAM_PTR(uint32_t *, badAppleLastTick, 4);
  uint32_t tick = FW_CALL(uint32_t, (void), GetUptimeTicks);

  int rebooted = (*canary != BADAPPLE_CANARY_MAGIC) || (tick < *lastTick);
  *lastTick = tick;
  if (!rebooted) return;

  *FW_RAM_PTR(uint8_t *, badAppleActive, 1) = 0;
  *FW_RAM_PTR(void **, badApplePlayer, 4) = (void *)0;
  *FW_RAM_PTR(uint32_t *, badAppleVideoHandle, 4) = 0;
  *FW_RAM_PTR(uint32_t *, badAppleBitmap, 4) = 0;
  *FW_RAM_PTR(int32_t *, badAppleLastFrame, 4) = -1;
  *FW_RAM_PTR(int32_t *, badAppleTotalFrames, 4) = 0;
  *canary = BADAPPLE_CANARY_MAGIC;
}

static void stop_bad_apple(void) {
  uint8_t *active = FW_RAM_PTR(uint8_t *, badAppleActive, 1);
  void **playerSlot = FW_RAM_PTR(void **, badApplePlayer, 4);
  uint32_t *videoHandleSlot = FW_RAM_PTR(uint32_t *, badAppleVideoHandle, 4);
  uint32_t *bitmapSlot = FW_RAM_PTR(uint32_t *, badAppleBitmap, 4);

  if (*playerSlot != (void *)0) {
    FW_CALL(void, (void *), a_stopFilePlayer, *playerSlot);
    FW_CALL(void, (void *), a_unloadFilePlayer, *playerSlot);
    *playerSlot = (void *)0;
  }
  if (*videoHandleSlot != 0) {
    FW_CALL(int32_t, (uint32_t), sd_close, *videoHandleSlot);
    *videoHandleSlot = 0;
  }
  if (*bitmapSlot != 0) {
    FW_CALL(void, (uint32_t), lcdbitmap_freeLCDBitmap, *bitmapSlot);
    *bitmapSlot = 0;
  }
  *active = 0;
  *FW_RAM_PTR(int32_t *, badAppleLastFrame, 4) = -1;
}

void on_bad_apple_button(void) {
  ensure_initialized();
  uint8_t *active = FW_RAM_PTR(uint8_t *, badAppleActive, 1);
  if (*active != 0) {
    stop_bad_apple();
    return;
  }

  char videoPathBuf[32];
  char audioPathBuf[32];
  strcpy(videoPathBuf, VIDEO_PATH);
  strcpy(audioPathBuf, AUDIO_PATH);

  uint32_t videoHandle = FW_CALL(uint32_t, (const char *, uint32_t), sd_open, videoPathBuf, 0);
  if (videoHandle == 0) return;

  int32_t videoSize = FW_CALL(int32_t, (const char *), sd_filesize, videoPathBuf);

  void *player = FW_CALL(void *, (void), a_newFilePlayer);
  if (player == (void *)0) {
    FW_CALL(int32_t, (uint32_t), sd_close, videoHandle);
    return;
  }

  int32_t pathOk = FW_CALL(int32_t, (void *, const char *), FilePlayer_setPath, player, audioPathBuf);
  if (pathOk == 0) {
    FW_CALL(void, (void *), a_unloadFilePlayer, player);
    FW_CALL(int32_t, (uint32_t), sd_close, videoHandle);
    return;
  }
  FW_CALL(void, (void *, int32_t), a_playFilePlayer, player, 0);

  *FW_RAM_PTR(void **, badApplePlayer, 4) = player;
  *FW_RAM_PTR(uint32_t *, badAppleVideoHandle, 4) = videoHandle;
  *FW_RAM_PTR(uint32_t *, badAppleBitmap, 4) = 0;
  *FW_RAM_PTR(int32_t *, badAppleLastFrame, 4) = -1;
  *FW_RAM_PTR(int32_t *, badAppleTotalFrames, 4) = videoSize / VIDEO_FRAME_BYTES;
  *active = 1;
}

void bad_apple_render_hook(void *ctx) {
  ensure_initialized();
  uint8_t *active = FW_RAM_PTR(uint8_t *, badAppleActive, 1);
  if (*active == 0) return;

  int8_t transitionPhase = *FW_PTR(int8_t *, menuTransitionPhase);
  if (transitionPhase != 0) {
    stop_bad_apple();
    return;
  }

  void *player = *FW_RAM_PTR(void **, badApplePlayer, 4);
  float offset = FW_CALL(float, (void *), a_getFilePlayerOffset, player);
  int32_t frame = (int32_t)(offset * VIDEO_FPS);
  int32_t totalFrames = *FW_RAM_PTR(int32_t *, badAppleTotalFrames, 4);
  if (frame >= totalFrames || FW_CALL(int32_t, (void *), a_isFilePlayerPlaying, player) == 0) {
    stop_bad_apple();
    return;
  }

  uint32_t *bitmapSlot = FW_RAM_PTR(uint32_t *, badAppleBitmap, 4);
  uint32_t bitmap = *bitmapSlot;
  if (bitmap == 0) {
    bitmap = FW_CALL(uint32_t, (int32_t, int32_t, int32_t), lcdbitmap_emptyLCDBitmap, VIDEO_W, VIDEO_H, 0);
    if (bitmap == 0) return;
    *bitmapSlot = bitmap;
  }

  int32_t *lastFrame = FW_RAM_PTR(int32_t *, badAppleLastFrame, 4);
  if (frame != *lastFrame) {
    uint32_t videoHandle = *FW_RAM_PTR(uint32_t *, badAppleVideoHandle, 4);
    FW_CALL(int32_t, (uint32_t, int32_t, int32_t), sd_seek, videoHandle, frame *VIDEO_FRAME_BYTES, 0);

    uint8_t *pixels = (uint8_t *)(bitmap + 0x10);
    int32_t bytesRead = FW_CALL(int32_t, (uint32_t, void *, int32_t), sd_read, videoHandle, pixels, VIDEO_FRAME_BYTES);
    if (bytesRead == VIDEO_FRAME_BYTES) {
      *lastFrame = frame;
    }
  }

  FW_CALL(void, (void *, uint32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t), LCD_drawBitmap, ctx, bitmap, VIDEO_DRAW_X, VIDEO_DRAW_Y, 0, 0, 0);
}
