#pragma once
#include "platform.h"

extern WebServerType webServer;

// Registers all routes (/, /about, /settings, /debug, ...) and starts the
// web server. Called once from setup().
void webinterfaceRegisterRoutes();
