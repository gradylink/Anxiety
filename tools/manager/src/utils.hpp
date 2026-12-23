#pragma once

#include <string>

extern "C" {
#include "pd_api.h"
}

enum class Revision { A, B, Unknown };

Revision getRevision();

void drawText(PlaydateAPI *pd, std::string text, int x, int y);
