// Phim Thô Zero: M5's camera backend logs through the Template's logger.
#pragma once

#include "../../logger/logger.h"

#ifndef LOG_VERBOSE
#define LOG_VERBOSE(...) do {} while (0)
#endif
