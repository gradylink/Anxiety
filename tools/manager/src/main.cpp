#include "exploit.hpp"
#include "utils.hpp"
#include <cstdint>

extern "C" {
#include <pd_api.h>
}

extern PlaydateAPI *se_pd;

int update(void *userdata) {
  static const auto &revision = getRevision();

  auto *pd = static_cast<PlaydateAPI *>(userdata);

  pd->graphics->clear(kColorWhite);

  switch (revision) {
  case Revision::B: {
    const auto &unlockKey = getUnlockKey();
    drawText(pd, "Unlock key: " + *unlockKey, 0, 0);
    break;
  }
  case Revision::A:
    drawText(pd, "Rev A not supported yet.", 0, 0);
    break;
  case Revision::Unknown:
    drawText(pd, "Unknown hardware revision.", 0, 0);
    break;
  }

  return 1;
}

extern "C" int eventHandler(PlaydateAPI *pd, PDSystemEvent event, uint32_t arg) {
  (void)arg;

  if (event == kEventInit) {
    const char *err = nullptr;
    LCDFont *font = pd->graphics->loadFont("/System/Fonts/Roobert-10-Bold.pft", &err);
    if (!font) {
      pd->system->error("Couldn't load font: %s", err ? err : "unknown error");
      return 0;
    }
    pd->graphics->setFont(font);

    pd->system->setUpdateCallback(update, pd);
  }

  return 0;
}
