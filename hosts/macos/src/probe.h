#pragma once
#include "include/cef_app.h"
#include <string>
CefRefPtr<CefApp> MakeProbe(const std::string& extension, const std::string& id,
                          const std::string& phase, const std::string& origin,
                          const std::string& script, const std::string& downloads);
void CloseProbe();
int ProbeExitCode();
bool NativeWindowIsVisible(void* handle);
