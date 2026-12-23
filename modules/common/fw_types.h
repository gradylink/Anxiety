#ifndef ANXIETY_FW_TYPES_H
#define ANXIETY_FW_TYPES_H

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

#endif
