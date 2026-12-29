#include "fw_api.h"
#include "fw_types.h"

static int32_t get_current_volume_bars(void) {
  uint8_t rawVolume = *FW_PTR(uint8_t *, rawSystemVolume);
  return (int32_t)((float)rawVolume / 255.0f * 11.0f + 0.5f);
}

static void set_volume_bars(int32_t bars) {
  if (bars < 0) bars = 0;
  if (bars > 11) bars = 11;
  int32_t newRawVolume = (int32_t)((float)bars / 11.0f * 255.0f + 0.5f);
  if (newRawVolume < 0) newRawVolume = 0;
  if (newRawVolume > 255) newRawVolume = 255;
  *FW_PTR(uint8_t *, rawSystemVolume) = (uint8_t)newRawVolume;
  if (bars >= 1) {
    FW_CALL(void, (uint32_t, uint32_t, uint32_t, int32_t), pd_playSystemSound, (uint32_t)(bars + 7), 0, 0, 0);
  }
}

static void adjust_volume_by_one_bar(int32_t delta) { set_volume_bars(get_current_volume_bars() + delta); }

static int32_t label_equals(const char *label, const char *expected) {
  int32_t i;
  for (i = 0; expected[i] != 0; i++) {
    if (label[i] != expected[i]) return 0;
  }
  return label[i] == 0;
}

static int32_t anchor_label_matches(const char *rowLabel, const char *anchorLabel) {
  if (label_equals(anchorLabel, "screenshot")) {
    return label_equals(rowLabel, "screenshot") || label_equals(rowLabel, "saved");
  }
  if (label_equals(anchorLabel, "screenshot-only")) {
    return label_equals(rowLabel, "screenshot");
  }
  return label_equals(rowLabel, anchorLabel);
}

typedef struct {
  int32_t oldBars;
  int32_t newBars;
  int32_t progressNumerator;
  int32_t progressDenominator;
} VolumeBarAnimState;

static VolumeBarAnimState advance_volume_bar_anim(int32_t forceSnap) {
  const int32_t animDurationFrames = 8;
  uint8_t *animPtr = FW_RAM_PTR(uint8_t *, volumeBarAnimState, 1);
  int32_t target = get_current_volume_bars();
  int32_t oldBars = (int32_t)(*animPtr & 0x0F);
  int32_t progress = (int32_t)(*animPtr >> 4);

  if (forceSnap != 0) {
    oldBars = target;
    progress = 0;
  } else if (oldBars != target) {
    progress++;
    if (progress >= animDurationFrames) {
      progress = 0;
      oldBars = target;
    }
  } else {
    progress = 0;
  }
  *animPtr = (uint8_t)((progress << 4) | (oldBars & 0x0F));

  VolumeBarAnimState state;
  state.oldBars = oldBars;
  state.newBars = target;
  state.progressNumerator = progress;
  state.progressDenominator = animDurationFrames;
  return state;
}

#define MAX_MENU_EXT_ITEMS 16
#define MAX_LUA_REDIRECT_ITEMS 64
#define MAX_BUNDLE_ID_LEN 128
#define MENU_VISIBLE_ROWS 6

typedef void (*MenuExtAdjustFn)(void);

typedef enum {
  kMenuExtItemAction = 0,
  kMenuExtItemCheckbox = 1,
  kMenuExtItemList = 2,
} MenuExtItemType;

typedef enum {
  kMenuExtVisibilityBoth = 0,
  kMenuExtVisibilityLauncher = 1,
  kMenuExtVisibilityGame = 2,
} MenuExtVisibility;

typedef struct MenuExtItem {
  char *label;
  uint32_t type; /// MenuExtItemType
  int32_t *valuePtr;
  ConfirmHandlerFn onConfirm; // action & checkbox; nullable
  MenuExtAdjustFn onAdjust;   // list only; nullable
  char **listLabels;          // list only
  uint32_t listCount;         // list only
  char *anchorLabel;          // nullable; splice next to this label, else append at the end
  uint32_t anchorBefore;      // 1 = before anchorLabel, 0 = after
  uint32_t visibility;        /// MenuExtVisibility
} MenuExtItem;

#define MAX_VIRTUAL_ROWS (16 + MAX_MENU_EXT_ITEMS + MAX_LUA_REDIRECT_ITEMS)

typedef enum {
  kVirtualRowNative = 0,
  kVirtualRowExt = 1,
  kVirtualRowLuaRedirect = 2,
} VirtualRowKind;

typedef struct VirtualRow {
  int32_t kind; /// VirtualRowKind
  union {
    int32_t nativeIndex;
    MenuExtItem *extItem;
    LuaMenuItem *luaItem;
  };
} VirtualRow;

static void menu_ext_list_cycle(MenuExtItem *item, int32_t delta) {
  if (item->valuePtr == (int32_t *)0 || item->listCount == 0) return;
  int32_t count = (int32_t)item->listCount;
  int32_t newIdx = (*item->valuePtr + delta) % count;
  if (newIdx < 0) newIdx += count;
  *item->valuePtr = newIdx;
  if (item->onAdjust != (MenuExtAdjustFn)0) item->onAdjust();
}

static void menu_ext_checkbox_toggle(MenuExtItem *item) {
  if (item->valuePtr == (int32_t *)0) return;
  *item->valuePtr = (*item->valuePtr != 0) ? 0 : 1;
  if (item->onConfirm != (ConfirmHandlerFn)0) item->onConfirm();
}

static void copy_bounded(char *dst, char *src, int32_t maxLen) {
  int32_t i;
  for (i = 0; i < maxLen - 1 && src[i] != 0; i++) dst[i] = src[i];
  dst[i] = 0;
}

#define LUA_REDIRECT_ARRAY_INITIAL_CAPACITY 4

static PtrArray *lua_redirect_array(void) {
  PtrArray *arr = FW_RAM_PTR(PtrArray *, luaRedirectArray, 12);
  if (arr->capacity == 0) {
    FW_CALL(void, (void *, int32_t), pd_ptrArray_init, arr, LUA_REDIRECT_ARRAY_INITIAL_CAPACITY);
  }
  return arr;
}

static void lua_redirect_sync_game(char *runningBundleId) {
  char *snapshot = FW_RAM_PTR(char *, luaRedirectLastBundleId, 128);
  int32_t changed = (runningBundleId == (char *)0) ? (snapshot[0] != 0) : !label_equals(runningBundleId, snapshot);
  if (changed) {
    PtrArray *arr = FW_RAM_PTR(PtrArray *, luaRedirectArray, 12);
    FW_CALL(void, (void *, int32_t), pd_ptrArray_init, arr, LUA_REDIRECT_ARRAY_INITIAL_CAPACITY);
    *FW_RAM_PTR(uint32_t *, luaRedirectPageOffset, 4) = 0;
    if (runningBundleId == (char *)0) {
      snapshot[0] = 0;
    } else {
      copy_bounded(snapshot, runningBundleId, MAX_BUNDLE_ID_LEN);
    }
  }
}

static void lua_redirect_add(LuaMenuItem *item) { FW_CALL(void, (void *, void *), pd_ptrArray_add, lua_redirect_array(), item); }

typedef void (*CApiMenuItemCallbackFn)(void *userdata);

static void invoke_lua_redirect_item_callback(LuaMenuItem *item) {
  if (item->luaCallbackRef == -2) {
    if (item->callback != (void *)0) ((CApiMenuItemCallbackFn)item->callback)(item->userdata);
    return;
  }

  void *L = *FW_PTR(void **, currentLuaState);
  if (L == (void *)0) return;
  FW_CALL(void, (void *, int32_t, int32_t), lua_rawgeti, L, (int32_t)FW_ADDR(LUA_REGISTRYINDEX), item->luaCallbackRef);
  int32_t nargs = 0;
  if (item->type == kSystemMenuItemCheckbox) {
    FW_CALL(void, (void *, int32_t), lua_pushboolean, L, item->value);
    nargs = 1;
  } else if (item->type == kSystemMenuItemList) {
    if (item->list != (SystemMenuValueList *)0 && item->value >= 0 && (uint32_t)item->value < item->list->count) {
      FW_CALL(void, (void *, char *), lua_pushstring, L, item->list->labels[item->value]);
      nargs = 1;
    }
  }
  FW_CALL(int32_t, (void *, int32_t, int32_t, int32_t), lua_execOnThread, L, nargs, 0, 1);
}

static void lua_redirect_list_cycle(LuaMenuItem *item, int32_t delta) {
  if (item->list == (SystemMenuValueList *)0 || item->list->count == 0) return;
  int32_t count = (int32_t)item->list->count;
  int32_t newIdx = (item->value + delta) % count;
  if (newIdx < 0) newIdx += count;
  item->value = newIdx;
  invoke_lua_redirect_item_callback(item);
}

