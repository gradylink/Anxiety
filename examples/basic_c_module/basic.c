#include "fw_api.h"

void on_counter_decremented(void) {
  // We cannot use string literals in C yet
  char buf[20];
  buf[0] = 'A';
  buf[1] = 'N';
  buf[2] = 'X';
  buf[3] = 'I';
  buf[4] = 'E';
  buf[5] = 'T';
  buf[6] = 'Y';
  buf[7] = '_';
  buf[8] = 'C';
  buf[9] = '_';
  buf[10] = 'L';
  buf[11] = 'O';
  buf[12] = 'G';
  buf[13] = '_';
  buf[14] = 'O';
  buf[15] = 'K';
  buf[16] = '\0';
  FW_CALL(void, (const char *), Debug_LogSerial, buf);
}
