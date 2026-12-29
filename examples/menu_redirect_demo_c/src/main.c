#include <stdarg.h>
#include <string.h>

#include "pd_api.h"

static PlaydateAPI *pd;
static LCDFont *font;
static const char *fontpath = "/System/Fonts/Asheville-Sans-14-Bold.pft";

#define MAX_LOG_LINES 12
static char *logLines[MAX_LOG_LINES];
static int logCount = 0;

static PDMenuItem **dynamicItems = NULL;
static int dynamicCount = 0;
static int dynamicCapacity = 0;
static int dynamicCounter = 0;

static PDMenuItem *redirectCheck1Item;
static PDMenuItem *redirectList1Item;

static int customMenuImageOn = 0;
static LCDBitmap *customMenuImage = NULL;

static int update(void *userdata);

#define REPEAT_INITIAL_DELAY 20
#define REPEAT_INTERVAL 4

static int repeat_fire(int justPressed, int isHeld, int *heldFrames) {
  if (justPressed) {
    *heldFrames = 0;
    return 1;
  }
  if (isHeld) {
    (*heldFrames)++;
    if (*heldFrames >= REPEAT_INITIAL_DELAY && (*heldFrames - REPEAT_INITIAL_DELAY) % REPEAT_INTERVAL == 0) {
      return 1;
    }
    return 0;
  }
  *heldFrames = 0;
  return 0;
}

static void recordf(const char *fmt, ...) {
  char *msg = NULL;
  va_list args;
  va_start(args, fmt);
  pd->system->vaFormatString(&msg, fmt, args);
  va_end(args);
  if (msg == NULL) return;

  pd->system->logToConsole("[menu-test] %s", msg);

  if (logCount == MAX_LOG_LINES) {
    pd->system->realloc(logLines[0], 0);
    int i;
    for (i = 1; i < MAX_LOG_LINES; i++) logLines[i - 1] = logLines[i];
    logCount--;
  }
  logLines[logCount++] = msg;
}

static void onNativeAction(void *ud) { recordf("native action fired"); }

static void onNativeCheck(void *ud) {
  int value = pd->system->getMenuItemValue((PDMenuItem *)ud);
  recordf("native check -> %s", value ? "true" : "false");
}

static const char *nativeListOptions[] = {"one", "two", "three"};
static void onNativeList(void *ud) {
  int value = pd->system->getMenuItemValue((PDMenuItem *)ud);
  recordf("native list -> %s", (value >= 0 && value < 3) ? nativeListOptions[value] : "?");
}

static void onRedirectAction1(void *ud) { recordf("redirect action 1 fired"); }

static void onRedirectCheck1(void *ud) {
  int value = pd->system->getMenuItemValue((PDMenuItem *)ud);
  recordf("redirect check 1 -> %s", value ? "true" : "false");
}

static const char *redirectList1Options[] = {"red", "green", "blue"};
static void onRedirectList1(void *ud) {
  int value = pd->system->getMenuItemValue((PDMenuItem *)ud);
  recordf("redirect list 1 -> %s", (value >= 0 && value < 3) ? redirectList1Options[value] : "?");
}

static void onRedirectAction2(void *ud) { recordf("redirect action 2 fired"); }

static void onRedirectCheck2(void *ud) {
  int value = pd->system->getMenuItemValue((PDMenuItem *)ud);
  recordf("redirect check 2 -> %s", value ? "true" : "false");
}

static void onDynamicItem(void *ud) { recordf("%s fired", pd->system->getMenuItemTitle((PDMenuItem *)ud)); }

static void addDynamicItem(void) {
  dynamicCounter++;
  char *title = NULL;
  pd->system->formatString(&title, "dynamic %d", dynamicCounter);

  PDMenuItem *item = pd->system->addMenuItem(title, onDynamicItem, NULL);
  pd->system->setMenuItemUserdata(item, item);

  if (dynamicCount == dynamicCapacity) {
    dynamicCapacity = dynamicCapacity ? dynamicCapacity * 2 : 4;
    dynamicItems = pd->system->realloc(dynamicItems, dynamicCapacity * sizeof(PDMenuItem *));
  }
  dynamicItems[dynamicCount++] = item;
  recordf("added %s", title);
  pd->system->realloc(title, 0);
}

static void removeLastDynamicItem(void) {
  if (dynamicCount == 0) {
    recordf("no dynamic item to remove");
    return;
  }
  PDMenuItem *item = dynamicItems[--dynamicCount];
  pd->system->removeMenuItem(item);
  recordf("removed a dynamic item");
}

static void runItemApiChecks(void) {
  recordf("(no getMenuItems() in the C API -- exercising per-item accessors instead)");

  int before = pd->system->getMenuItemValue(redirectCheck1Item);
  pd->system->setMenuItemValue(redirectCheck1Item, !before);
  int after = pd->system->getMenuItemValue(redirectCheck1Item);
  recordf("redirect check 1 getValue/setValue: %s -> %s", before ? "true" : "false", after ? "true" : "false");

  const char *beforeTitle = pd->system->getMenuItemTitle(redirectList1Item);
  char *newTitle = NULL;
  pd->system->formatString(&newTitle, "%s*", beforeTitle);
  pd->system->setMenuItemTitle(redirectList1Item, newTitle);
  recordf("redirect list 1 setTitle/getTitle -> %s", pd->system->getMenuItemTitle(redirectList1Item));
  pd->system->realloc(newTitle, 0);

  pd->system->setMenuItemUserdata(redirectList1Item, redirectList1Item);
  int roundTripOk = pd->system->getMenuItemUserdata(redirectList1Item) == redirectList1Item;
  recordf("redirect list 1 setUserdata/getUserdata round-trip ok: %s", roundTripOk ? "true" : "false");
}