static void lua_redirect_checkbox_toggle(LuaMenuItem *item) {
  item->value = (item->value != 0) ? 0 : 1;
  invoke_lua_redirect_item_callback(item);
}

static LuaMenuItem *create_lua_menu_item_struct_ours(void *listStructOrNull, char *title) {
  if (title == (char *)0) return (LuaMenuItem *)0;
  LuaMenuItem *element = FW_CALL(LuaMenuItem *, (int32_t), pd_malloc, 0x2c);
  element->type = kSystemMenuItemPlain;
  element->childListPtr = (void *)0;
  element->dirty = 0;
  element->title = (char *)0;
  element->titleLower = (char *)0;
  element->value = 0;
  element->list = (SystemMenuValueList *)0;
  element->luaCallbackRef = -2; // LUA_NOREF
  element->callback = (void *)0;
  element->userdata = (void *)0;
  element->refCount = 0;
  FW_CALL(void, (void *, char *), pd_setMenuItemTitle, element, title);
  if (listStructOrNull != (void *)0) {
    FW_CALL(void, (void *, void *), pd_ptrArray_add, listStructOrNull, element);
  }
  element->refCount = element->refCount + 1;
  return element;
}

int32_t lua_create_menu_item_hook(void *L, int32_t itemType) {
  lua_redirect_sync_game(FW_CALL(char *, (void), pd_getCurrentBundleID));

  LuaMenuItemList *listStruct = FW_CALL(LuaMenuItemList *, (void *, uint32_t), PCLua_menu_getPDMenuFromUserdata, L, 1);
  if (listStruct == (LuaMenuItemList *)0) {
    FW_CALL(void, (void *), lua_pushnil, L);
    FW_CALL(void, (void *, char *), lua_pushstring, L, FW_PTR(char *, menuCapOrNotReadyError));
    return 2;
  }

  uint32_t itemCap = (listStruct->capFlag == 0) ? 3 : 6;
  int32_t overCap = listStruct->count >= itemCap;
  void *pushTarget = overCap ? (void *)0 : (void *)listStruct;

  char *title = FW_CALL(char *, (void *, int32_t, void *), luaL_checklstring, L, 2, (void *)0);
  LuaMenuItem *item;

  if (itemType == kSystemMenuItemCheckbox) {
    item = create_lua_menu_item_struct_ours(pushTarget, title);
    item->type = kSystemMenuItemCheckbox;
    int32_t argType = FW_CALL(int32_t, (void *, int32_t), lua_type, L, 3);
    if (argType == 1 || argType == 3) {
      FW_CALL(void, (void *, int32_t), PCLua_menu_readValueForMenuItem, item, 3);
    }
  } else if (itemType == kSystemMenuItemList) {
    int32_t argType = FW_CALL(int32_t, (void *, int32_t), lua_type, L, 3);
    if (argType != 5) {
      FW_CALL(void, (void *), lua_pushnil, L);
      FW_CALL(void, (void *, char *), lua_pushstring, L, FW_PTR(char *, menuOptionsNotTableError));
      return 2;
    }
    item = create_lua_menu_item_struct_ours(pushTarget, title);
    item->type = kSystemMenuItemList;

    void *optsArr = FW_CALL(void *, (void *, int32_t), pd_realloc, (void *)0, 0xc);
    item->list = (SystemMenuValueList *)optsArr;
    FW_CALL(void, (void *, int32_t), pd_ptrArray_init, optsArr, 4);

    int32_t tableLen = FW_CALL(int32_t, (void *, int32_t), luaL_len, L, 3);
    if (tableLen < 2) {
      FW_CALL(void, (void *, char *), luaL_error, L, FW_PTR(char *, menuOptionsNeedsTwoEntriesError));
    }
    int32_t i;
    for (i = 1; i <= tableLen; i++) {
      FW_CALL(void, (void *, int32_t, int32_t), lua_rawgeti, L, 3, i);
      char *label = FW_CALL(char *, (void *, int32_t, void *), luaL_checklstring, L, -1, (void *)0);
      void *labelHandle = FW_CALL(void *, (char *), pd_strdup, label);
      FW_CALL(void, (void *, void *), pd_ptrArray_add, item->list, labelHandle);
      FW_CALL(void, (void *, int32_t), lua_settop, L, -2);
    }

    argType = FW_CALL(int32_t, (void *, int32_t), lua_type, L, 4);
    if (argType == 4 || argType == 3) {
      FW_CALL(void, (void *, int32_t), PCLua_menu_readValueForMenuItem, item, 4);
    }
  } else {
    item = create_lua_menu_item_struct_ours(pushTarget, title);
    item->type = kSystemMenuItemPlain;
  }

  if (item == (LuaMenuItem *)0) {
    FW_CALL(void, (void *), lua_pushnil, L);
    FW_CALL(void, (void *, char *), lua_pushstring, L, FW_PTR(char *, menuCapOrNotReadyError));
    return 2;
  }

  if (overCap) {
    lua_redirect_add(item);
  }

  int32_t ref = FW_CALL(int32_t, (void *, int32_t), luaL_ref, L, (int32_t)FW_ADDR(LUA_REGISTRYINDEX));
  item->luaCallbackRef = ref;
  FW_CALL(void, (void *), pd_retainMenuItem, item);
  FW_CALL(void, (void *, void *, uint32_t), PCLuaUtil_newObjectUserdata, L, item, (uint32_t)FW_ADDR(menuItemUserdataTypeTag));
  FW_CALL(void, (void *), lua_pushnil, L);
  return 2;
}

static int32_t lua_redirect_remove(LuaMenuItem *item) { return FW_CALL(void *, (void *, void *), pd_ptrArray_remove, lua_redirect_array(), item) != (void *)0; }

int32_t lua_remove_menu_item_hook(void *L) {
  lua_redirect_sync_game(FW_CALL(char *, (void), pd_getCurrentBundleID));

  void *list = FW_CALL(void *, (void *, uint32_t), PCLua_menu_getPDMenuFromUserdata, L, 1);
  LuaMenuItem *item = FW_CALL(LuaMenuItem *, (void *, uint32_t), PCLua_menu_getPDMenuItemFromUserdata, L, 2);

  if (lua_redirect_remove(item)) {
    FW_CALL(void, (LuaMenuItem *), pd_releaseMenuItem, item);
  } else {
    FW_CALL(void, (void *, LuaMenuItem *), pd_removeMenuItem, list, item);
  }
  return 0;
}

int32_t lua_remove_all_menu_items_hook(void *L) {
  lua_redirect_sync_game(FW_CALL(char *, (void), pd_getCurrentBundleID));

  void *list = FW_CALL(void *, (void *, uint32_t), PCLua_menu_getPDMenuFromUserdata, L, 1);
  FW_CALL(void, (void *), pd_removeAllMenuItems, list);

  PtrArray *redirectArr = lua_redirect_array();
  uint32_t i;
  for (i = 0; i < redirectArr->count; i++) {
    FW_CALL(void, (LuaMenuItem *), pd_releaseMenuItem, (LuaMenuItem *)redirectArr->items[i]);
  }
  redirectArr->count = 0;
  return 0;
}

int32_t lua_get_menu_items_hook(void *L) {
  lua_redirect_sync_game(FW_CALL(char *, (void), pd_getCurrentBundleID));

  LuaMenuItemList *list = FW_CALL(LuaMenuItemList *, (void *, uint32_t), PCLua_menu_getPDMenuFromUserdata, L, 1);
  PtrArray *redirectArr = lua_redirect_array();
  uint32_t nativeCount = list->count;
  uint32_t redirectCount = redirectArr->count;

  FW_CALL(void, (void *, uint32_t), lua_createtable, L, nativeCount + redirectCount);

  uint32_t i;
  for (i = 0; i < nativeCount; i++) {
    LuaMenuItem *item = list->items[i];
    FW_CALL(void, (LuaMenuItem *), pd_retainMenuItem, item);
    FW_CALL(void, (void *, LuaMenuItem *, uint32_t), PCLuaUtil_newObjectUserdata, L, item, (uint32_t)FW_ADDR(menuItemUserdataTypeTag));
    FW_CALL(void, (void *, int32_t, uint32_t), lua_seti, L, -2, i + 1);
  }
  for (i = 0; i < redirectCount; i++) {
    LuaMenuItem *item = (LuaMenuItem *)redirectArr->items[i];
    FW_CALL(void, (LuaMenuItem *), pd_retainMenuItem, item);
    FW_CALL(void, (void *, LuaMenuItem *, uint32_t), PCLuaUtil_newObjectUserdata, L, item, (uint32_t)FW_ADDR(menuItemUserdataTypeTag));
    FW_CALL(void, (void *, int32_t, uint32_t), lua_seti, L, -2, nativeCount + i + 1);
  }
  return 1;
}

