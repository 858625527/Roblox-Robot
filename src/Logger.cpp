#include "Logger.h"

FLog gLogger;
FLog::Channel gNetworkLog = gLogger.RegisterLogGroup("Network", FLog::Debug);
