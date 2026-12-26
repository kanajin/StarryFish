#pragma once
#import <Cocoa/Cocoa.h>
#include "game_keys.h"

namespace starryfish::mac {
std::optional<gbrowser::characters::Bindings> EditBindings(gbrowser::characters::Bindings bindings);
std::optional<cef::GameKeys::Surface> ReadGameWindow(NSWindow* window, const CefRect& view, const CefRect& clip);
bool SendGamePointer(NSWindow* window, const cef::GameKeys::Surface& surface, int x, int y, bool click);
}  // namespace starryfish::mac