LuaMenuItem *capi_add_menu_item_hook(char *title, void *callback, void *userdata) {
  lua_redirect_sync_game(FW_CALL(char *, (void), pd_getCurrentBundleID));
  LuaMenuItemList *list = FW_CALL(LuaMenuItemList *, (void), pd_getSystemMenu);
  int32_t overCap = list->count > 2;

  LuaMenuItem *item = overCap ? create_lua_menu_item_struct_ours((void *)0, title) : FW_CALL(LuaMenuItem *, (void *, char *), pd_newMenuItem, list, title);
  if (item == (LuaMenuItem *)0) return (LuaMenuItem *)0;

  item->callback = callback;
  item->userdata = userdata;
  if (overCap) lua_redirect_add(item);
  return item;
}

LuaMenuItem *capi_add_checkmark_menu_item_hook(char *title, int32_t value, void *callback, void *userdata) {
  lua_redirect_sync_game(FW_CALL(char *, (void), pd_getCurrentBundleID));
  LuaMenuItemList *list = FW_CALL(LuaMenuItemList *, (void), pd_getSystemMenu);
  int32_t overCap = list->count > 2;

  LuaMenuItem *item = overCap ? create_lua_menu_item_struct_ours((void *)0, title) : FW_CALL(LuaMenuItem *, (void *, char *), pd_newMenuItem, list, title);
  if (item == (LuaMenuItem *)0) return (LuaMenuItem *)0;

  item->type = kSystemMenuItemCheckbox;
  item->value = value;
  item->callback = callback;
  item->userdata = userdata;
  if (overCap) lua_redirect_add(item);
  return item;
}

LuaMenuItem *capi_add_options_menu_item_hook(char *title, char **optionTitles, int32_t optionsCount, void *callback, void *userdata) {
  if (optionTitles == (char **)0) return (LuaMenuItem *)0;

  lua_redirect_sync_game(FW_CALL(char *, (void), pd_getCurrentBundleID));
  LuaMenuItemList *list = FW_CALL(LuaMenuItemList *, (void), pd_getSystemMenu);
  int32_t overCap = list->count > 2;

  LuaMenuItem *item = overCap ? create_lua_menu_item_struct_ours((void *)0, title) : FW_CALL(LuaMenuItem *, (void *, char *), pd_newMenuItem, list, title);
  if (item == (LuaMenuItem *)0) return (LuaMenuItem *)0;
  item->type = kSystemMenuItemList;

  void *optsArr = FW_CALL(void *, (void *, int32_t), pd_realloc, (void *)0, 0xc);
  item->list = (SystemMenuValueList *)optsArr;
  FW_CALL(void, (void *, int32_t), pd_ptrArray_init, optsArr, 4);

  int32_t i;
  for (i = 0; i < optionsCount; i++) {
    void *labelHandle = FW_CALL(void *, (char *), pd_strdup, optionTitles[i]);
    FW_CALL(void, (void *, void *), pd_ptrArray_add, item->list, labelHandle);
  }

  item->callback = callback;
  item->userdata = userdata;
  if (overCap) lua_redirect_add(item);
  return item;
}

void capi_remove_menu_item_hook(LuaMenuItem *item) {
  lua_redirect_sync_game(FW_CALL(char *, (void), pd_getCurrentBundleID));

  if (lua_redirect_remove(item)) {
    FW_CALL(void, (LuaMenuItem *), pd_releaseMenuItem, item);
  } else {
    LuaMenuItemList *list = FW_CALL(LuaMenuItemList *, (void), pd_getSystemMenu);
    FW_CALL(void, (void *, LuaMenuItem *), pd_removeMenuItem, list, item);
  }
}

void capi_remove_all_menu_items_hook(void) {
  lua_redirect_sync_game(FW_CALL(char *, (void), pd_getCurrentBundleID));

  LuaMenuItemList *list = FW_CALL(LuaMenuItemList *, (void), pd_getSystemMenu);
  FW_CALL(void, (void *), pd_removeAllMenuItems, list);

  PtrArray *redirectArr = lua_redirect_array();
  uint32_t i;
  for (i = 0; i < redirectArr->count; i++) {
    FW_CALL(void, (LuaMenuItem *), pd_releaseMenuItem, (LuaMenuItem *)redirectArr->items[i]);
  }
  redirectArr->count = 0;
}

static void draw_custom_menu_image_during_transition(void *ctx, uint32_t customBgHandle) {
  uint32_t pattern[4]; // LCDPattern-shaped scratch buffer (16 bytes)
  uint32_t rect1Handle = *FW_PTR(uint32_t *, transitionRectHandle1);
  uint32_t rect2Handle = *FW_PTR(uint32_t *, transitionRectHandle2);
  float liveDimIntensity = *FW_PTR(float *, menuDimIntensity);
  uint8_t slidePhase = *FW_PTR(uint8_t *, menuSlidePosition);
  float patternPhase = 1.0f - 2.0f * liveDimIntensity;

  FW_CALL(void, (uint32_t *, uint32_t, uint32_t), LCDBitmap_clear, pattern, rect1Handle, 1);
  FW_CALL(void, (uint32_t *, uint32_t, uint32_t), LCDBitmap_clear, pattern, rect2Handle, 0);

  void *patternBitmap = FW_CALL(void *, (uint32_t, int32_t, int32_t, int32_t, float), LCDBitmap_fadeImage, rect2Handle, 7, 0, 0, patternPhase);
  if (patternBitmap != (void *)0) {
    int32_t tile;
    FW_CALL(void, (void *, uint32_t, uint32_t, int32_t *), LCDBitmap_getPattern, patternBitmap, slidePhase & 7, 0, &tile);
    FW_CALL(
      void,
      (uint32_t *, uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t *, int32_t, int32_t, int32_t, int32_t),
      LCDBitmap_fillRect,
      pattern,
      rect1Handle,
      0,
      0,
      0,
      400,
      240,
      &tile,
      0,
      400,
      0,
      240
    );
    FW_CALL(void, (void *), lcdbitmap_freeLCDBitmap, patternBitmap);
  }

  *(uint32_t *)((uint8_t *)ctx + 0x44) = rect1Handle;
  FW_CALL(void, (void *, uint32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t), LCD_drawBitmap, ctx, customBgHandle, -(int32_t)slidePhase, 0, 0, 0, 0);
  *(uint32_t *)((uint8_t *)ctx + 0x44) = 0;
}

static void redirect_page_cross_check(
  int32_t upPressed,
  int32_t downPressed,
  uint8_t preNavIndex,
  uint8_t postNavIndex,
  int32_t firstRedirectIdx,
  int32_t lastRedirectIdx,
  uint8_t *highlightedIndexPtr,
  uint32_t *redirectBackOffsetPtr,
  uint32_t redirectBackOffset,
  uint32_t maxRedirectBackOffset
) {
  if (downPressed != 0 && lastRedirectIdx >= 0 && (int32_t)preNavIndex <= lastRedirectIdx && (int32_t)postNavIndex > lastRedirectIdx && redirectBackOffset > 0) {
    uint32_t overshoot = (uint32_t)((int32_t)postNavIndex - lastRedirectIdx);
    if (overshoot > redirectBackOffset) overshoot = redirectBackOffset;
    *redirectBackOffsetPtr = redirectBackOffset - overshoot;
    *highlightedIndexPtr = (uint8_t)lastRedirectIdx;
  } else if (upPressed != 0 && firstRedirectIdx >= 0 && (int32_t)preNavIndex >= firstRedirectIdx && (int32_t)postNavIndex < firstRedirectIdx &&
             redirectBackOffset < maxRedirectBackOffset) {
    uint32_t overshoot = (uint32_t)(firstRedirectIdx - (int32_t)postNavIndex);
    uint32_t maxAdvance = maxRedirectBackOffset - redirectBackOffset;
    if (overshoot > maxAdvance) overshoot = maxAdvance;
    *redirectBackOffsetPtr = redirectBackOffset + overshoot;
    *highlightedIndexPtr = (uint8_t)firstRedirectIdx;
  }
}

