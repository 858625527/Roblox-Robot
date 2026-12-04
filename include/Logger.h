#pragma once

#include "FLog.h"

// Process-wide logger used by the client and its network helpers.  Keeping
// the instance here makes logging independent from RBXClient's lifetime and
// also provides a small standalone example for other entry points.
extern FLog gLogger;
extern FLog::Channel gNetworkLog;