static LCDBitmap *buildCustomMenuImage(void) {
  LCDBitmap *img = pd->graphics->newBitmap(400, 240, kColorBlack);
  pd->graphics->pushContext(img);

  int x, y;
  for (x = 0; x <= 400; x += 20) pd->graphics->drawLine(x, 0, x, 240, 1, kColorWhite);
  for (y = 0; y <= 240; y += 20) pd->graphics->drawLine(0, y, 400, y, 1, kColorWhite);

  const char *label = "custom menu image";
  pd->graphics->drawTextInRect(label, strlen(label), kASCIIEncoding, 0, 110, 400, 16, kWrapClip, kAlignTextCenter);

  pd->graphics->popContext();
  return img;
}

static void toggleCustomMenuImage(void) {
  customMenuImageOn = !customMenuImageOn;
  if (customMenuImageOn) {
    if (customMenuImage == NULL) customMenuImage = buildCustomMenuImage();
    pd->system->setMenuImage(customMenuImage, 0);
    recordf("setMenuImage: custom image on");
  } else {
    pd->system->setMenuImage(NULL, 0);
    recordf("setMenuImage: cleared");
  }
}

int eventHandler(PlaydateAPI *playdate, PDSystemEvent event, uint32_t arg) {
  (void)arg;

  if (event == kEventInit) {
    pd = playdate;

    const char *err;
    font = pd->graphics->loadFont(fontpath, &err);
    if (font == NULL) {
      pd->system->error("%s:%i Couldn't load font %s: %s", __FILE__, __LINE__, fontpath, err);
    }
    pd->graphics->setFont(font);

    PDMenuItem *item;

    item = pd->system->addMenuItem("native action", onNativeAction, NULL);
    (void)item;
    item = pd->system->addCheckmarkMenuItem("native check", 0, onNativeCheck, NULL);
    pd->system->setMenuItemUserdata(item, item);
    item = pd->system->addOptionsMenuItem("native list", nativeListOptions, 3, onNativeList, NULL);
    pd->system->setMenuItemUserdata(item, item);

    item = pd->system->addMenuItem("redirect action 1", onRedirectAction1, NULL);
    (void)item;
    redirectCheck1Item = pd->system->addCheckmarkMenuItem("redirect check 1", 0, onRedirectCheck1, NULL);
    pd->system->setMenuItemUserdata(redirectCheck1Item, redirectCheck1Item);
    redirectList1Item = pd->system->addOptionsMenuItem("redirect list 1", redirectList1Options, 3, onRedirectList1, NULL);
    pd->system->setMenuItemUserdata(redirectList1Item, redirectList1Item);
    item = pd->system->addMenuItem("redirect action 2", onRedirectAction2, NULL);
    (void)item;
    item = pd->system->addCheckmarkMenuItem("redirect check 2", 1, onRedirectCheck2, NULL);
    pd->system->setMenuItemUserdata(item, item);

    recordf("8 menu items added (3 native + 5 redirected)");

    pd->system->setUpdateCallback(update, pd);
  }

  return 0;
}

static int update(void *userdata) {
  (void)userdata;

  static int upHeldFrames = 0;
  static int downHeldFrames = 0;

  PDButtons current, pushed;
  pd->system->getButtonState(&current, &pushed, NULL);

  if (repeat_fire(pushed & kButtonUp, current & kButtonUp, &upHeldFrames)) removeLastDynamicItem();
  if (repeat_fire(pushed & kButtonDown, current & kButtonDown, &downHeldFrames)) addDynamicItem();
  if (pushed & kButtonB) runItemApiChecks();
  if (pushed & kButtonA) toggleCustomMenuImage();

  pd->graphics->clear(kColorWhite);
  const char *line1 = "menu redirect test (C API)";
  const char *line2 = "open the system menu and try all 8 items";
  const char *line3 = "up/down: remove/add dynamic item  B: item api checks";
  const char *line4 = "A: toggle custom menu image";
  pd->graphics->drawText(line1, strlen(line1), kASCIIEncoding, 10, 10);
  pd->graphics->drawText(line2, strlen(line2), kASCIIEncoding, 10, 30);
  pd->graphics->drawText(line3, strlen(line3), kASCIIEncoding, 10, 44);
  pd->graphics->drawText(line4, strlen(line4), kASCIIEncoding, 10, 58);

  int y = 76;
  int i;
  for (i = logCount - 1; i >= 0; i--) {
    pd->graphics->drawText(logLines[i], strlen(logLines[i]), kASCIIEncoding, 10, y);
    y += 16;
  }

  return 1;
}