void menu_render_frame(void) {
  uint8_t screenshotFlashActive = *FW_PTR(uint8_t *, screenshotFlashActive);
  if (screenshotFlashActive != 0) {
    FW_CALL(void, (uint32_t), menu_do_update, kButtonMenu);
    return;
  }

  int32_t checkFailed = FW_CALL(int32_t, (uint32_t), menu_buttonClicked, kButtonMenu);
  uint8_t *closeFlag = FW_PTR(uint8_t *, menuCloseFlag);
  int32_t bHeld = FW_CALL(int32_t, (uint32_t), gamepad_buttonIsDown, kButtonB);

  if (checkFailed != 0 || *closeFlag != 0 || bHeld != 0) {
    FW_CALL(void, (void), menu_cancelVolumeKeyTimer);
    FW_CALL(void, (uint32_t), pd_exitMenu, 1);
    *closeFlag = 0;
    return;
  }

  FillRectFn fillRect = FW_PTR(FillRectFn, LCD_fillRect);
  DimOverlayFn dimOverlay = FW_PTR(DimOverlayFn, menu_fillRectWithDitheredGray);

  void *ctx = FW_CALL(void *, (void), LCD_currentFrameBuffer);
  int8_t transitionPhase = *FW_PTR(int8_t *, menuTransitionPhase);

  MenuExtItem *extItems = FW_PTR(MenuExtItem *, g_menuExtItemsList);
  uint32_t extCount = *FW_PTR(uint32_t *, g_menuExtItemsCount);
  if (extCount > MAX_MENU_EXT_ITEMS) extCount = MAX_MENU_EXT_ITEMS;

  uint8_t *menuItemCountPtr = FW_PTR(uint8_t *, menuItemCount);
  uint8_t stockRowCount = *menuItemCountPtr;

  uint8_t *iconDynamicBoundaryPtr = FW_PTR(uint8_t *, iconDynamicBoundary);
  uint8_t trueIconDynamicBoundary = *iconDynamicBoundaryPtr;

  uint8_t realItemCount = trueIconDynamicBoundary;
  if (realItemCount > 6) realItemCount = 6;

  char **labelPtrs = FW_PTR(char **, menuItemLabelPtrs);
  void *listDescriptor = *FW_PTR(void **, menuItemListPtr);
  SystemMenuItem **itemsArray = (listDescriptor != (void *)0) ? *(SystemMenuItem ***)listDescriptor : (SystemMenuItem **)0;

  char *runningBundleId = FW_CALL(char *, (void), pd_getCurrentBundleID);
  int32_t isLauncher = (runningBundleId != (char *)0) && label_equals(runningBundleId, "com.panic.launcher");
  lua_redirect_sync_game(runningBundleId);

  PtrArray *luaRedirectArr = lua_redirect_array();
  uint32_t luaRedirectTotal = luaRedirectArr->count;
  uint32_t *redirectBackOffsetPtr = FW_RAM_PTR(uint32_t *, luaRedirectPageOffset, 4);
  uint32_t maxRedirectBackOffset = (luaRedirectTotal > MAX_LUA_REDIRECT_ITEMS) ? (luaRedirectTotal - MAX_LUA_REDIRECT_ITEMS) : 0;
  uint32_t redirectBackOffset = (transitionPhase == 1) ? 0 : *redirectBackOffsetPtr;
  if (redirectBackOffset > maxRedirectBackOffset) redirectBackOffset = maxRedirectBackOffset;
  *redirectBackOffsetPtr = redirectBackOffset;
  uint32_t redirectPageOffset = maxRedirectBackOffset - redirectBackOffset;
  uint32_t luaRedirectCount = luaRedirectTotal - redirectPageOffset;
  if (luaRedirectCount > MAX_LUA_REDIRECT_ITEMS) luaRedirectCount = MAX_LUA_REDIRECT_ITEMS;
  LuaMenuItem **luaRedirectItems = (LuaMenuItem **)luaRedirectArr->items + redirectPageOffset;

  uint8_t gameItemCount = realItemCount + (uint8_t)luaRedirectCount;

  VirtualRow virtualRows[MAX_VIRTUAL_ROWS];
  int32_t virtualCount = 0;
  {
    int32_t k;
    for (k = 0; k < (int32_t)realItemCount && virtualCount < MAX_VIRTUAL_ROWS; k++) {
      virtualRows[virtualCount].kind = kVirtualRowNative;
      virtualRows[virtualCount].nativeIndex = k;
      virtualCount++;
    }

    uint32_t lr;
    for (lr = 0; lr < luaRedirectCount && virtualCount < MAX_VIRTUAL_ROWS; lr++) {
      virtualRows[virtualCount].kind = kVirtualRowLuaRedirect;
      virtualRows[virtualCount].luaItem = luaRedirectItems[lr];
      virtualCount++;
    }

    for (; k < (int32_t)stockRowCount && virtualCount < MAX_VIRTUAL_ROWS; k++) {
      virtualRows[virtualCount].kind = kVirtualRowNative;
      virtualRows[virtualCount].nativeIndex = k;
      virtualCount++;
    }

    uint32_t e;
    for (e = 0; e < extCount; e++) {
      MenuExtItem *item = &extItems[e];
      if (item->visibility == (uint32_t)kMenuExtVisibilityLauncher && !isLauncher) continue;
      if (item->visibility == (uint32_t)kMenuExtVisibilityGame && isLauncher) continue;
      if (virtualCount >= MAX_VIRTUAL_ROWS) break;

      int32_t insertAt = virtualCount;
      if (item->anchorLabel != (char *)0) {
        int32_t v;
        for (v = (int32_t)realItemCount; v < virtualCount; v++) {
          char *rowLabel;
          if (virtualRows[v].kind == kVirtualRowExt) {
            rowLabel = virtualRows[v].extItem->label;
          } else if (virtualRows[v].kind == kVirtualRowLuaRedirect) {
            rowLabel = virtualRows[v].luaItem->title;
          } else {
            rowLabel = labelPtrs[virtualRows[v].nativeIndex];
          }
          if (rowLabel != (char *)0 && anchor_label_matches(rowLabel, item->anchorLabel)) {
            insertAt = (item->anchorBefore != 0) ? v : v + 1;
            break;
          }
        }
      }

      int32_t v;
      for (v = virtualCount; v > insertAt; v--) virtualRows[v] = virtualRows[v - 1];
      virtualRows[insertAt].kind = kVirtualRowExt;
      virtualRows[insertAt].extItem = item;
      virtualCount++;
    }
  }

  uint8_t totalRowCount = (uint8_t)virtualCount;
  *menuItemCountPtr = totalRowCount;
  *iconDynamicBoundaryPtr = gameItemCount;

  int32_t firstRedirectIdx = -1, lastRedirectIdx = -1;
  {
    int32_t idx;
    for (idx = 0; idx < virtualCount; idx++) {
      if (virtualRows[idx].kind == kVirtualRowLuaRedirect) {
        if (firstRedirectIdx < 0) firstRedirectIdx = idx;
        lastRedirectIdx = idx;
      }
    }
  }

  // selection / input handling
  {
    uint8_t *highlightedIndexPtr = FW_PTR(uint8_t *, menuHighlightedIndex);

    if (transitionPhase == 1) {
      *highlightedIndexPtr = gameItemCount;

      uint8_t initialScroll = 0;
      if (!isLauncher && gameItemCount > 3) {
        initialScroll = (uint8_t)(gameItemCount - 3);
      }
      *FW_RAM_PTR(uint8_t *, menuScrollOffset, 1) = initialScroll;
    } else if (transitionPhase == 0) {
      uint8_t preNavIndex = *highlightedIndexPtr;

      int32_t upPressed = FW_CALL(int32_t, (uint32_t), gamepad_buttonWasPushed, kButtonUp);
      int32_t downPressed = 0;
      if (upPressed != 0) {
        FW_CALL(void, (void), menu_selectPreviousMenuItem);
      } else {
        downPressed = FW_CALL(int32_t, (uint32_t), gamepad_buttonWasPushed, kButtonDown);
        if (downPressed != 0) {
          FW_CALL(void, (void), menu_selectNextMenuItem);
        }
      }

      if (upPressed != 0 || downPressed != 0) {
        uint8_t postNavIndex = *highlightedIndexPtr;

        redirect_page_cross_check(
          upPressed,
          downPressed,
          preNavIndex,
          postNavIndex,
          firstRedirectIdx,
          lastRedirectIdx,
          highlightedIndexPtr,
          redirectBackOffsetPtr,
          redirectBackOffset,
          maxRedirectBackOffset
        );
      }

      uint8_t highlightedIndex = *highlightedIndexPtr;

      uint8_t *leftPendingFlag = FW_RAM_PTR(uint8_t *, leftAdjustPendingFlag, 1);
      uint8_t *rightPendingFlag = FW_RAM_PTR(uint8_t *, rightAdjustPendingFlag, 1);

      int32_t isVolumeRow = virtualRows[highlightedIndex].kind == kVirtualRowNative && virtualRows[highlightedIndex].nativeIndex == (int32_t)realItemCount;

      if (isVolumeRow) {
        const int32_t holdFramesToJump = 20;
        const uint8_t holdJumpedSentinel = 0xFF;
        int32_t leftHeldNow = FW_CALL(int32_t, (uint32_t), gamepad_buttonIsDown, kButtonLeft);
        int32_t rightHeldNow = FW_CALL(int32_t, (uint32_t), gamepad_buttonIsDown, kButtonRight);
        if (leftHeldNow != 0 || rightHeldNow != 0) {
          int32_t counter = (int32_t)*leftPendingFlag;
          if (counter == 0) {
            adjust_volume_by_one_bar(leftHeldNow != 0 ? -1 : 1);
            counter = 1;
          } else if (counter != (int32_t)holdJumpedSentinel) {
            counter++;
            if (counter >= holdFramesToJump) {
              set_volume_bars(leftHeldNow != 0 ? 0 : 11);
              counter = (int32_t)holdJumpedSentinel;
            }
          }
          *leftPendingFlag = (uint8_t)counter;
        } else {
          *leftPendingFlag = 0;
        }
      } else if (highlightedIndex < realItemCount) {
        int32_t leftPressed = FW_CALL(int32_t, (uint32_t), gamepad_buttonWasPushed, kButtonLeft);
        if (leftPressed != 0) {
          *leftPendingFlag = 1;
        } else {
          int32_t rightPressed = FW_CALL(int32_t, (uint32_t), gamepad_buttonWasPushed, kButtonRight);
          if (rightPressed != 0) {
            *rightPendingFlag = 1;
          }
        }

        if (*leftPendingFlag != 0) {
          int32_t leftHeld = FW_CALL(int32_t, (uint32_t), gamepad_buttonIsDown, kButtonLeft);
          if (leftHeld == 0) {
            *leftPendingFlag = 0;
            FW_CALL(void, (int32_t), menu_leftRightOffsetAction, -1);
          }
        }
        if (*rightPendingFlag != 0) {
          int32_t rightHeld = FW_CALL(int32_t, (uint32_t), gamepad_buttonIsDown, kButtonRight);
          if (rightHeld == 0) {
            *rightPendingFlag = 0;
            FW_CALL(void, (int32_t), menu_leftRightOffsetAction, 1);
          }
        }
      } else if (virtualRows[highlightedIndex].kind == kVirtualRowExt) {
        MenuExtItem *adjustedItem = virtualRows[highlightedIndex].extItem;

        int32_t leftPressed = FW_CALL(int32_t, (uint32_t), gamepad_buttonWasPushed, kButtonLeft);
        if (leftPressed != 0) {
          *leftPendingFlag = 1;
        } else {
          int32_t rightPressed = FW_CALL(int32_t, (uint32_t), gamepad_buttonWasPushed, kButtonRight);
          if (rightPressed != 0) {
            *rightPendingFlag = 1;
          }
        }

        if (*leftPendingFlag != 0) {
          int32_t leftHeld = FW_CALL(int32_t, (uint32_t), gamepad_buttonIsDown, kButtonLeft);
          if (leftHeld == 0) {
            *leftPendingFlag = 0;
            if (adjustedItem->type == (uint32_t)kMenuExtItemList) {
              menu_ext_list_cycle(adjustedItem, -1);
              FW_CALL(void, (uint32_t, uint32_t, uint32_t, int32_t), pd_playSystemSound, 1, 0, 0, 0);
            }
          }
        }
        if (*rightPendingFlag != 0) {
          int32_t rightHeld = FW_CALL(int32_t, (uint32_t), gamepad_buttonIsDown, kButtonRight);
          if (rightHeld == 0) {
            *rightPendingFlag = 0;
            if (adjustedItem->type == (uint32_t)kMenuExtItemList) {
              menu_ext_list_cycle(adjustedItem, 1);
              FW_CALL(void, (uint32_t, uint32_t, uint32_t, int32_t), pd_playSystemSound, 0, 0, 0, 0);
            }
          }
        }
      } else if (virtualRows[highlightedIndex].kind == kVirtualRowLuaRedirect) {
        LuaMenuItem *adjustedItem = virtualRows[highlightedIndex].luaItem;

        int32_t leftPressed = FW_CALL(int32_t, (uint32_t), gamepad_buttonWasPushed, kButtonLeft);
        if (leftPressed != 0) {
          *leftPendingFlag = 1;
        } else {
          int32_t rightPressed = FW_CALL(int32_t, (uint32_t), gamepad_buttonWasPushed, kButtonRight);
          if (rightPressed != 0) {
            *rightPendingFlag = 1;
          }
        }

        if (*leftPendingFlag != 0) {
          int32_t leftHeld = FW_CALL(int32_t, (uint32_t), gamepad_buttonIsDown, kButtonLeft);
          if (leftHeld == 0) {
            *leftPendingFlag = 0;
            if (adjustedItem->type == kSystemMenuItemList) {
              lua_redirect_list_cycle(adjustedItem, -1);
              FW_CALL(void, (uint32_t, uint32_t, uint32_t, int32_t), pd_playSystemSound, 1, 0, 0, 0);
            }
          }
        }
        if (*rightPendingFlag != 0) {
          int32_t rightHeld = FW_CALL(int32_t, (uint32_t), gamepad_buttonIsDown, kButtonRight);
          if (rightHeld == 0) {
            *rightPendingFlag = 0;
            if (adjustedItem->type == kSystemMenuItemList) {
              lua_redirect_list_cycle(adjustedItem, 1);
              FW_CALL(void, (uint32_t, uint32_t, uint32_t, int32_t), pd_playSystemSound, 0, 0, 0, 0);
            }
          }
        }
      }

      int32_t aPressed = FW_CALL(int32_t, (uint32_t), gamepad_buttonWasPushed, kButtonA);
      uint8_t *confirmPendingFlag = FW_RAM_PTR(uint8_t *, confirmPendingFlag, 1);
      uint8_t *navGate = FW_PTR(uint8_t *, iconRowNavGate);
      if (aPressed != 0) {
        *confirmPendingFlag = 1;
      }
      if (*confirmPendingFlag != 0) {
        int32_t aHeld = FW_CALL(int32_t, (uint32_t), gamepad_buttonIsDown, kButtonA);
        *navGate = (aHeld != 0) ? 1 : 0;
        if (aHeld == 0) {
          *confirmPendingFlag = 0;
          if (virtualRows[highlightedIndex].kind == kVirtualRowExt) {
            MenuExtItem *confirmedItem = virtualRows[highlightedIndex].extItem;
            if (confirmedItem->type == (uint32_t)kMenuExtItemList) {
              menu_ext_list_cycle(confirmedItem, 1);
              FW_CALL(void, (uint32_t, uint32_t, uint32_t, int32_t), pd_playSystemSound, 2, 0, 0, 0);
            } else if (confirmedItem->type == (uint32_t)kMenuExtItemCheckbox) {
              menu_ext_checkbox_toggle(confirmedItem);
              FW_CALL(void, (uint32_t, uint32_t, uint32_t, int32_t), pd_playSystemSound, 2, 0, 0, 0);
            } else {
              ConfirmHandlerFn confirmFn = confirmedItem->onConfirm;
              if (confirmFn != (ConfirmHandlerFn)0) {
                confirmFn();
                FW_CALL(void, (uint32_t, uint32_t, uint32_t, int32_t), pd_playSystemSound, 2, 0, 0, 0);
              }
            }
          } else if (virtualRows[highlightedIndex].kind == kVirtualRowLuaRedirect) {
            LuaMenuItem *confirmedItem = virtualRows[highlightedIndex].luaItem;
            if (confirmedItem->type == kSystemMenuItemList) {
              lua_redirect_list_cycle(confirmedItem, 1);
            } else if (confirmedItem->type == kSystemMenuItemCheckbox) {
              lua_redirect_checkbox_toggle(confirmedItem);
            } else {
              invoke_lua_redirect_item_callback(confirmedItem);
              *closeFlag = 1;
            }
            FW_CALL(void, (uint32_t, uint32_t, uint32_t, int32_t), pd_playSystemSound, 2, 0, 0, 0);
          } else {
            uint32_t *dispatchTable = FW_PTR(uint32_t *, confirmDispatchTable);
            uint32_t handlerAddr = dispatchTable[virtualRows[highlightedIndex].nativeIndex];
            if (handlerAddr != 0) {
              ConfirmHandlerFn handler = (ConfirmHandlerFn)handlerAddr;
              handler();
            }
          }
        }
      } else {
        *navGate = 0;
      }
    }
  }

  if (transitionPhase != 2) {
    float *crankAccumPtr = FW_PTR(float *, crankScrollAccumulator);
    float crankDelta = FW_CALL(float, (void), pd_getCrankChange);
    float crankAccum = *crankAccumPtr + crankDelta;
    int32_t crankUpPressed = 0, crankDownPressed = 0;
    if (crankAccum > 36.0f) {
      crankAccum = 0.0f;
      crankDownPressed = 1;
    } else if (crankAccum < -36.0f) {
      crankAccum = 0.0f;
      crankUpPressed = 1;
    }
    *crankAccumPtr = crankAccum;

    if (crankUpPressed != 0 || crankDownPressed != 0) {
      uint8_t *crankHighlightedIndexPtr = FW_PTR(uint8_t *, menuHighlightedIndex);
      uint8_t crankPreNavIndex = *crankHighlightedIndexPtr;
      if (crankUpPressed != 0) {
        FW_CALL(void, (void), menu_selectPreviousMenuItem);
      } else {
        FW_CALL(void, (void), menu_selectNextMenuItem);
      }
      uint8_t crankPostNavIndex = *crankHighlightedIndexPtr;
      redirect_page_cross_check(
        crankUpPressed,
        crankDownPressed,
        crankPreNavIndex,
        crankPostNavIndex,
        firstRedirectIdx,
        lastRedirectIdx,
        crankHighlightedIndexPtr,
        redirectBackOffsetPtr,
        redirectBackOffset,
        maxRedirectBackOffset
      );
    }
  }

  {
    int8_t *bounceCounterPtr = FW_PTR(int8_t *, navAutoRepeatDebounce);
    int8_t bounceCounter = *bounceCounterPtr;
    if (bounceCounter > 0) {
      *bounceCounterPtr = bounceCounter - 1;
    } else if (bounceCounter < 0) {
      *bounceCounterPtr = bounceCounter + 1;
    }
  }

  {
    const int32_t statusCheckIntervalFrames = 20;
    uint8_t *statusCheckCounter = FW_RAM_PTR(uint8_t *, statusCheckCounter, 1);
    if (*statusCheckCounter == 0) {
      FW_CALL(void, (void), menu_updateBatteryChargingStatus);
      *statusCheckCounter = (uint8_t)statusCheckIntervalFrames;
    } else {
      *statusCheckCounter = (uint8_t)(*statusCheckCounter - 1);
    }
  }

  uint8_t *scrollOffsetPtr = FW_RAM_PTR(uint8_t *, menuScrollOffset, 1);
  {
    uint8_t highlightedIndex = *FW_PTR(uint8_t *, menuHighlightedIndex);
    uint8_t scrollOffset = *scrollOffsetPtr;
    if (highlightedIndex < scrollOffset) {
      scrollOffset = highlightedIndex;
    } else if (highlightedIndex >= (uint8_t)(scrollOffset + MENU_VISIBLE_ROWS)) {
      scrollOffset = (uint8_t)(highlightedIndex - MENU_VISIBLE_ROWS + 1);
    }
    if (totalRowCount > MENU_VISIBLE_ROWS && scrollOffset > (uint8_t)(totalRowCount - MENU_VISIBLE_ROWS)) {
      scrollOffset = (uint8_t)(totalRowCount - MENU_VISIBLE_ROWS);
    }
    *scrollOffsetPtr = scrollOffset;
  }

  int16_t panelXBase = *FW_PTR(int16_t *, menuPanelXBase);
  uint8_t *bgDescriptor = FW_PTR(uint8_t *, menuBgPanelDescriptor);
  uint32_t bgBitmapHandle = *(uint32_t *)(bgDescriptor + 0x38);
  int16_t iconRowSlide = *FW_PTR(int16_t *, iconRowSlidePosition);

  FW_CALL(void, (void *, uint32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t), LCD_drawBitmap, ctx, bgBitmapHandle, 0, 0, 0, 0, 0);

  const int32_t borderWidth = 2;
  uint32_t customMenuBgHandle = *FW_PTR(uint32_t *, menuSecondaryBgBitmap);
  if (transitionPhase == 0) {
    if (customMenuBgHandle == 0) {
      dimOverlay(ctx, 200, 0.5f);
    } else {
      uint8_t customBgSlidePos = *FW_PTR(uint8_t *, menuSecondaryBgSlidePos);
      FW_CALL(void, (void *, uint32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t), LCD_drawBitmap, ctx, customMenuBgHandle, -(int32_t)customBgSlidePos, 0, 0, 0, 0);
    }

    fillRect(ctx, 200, 0, 200, 240, kColorWhite);
    fillRect(ctx, 200, 0, borderWidth, 240, kColorBlack);
  } else {
    if (customMenuBgHandle == 0) {
      float liveDimIntensity = *FW_PTR(float *, menuDimIntensity);
      dimOverlay(ctx, 400, liveDimIntensity);
    } else {
      draw_custom_menu_image_during_transition(ctx, customMenuBgHandle);
    }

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

    int32_t borderQuad[8];
    borderQuad[0] = quad[0] - borderWidth;
    borderQuad[1] = 0;
    borderQuad[2] = quad[2] - borderWidth;
    borderQuad[3] = 240;
    borderQuad[4] = 1000;
    borderQuad[5] = 240;
    borderQuad[6] = 1000;
    borderQuad[7] = 0;
    FW_CALL(void, (void *, int32_t, int32_t *, LCDSolidColor, LCDPolygonFillRule), LCD_fillPolygon, ctx, 4, borderQuad, kColorBlack, kPolygonFillNonZero);

    FW_CALL(void, (void *, int32_t, int32_t *, LCDSolidColor, LCDPolygonFillRule), LCD_fillPolygon, ctx, 4, quad, kColorWhite, kPolygonFillNonZero);
  }

  uint8_t iconRowFlags = *FW_PTR(uint8_t *, menuIconRowFlags);

  // menu items
  if ((iconRowFlags & 0x22) != 0) {
    DrawTextFn drawText = FW_PTR(DrawTextFn, LCD_drawText);
    StrLenFn strLen = FW_PTR(StrLenFn, strlen);
    SetClipRectFn setClipRect = FW_PTR(SetClipRectFn, LCD_setClipRect);

    void *activeFont = FW_CALL(void *, (void *), systemassets_getCustomMenuTitleFont, ctx);
    void *listValueFont = FW_CALL(void *, (void), systemassets_getCustomMenuMessageFont);
    void *defaultListFont = *FW_PTR(void **, menuDefaultListFont);
    void *checkedIcon = *FW_PTR(void **, checkmarkIconChecked);
    void *uncheckedIcon = *FW_PTR(void **, checkmarkIconUnchecked);

    VolumeBarAnimState volumeBarAnim = advance_volume_bar_anim(transitionPhase == 1);

    uint8_t highlightedIndex = *FW_PTR(uint8_t *, menuHighlightedIndex);

    const int32_t itemPadding = 10;
    const int32_t itemWidth = 190;

    const int32_t bmWidth = 400;
    const int32_t bmHeight = 240;
    const int32_t bmRowBytes = (bmWidth + 7) / 8;
    uint32_t contentBitmap = FW_CALL(uint32_t, (int32_t, int32_t, int32_t), lcdbitmap_emptyLCDBitmap, bmWidth, bmHeight, 1);
    uint32_t maskBitmap = FW_CALL(uint32_t, (int32_t, int32_t, int32_t), lcdbitmap_emptyLCDBitmap, bmWidth, bmHeight, 0);

    if (contentBitmap != 0 && maskBitmap != 0) {
      uint32_t fakeCtx[20];
      uint32_t maskCtx[20];
      int32_t z;
      for (z = 0; z < 20; z++) {
        fakeCtx[z] = 0;
        maskCtx[z] = 0;
      }
      fakeCtx[0] = contentBitmap;
      maskCtx[0] = maskBitmap;
      setClipRect(fakeCtx, 0, bmWidth, 0, bmHeight);
      setClipRect(maskCtx, 0, bmWidth, 0, bmHeight);

      fillRect(fakeCtx, 0, 0, bmWidth, bmHeight, kColorWhite);

      fillRect(maskCtx, 0, 0, bmWidth, bmHeight, kColorBlack);
      if (transitionPhase == 0) {
        fillRect(maskCtx, 200 + borderWidth, 0, 200 - borderWidth, bmHeight, kColorWhite);
      } else {
        int32_t maskQuad[8];
        maskQuad[0] = (int32_t)panelXBase + 200;
        maskQuad[1] = 0;
        maskQuad[2] = (int32_t)iconRowSlide;
        maskQuad[3] = bmHeight;
        maskQuad[4] = 1000;
        maskQuad[5] = bmHeight;
        maskQuad[6] = 1000;
        maskQuad[7] = 0;
        FW_CALL(void, (void *, int32_t, int32_t *, LCDSolidColor, LCDPolygonFillRule), LCD_fillPolygon, maskCtx, 4, maskQuad, kColorWhite, kPolygonFillNonZero);
      }

      uint8_t scrollOffset = *scrollOffsetPtr;
      int32_t scrollPixelBase = FW_CALL(int32_t, (int32_t), menu_selectionTopForRow, (int32_t)scrollOffset) - FW_CALL(int32_t, (int32_t), menu_selectionTopForRow, 0);

      int32_t drawEnd = (int32_t)scrollOffset + MENU_VISIBLE_ROWS;
      if (drawEnd > (int32_t)totalRowCount) drawEnd = (int32_t)totalRowCount;

      int32_t itemY = 5;
      int32_t i;
      int32_t haveSelectionRect = 0;
      int32_t selX = 0;
      int32_t selY = 0;
      int32_t selH = 0;
      for (i = (int32_t)scrollOffset; i < drawEnd; i++) {
        float term1 = ((float)itemY - 6.0f) / 228.0f;
        float panelXBaseScaled = (float)panelXBase * (1.0f + term1);
        float slideTerm = (float)((int32_t)iconRowSlide - 200) * term1;
        int32_t itemX = (int32_t)(panelXBaseScaled + slideTerm + 214.0f);

        fillRect(fakeCtx, itemX - itemPadding, itemY, itemWidth, 31, kColorWhite);

        MenuExtItem *extItem = (virtualRows[i].kind == kVirtualRowExt) ? virtualRows[i].extItem : (MenuExtItem *)0;
        LuaMenuItem *luaItem = (virtualRows[i].kind == kVirtualRowLuaRedirect) ? virtualRows[i].luaItem : (LuaMenuItem *)0;
        char *label;
        if (extItem != (MenuExtItem *)0) {
          label = extItem->label;
        } else if (luaItem != (LuaMenuItem *)0) {
          label = luaItem->title;
        } else if (i < (int32_t)realItemCount) {
          label = labelPtrs[i];
        } else {
          label = labelPtrs[virtualRows[i].nativeIndex];
        }
        int32_t hasValueColumn;
        int32_t isListValueType;
        if (extItem != (MenuExtItem *)0) {
          hasValueColumn = (extItem->type == (uint32_t)kMenuExtItemCheckbox || extItem->type == (uint32_t)kMenuExtItemList);
          isListValueType = (extItem->type == (uint32_t)kMenuExtItemList);
        } else if (luaItem != (LuaMenuItem *)0) {
          hasValueColumn = (luaItem->type == kSystemMenuItemCheckbox || luaItem->type == kSystemMenuItemList);
          isListValueType = (luaItem->type == kSystemMenuItemList);
        } else {
          hasValueColumn = (i < (int32_t)realItemCount && (itemsArray[i]->type == kSystemMenuItemCheckbox || itemsArray[i]->type == kSystemMenuItemList));
          isListValueType = (i < (int32_t)realItemCount && itemsArray[i]->type == kSystemMenuItemList);
        }

        char *currentValueLabel = (char *)0;
        if (isListValueType) {
          if (extItem != (MenuExtItem *)0) {
            int32_t listIndex = *extItem->valuePtr;
            if (listIndex < 0 || (uint32_t)listIndex >= extItem->listCount) {
              listIndex = 0;
              *extItem->valuePtr = 0;
            }
            currentValueLabel = extItem->listLabels[listIndex];
          } else if (luaItem != (LuaMenuItem *)0) {
            int32_t listIndex = luaItem->value;
            SystemMenuValueList *list = luaItem->list;
            if (listIndex >= 0 && list != (SystemMenuValueList *)0 && (uint32_t)listIndex < list->count) {
              currentValueLabel = list->labels[listIndex];
            }
          } else {
            SystemMenuItem *item = itemsArray[i];
            int32_t listIndex = item->value;
            SystemMenuValueList *list = item->list;
            if (listIndex >= 0 && list != (SystemMenuValueList *)0 && (uint32_t)listIndex < list->count) {
              currentValueLabel = list->labels[listIndex];
            }
          }
        }
        int32_t currentValueLen = 0;
        int32_t currentValueWidth = 0;
        if (currentValueLabel != (char *)0) {
          currentValueLen = strLen(currentValueLabel);
          currentValueWidth = FW_CALL(
            int32_t,
            (void *, void *, int32_t, int32_t, int32_t, int32_t, void *),
            LCD_getTextSize,
            listValueFont,
            currentValueLabel,
            currentValueLen,
            kUTF8Encoding,
            0,
            0,
            (void *)0
          );
        }

        int32_t labelWidth = 0;
        if (label != (char *)0) {
          void *font = (i < (int32_t)realItemCount) ? activeFont : defaultListFont;
          int32_t labelLen = strLen(label);
          int32_t labelMaxWidth;
          if (!hasValueColumn) {
            labelMaxWidth = 174;
          } else if (isListValueType) {
            labelMaxWidth = 174 - currentValueWidth - 4;
            if (labelMaxWidth < 0) labelMaxWidth = 0;
          } else {
            labelMaxWidth = 150;
          }
          int32_t fullWidth =
            FW_CALL(int32_t, (void *, void *, int32_t, int32_t, int32_t, int32_t, void *), LCD_getTextSize, font, label, labelLen, kUTF8Encoding, 0, 0, (void *)0);
          int32_t drawLen = labelLen;
          if (fullWidth > labelMaxWidth) {
            int32_t lo = 0;
            int32_t hi = labelLen;
            while (lo < hi) {
              int32_t mid = (lo + hi + 1) / 2;
              int32_t w = FW_CALL(int32_t, (void *, void *, int32_t, int32_t, int32_t, int32_t, void *), LCD_getTextSize, font, label, mid, kUTF8Encoding, 0, 0, (void *)0);
              if (w <= labelMaxWidth) lo = mid;
              else hi = mid - 1;
            }
            drawLen = lo;
            while (drawLen > 0 && ((uint8_t)label[drawLen] & 0xC0) == 0x80) drawLen--;
          }
          labelWidth = drawText(fakeCtx, font, label, drawLen, kUTF8Encoding, itemX, itemY, 0, 0, 0, kWrapClip);
        }

        if (i < (int32_t)realItemCount) {
          SystemMenuItem *item = itemsArray[i];
          if (item->type == kSystemMenuItemCheckbox) {
            void *icon = (item->value > 0) ? checkedIcon : uncheckedIcon;
            FW_CALL(void, (void *, uint32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t), LCD_drawBitmap, fakeCtx, (uint32_t)icon, itemX + 154, itemY + 3, 0, 0, 0);
          } else if (item->type == kSystemMenuItemList) {
            if (currentValueLabel != (char *)0) {
              int32_t valueX = itemX + 0xae - currentValueWidth;
              setClipRect(fakeCtx, itemX + labelWidth + 4, itemX + 0xae, 0, bmHeight);
              drawText(fakeCtx, listValueFont, currentValueLabel, currentValueLen, kUTF8Encoding, valueX, itemY + 7, 0, 0, 0, kWrapClip);
              setClipRect(fakeCtx, 0, bmWidth, 0, bmHeight);
            }
          }
        } else if (extItem != (MenuExtItem *)0) {
          if (extItem->type == (uint32_t)kMenuExtItemCheckbox) {
            void *icon = (*extItem->valuePtr > 0) ? checkedIcon : uncheckedIcon;
            FW_CALL(void, (void *, uint32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t), LCD_drawBitmap, fakeCtx, (uint32_t)icon, itemX + 154, itemY + 3, 0, 0, 0);
          } else if (extItem->type == (uint32_t)kMenuExtItemList) {
            if (currentValueLabel != (char *)0) {
              int32_t valueX = itemX + 0xae - currentValueWidth;
              setClipRect(fakeCtx, itemX + labelWidth + 4, itemX + 0xae, 0, bmHeight);
              drawText(fakeCtx, listValueFont, currentValueLabel, currentValueLen, kUTF8Encoding, valueX, itemY + 7, 0, 0, 0, kWrapClip);
              setClipRect(fakeCtx, 0, bmWidth, 0, bmHeight);
            }
          }
        } else if (luaItem != (LuaMenuItem *)0) {
          if (luaItem->type == kSystemMenuItemCheckbox) {
            void *icon = (luaItem->value > 0) ? checkedIcon : uncheckedIcon;
            FW_CALL(void, (void *, uint32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t), LCD_drawBitmap, fakeCtx, (uint32_t)icon, itemX + 154, itemY + 3, 0, 0, 0);
          } else if (luaItem->type == kSystemMenuItemList) {
            if (currentValueLabel != (char *)0) {
              int32_t valueX = itemX + 0xae - currentValueWidth;
              setClipRect(fakeCtx, itemX + labelWidth + 4, itemX + 0xae, 0, bmHeight);
              drawText(fakeCtx, listValueFont, currentValueLabel, currentValueLen, kUTF8Encoding, valueX, itemY + 7, 0, 0, 0, kWrapClip);
              setClipRect(fakeCtx, 0, bmWidth, 0, bmHeight);
            }
          }
        } else if (label != (char *)0 && label_equals(label, "volume")) {
          int32_t barX = itemX + 122;
          int32_t barBaseY = itemY + 25;
          int32_t loBar = (volumeBarAnim.oldBars < volumeBarAnim.newBars) ? volumeBarAnim.oldBars : volumeBarAnim.newBars;
          int32_t hiBar = (volumeBarAnim.oldBars < volumeBarAnim.newBars) ? volumeBarAnim.newBars : volumeBarAnim.oldBars;
          int32_t growing = (volumeBarAnim.newBars > volumeBarAnim.oldBars);
          int32_t bar;
          for (bar = 0; bar < 11; bar++) {
            const int32_t barWidth = 4;
            const int32_t barSpacing = 1;
            const int32_t barStep = barWidth + barSpacing;

            int32_t barHeight = 4 + bar * 2;

            if (bar >= loBar && bar < hiBar) {
              int32_t dist;
              for (dist = 0; dist < barHeight; dist += 2) {
                fillRect(fakeCtx, barX + bar * barStep, barBaseY - 1 - dist, barWidth, 1, kColorBlack);
              }
              int32_t numerator = growing ? volumeBarAnim.progressNumerator : (volumeBarAnim.progressDenominator - volumeBarAnim.progressNumerator);
              int32_t solidHeight = (barHeight * numerator) / volumeBarAnim.progressDenominator;
              if (solidHeight > 0) {
                fillRect(fakeCtx, barX + bar * barStep, barBaseY - solidHeight, barWidth, solidHeight, kColorBlack);
              }
            } else if (bar < volumeBarAnim.newBars) {
              fillRect(fakeCtx, barX + bar * barStep, barBaseY - barHeight, barWidth, barHeight, kColorBlack);
            } else {
              int32_t dist;
              for (dist = 0; dist < barHeight; dist += 2) {
                fillRect(fakeCtx, barX + bar * barStep, barBaseY - 1 - dist, barWidth, 1, kColorBlack);
              }
            }
          }
        }

        if (i == (int32_t)highlightedIndex) {
          selX = itemX - 8;

          int8_t slidePhase = *FW_PTR(int8_t *, menuSlidePhase);
          if (slidePhase == 2) {
            int8_t bounceCounter = *FW_PTR(int8_t *, navAutoRepeatDebounce);
            selY = itemY - 1;
            if (bounceCounter < 2) {
              if (bounceCounter < -1) {
                selH = 34;
                selY += 1;
              } else {
                selH = 32;
              }
            } else {
              selH = 34;
              selY -= 3;
            }
          } else {
            int16_t slideY = (int16_t)(*FW_PTR(int16_t *, menuSlideY) - scrollPixelBase);
            selH = 34;
            selY = slideY + 1;
            if (slidePhase != 1) {
              selY -= 2;
            }
          }

          haveSelectionRect = 1;
        }

        int32_t rowAdvance = 31;
        if (gameItemCount != 0 && i == (int32_t)gameItemCount - 1 && redirectBackOffset == 0) {
          fillRect(fakeCtx, itemX - 2, itemY + 33, 178, 2, kColorBlack);
          rowAdvance = 39;
        }

        itemY += rowAdvance;
      }

      if (haveSelectionRect) {
        FW_CALL(void, (void *, int32_t, int32_t, int32_t), menu_drawSelectionRect, fakeCtx, selX, selY, selH);
      }

      if (totalRowCount > MENU_VISIBLE_ROWS) {
        const int32_t barGap = 1;
        const int32_t barWidth = 2;
        const int32_t trackTop = 5;
        int32_t trackHeight = MENU_VISIBLE_ROWS * 31 - 1;
        int32_t dividerLocalRow = (redirectBackOffset == 0) ? (int32_t)gameItemCount - 1 : -1;
        if (dividerLocalRow >= (int32_t)scrollOffset && dividerLocalRow < (int32_t)scrollOffset + MENU_VISIBLE_ROWS - 1) {
          trackHeight += 8;
        }

        const int32_t barX = 400 - barWidth + panelXBase - barGap;

        int32_t trueTotalRowCount = (int32_t)totalRowCount + (int32_t)maxRedirectBackOffset;
        int32_t trueScrollOffset = (int32_t)scrollOffset;
        if (firstRedirectIdx >= 0 && trueScrollOffset >= firstRedirectIdx) {
          trueScrollOffset += (int32_t)redirectPageOffset;
        }

        int32_t thumbHeight = (trackHeight * MENU_VISIBLE_ROWS) / trueTotalRowCount;
        const int32_t minThumbHeight = 10;
        if (thumbHeight < minThumbHeight) thumbHeight = minThumbHeight;
        if (thumbHeight > trackHeight) thumbHeight = trackHeight;

        int32_t scrollRange = trueTotalRowCount - MENU_VISIBLE_ROWS;
        int32_t thumbTravel = trackHeight - thumbHeight;
        int32_t thumbY = trackTop + ((scrollRange > 0) ? (trueScrollOffset * thumbTravel) / scrollRange : 0);

        fillRect(fakeCtx, barX, thumbY, barWidth, thumbHeight, kColorBlack);
      }

      uint8_t *contentPixels = (uint8_t *)(contentBitmap + 0x10);
      uint8_t *contentMaskPlane = contentPixels + bmHeight * bmRowBytes;
      uint8_t *maskPixels = (uint8_t *)(maskBitmap + 0x10);
      int32_t copyBytes = bmHeight * bmRowBytes;
      int32_t b;
      for (b = 0; b < copyBytes; b++) {
        contentMaskPlane[b] = maskPixels[b];
      }
      uint8_t *contentFlags = (uint8_t *)(contentBitmap + 0xe);
      *contentFlags = *contentFlags | 0x1;

      FW_CALL(void, (void *, uint32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t), LCD_drawBitmap, ctx, contentBitmap, 0, 0, 0, 0, 0);
    }

    if (maskBitmap != 0) {
      FW_CALL(void, (uint32_t), lcdbitmap_freeLCDBitmap, maskBitmap);
    }
    if (contentBitmap != 0) {
      FW_CALL(void, (uint32_t), lcdbitmap_freeLCDBitmap, contentBitmap);
    }
  }

  {
    // clock
    if ((iconRowFlags & 0x24) != 0) {
      DrawTextFn drawText = FW_PTR(DrawTextFn, LCD_drawText);
      StrLenFn strLen = FW_PTR(StrLenFn, strlen);
      FormatStringBufferFn formatStringBuffer = FW_PTR(FormatStringBufferFn, snprintf);

      int32_t clockX = (int32_t)iconRowSlide + 14;
      fillRect(ctx, clockX, 215, 58, 20, kColorWhite);

      uint8_t timeBuf[24];
      FW_CALL(void, (void *), GetTime, timeBuf);
      uint8_t hour = timeBuf[5];
      uint8_t minute = timeBuf[6];
      uint8_t second = timeBuf[7];

      int32_t colonBlinkOn = (second & 1) == 0;

      int32_t hour12 = (int32_t)hour % 12;
      if (hour12 == 0) hour12 = 12;

      char textBuf[8];
      void *font = *FW_PTR(void **, statusBarFontHandle);
      void *hourFmt = FW_PTR(void *, hourFormatStr);
      formatStringBuffer(textBuf, 8, hourFmt, hour12);
      int32_t hourLen = strLen(textBuf);
      int32_t hourWidth = drawText(ctx, font, textBuf, hourLen, kASCIIEncoding, clockX, 215, 0, 1, 0, kWrapClip);

      if (colonBlinkOn) {
        void *colonStr = FW_PTR(void *, colonStr);
        FW_CALL(void, (void *, void *), strcpy, textBuf, colonStr);
        int32_t colonLen = strLen(textBuf);
        int32_t colonX = clockX + hourWidth + 3;
        font = *FW_PTR(void **, statusBarFontHandle);
        drawText(ctx, font, textBuf, colonLen, kASCIIEncoding, colonX, 215, 0, 1, 0, kWrapClip);
      }

      void *minFmt = FW_PTR(void *, minuteFormatStr);
      formatStringBuffer(textBuf, 8, minFmt, (int32_t)minute);
      int32_t minLen = strLen(textBuf);
      int32_t minX = clockX + hourWidth + 8;
      font = *FW_PTR(void **, statusBarFontHandle);
      drawText(ctx, font, textBuf, minLen, kASCIIEncoding, minX, 215, 0, 1, 0, kWrapClip);
    }

    // battery
    if ((iconRowFlags & 0x28) != 0) {
      int32_t batteryBgX = (int32_t)iconRowSlide + 77;
      fillRect(ctx, batteryBgX, 215, 125, 25, kColorWhite);

      uint32_t batteryIconValue = *FW_PTR(uint32_t *, batteryIconHandle);
      int32_t batteryScrollIdle = (int32_t)*FW_PTR(uint32_t *, batteryScrollIdle);
      int32_t batteryIconX = (int32_t)iconRowSlide + 202;

      FW_CALL(void, (void *, int32_t, int32_t, int32_t, float, uint32_t, int32_t), menu_drawBatteryIcon, ctx, batteryIconX, 217, batteryScrollIdle, 1.0f, batteryIconValue, 0);
    }
  }

  *menuItemCountPtr = stockRowCount;
  *iconDynamicBoundaryPtr = trueIconDynamicBoundary;
}
