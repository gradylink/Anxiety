#include "utils.hpp"
#include <cstdint>
#include <pd_api/pd_api_gfx.h>
#include <string.h>

extern "C" {
#include "pd_api.h"
}

extern "C" int eventHandler(PlaydateAPI *pd, PDSystemEvent event, uint32_t arg);
Revision getRevision() {
  switch ((uintptr_t)&eventHandler >> 28) {
  case 0x6:
    return Revision::A;
  case 0x9:
    return Revision::B;
  default:
    return Revision::Unknown;
  }
}

void drawText(PlaydateAPI *pd, std::string text, int x, int y) { pd->graphics->drawText(text.c_str(), text.length(), kUTF8Encoding, x, y); }
