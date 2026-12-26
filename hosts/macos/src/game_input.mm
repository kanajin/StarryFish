#include "game_input.h"
#include "game_key_catalog.h"
#include "include/cef_application_mac.h"
#import <CoreGraphics/CoreGraphics.h>
#include <cmath>

namespace starryfish::mac {
namespace {
namespace keys = gbrowser::characters;
using Surface = cef::GameKeys::Surface;

NSPopUpButton* Picker(unsigned selected, int y) {
  auto picker = [[[NSPopUpButton alloc] initWithFrame:NSMakeRect(274, y, 112, 26) pullsDown:NO] autorelease];
  auto add = [&](unsigned code) {
    const auto label = keys::BindingName(code);
    [picker addItemWithTitle:[NSString stringWithUTF8String:label.c_str()]];
    picker.lastItem.tag = code;
  };
  add(0);
  for (unsigned code = 'A'; code <= 'Z'; ++code) add(code);
  for (unsigned code = '0'; code <= '9'; ++code) add(code);
  for (unsigned code = 0x70; code <= 0x83; ++code) add(code);
  for (unsigned code : {8, 9, 13, 27, 32, 37, 38, 39, 40, 46, 0xba, 0xbb, 0xbc,
                        0xbd, 0xbe, 0xbf, 0xc0, 0xdb, 0xdc, 0xdd, 0xde}) add(code);
  if (![picker selectItemWithTag:selected]) {
    // Preserve an older or platform-specific binding when editing another row.
    add(selected);
    [picker selectItemWithTag:selected];
  }
  return picker;
}
bool Focused(NSWindow* window) {
  constexpr auto modifiers = NSEventModifierFlagCommand | NSEventModifierFlagControl |
                             NSEventModifierFlagOption | NSEventModifierFlagShift;
  return window && window.isVisible && window.isKeyWindow && !window.isMiniaturized &&
         NSApp.isActive && !NSApp.modalWindow && NSScreen.screens.firstObject &&
         ![NSEvent pressedMouseButtons] && !([NSEvent modifierFlags] & modifiers);
}
}  // namespace

std::optional<keys::Bindings> EditBindings(keys::Bindings bindings) {
  NSString* hint = @"只响应前台游戏视图的单键。按键会移动鼠标并点击，手动移动可取消。";
  int current = 0;
  for (;;) {
    NSAlert* dialog = [[[NSAlert alloc] init] autorelease];
    dialog.messageText = @"游戏快捷键";
    dialog.informativeText = hint;
    auto box = [[[NSView alloc] initWithFrame:NSMakeRect(0, 0, 420, 364)] autorelease];
    auto master = [NSButton checkboxWithTitle:@"启用游戏快捷键" target:nil action:nil];
    master.frame = NSMakeRect(0, 336, 360, 24);
    master.state = bindings.master ? NSControlStateValueOn : NSControlStateValueOff;
    [box addSubview:master];
    auto tabs = [[[NSTabView alloc] initWithFrame:NSMakeRect(0, 0, 420, 332)] autorelease];
    [box addSubview:tabs];
    std::array<NSButton*, keys::kCount> checks{};
    std::array<NSPopUpButton*, keys::kCount> pickers{};
    for (int group = 0; group < static_cast<int>(std::size(keys::kGroupNames)); ++group) {
      auto item = [[[NSTabViewItem alloc] initWithIdentifier:@(group)] autorelease];
      item.label = [NSString stringWithUTF8String:keys::kGroupNames[group]];
      auto page = [[[NSView alloc] initWithFrame:NSMakeRect(0, 0, 398, 284)] autorelease];
      int y = 250;
      for (size_t i = 0; i < keys::kCount; ++i) {
        if (keys::BindingGroup(i) != group) continue;
        auto title = [NSString stringWithUTF8String:keys::kActionNames[i]];
        auto button = [NSButton checkboxWithTitle:title target:nil action:nil];
        button.frame = NSMakeRect(10, y, 256, 26);
        button.state = bindings.enabled[i] ? NSControlStateValueOn : NSControlStateValueOff;
        [page addSubview:button];
        checks[i] = button;
        pickers[i] = Picker(bindings[i], y);
        [pickers[i] setAccessibilityLabel:title];
        [page addSubview:pickers[i]];
        y -= 30;
      }
      item.view = page;
      [tabs addTabViewItem:item];
    }
    [tabs selectTabViewItemAtIndex:current];
    dialog.accessoryView = box;
    [dialog addButtonWithTitle:@"保存"];
    [dialog addButtonWithTitle:@"取消"];
    [dialog addButtonWithTitle:@"恢复默认"];
    auto answer = [dialog runModal];
    if (answer == NSAlertThirdButtonReturn) {
      bindings = keys::Defaults();
      current = 0;
      hint = @"已恢复默认键位并关闭总开关。点保存后生效。";
      continue;
    }
    if (answer != NSAlertFirstButtonReturn) return {};
    bindings.master = master.state == NSControlStateValueOn;
    for (size_t i = 0; i < keys::kCount; ++i) {
      bindings.enabled[i] = checks[i].state == NSControlStateValueOn;
      bindings[i] = static_cast<unsigned>(pickers[i].selectedItem.tag);
    }
    if (keys::Valid(bindings)) return bindings;
    for (size_t i = 0; i < keys::kCount; ++i) {
      int other = keys::Conflict(bindings, i, bindings[i]);
      if (other < 0) continue;
      hint = [NSString stringWithFormat:@"「%s」与「%s」按键重复，请修改键位或停用其中一项。",
              keys::kActionNames[i], keys::kActionNames[other]];
      current = keys::BindingGroup(i);
      break;
    }
  }
}

std::optional<Surface> ReadGameWindow(NSWindow* window, const CefRect& view, const CefRect& clip) {
  if (!Focused(window) || clip.width <= 0 || clip.height <= 0 || view.width <= 0 || view.height <= 0) return {};
  const CGFloat scale = window.backingScaleFactor;
  if (!std::isfinite(scale) || scale < 1 || scale > 8 || scale != std::floor(scale)) return {};
  const auto pixel = [scale](CGFloat point) { return static_cast<int>(std::lround(point * scale)); };
  const auto cursor = [NSEvent mouseLocation];
  const auto top = NSMaxY(NSScreen.screens.firstObject.frame);
  return Surface{{pixel(view.x - clip.x), pixel(view.y - clip.y), pixel(view.width), pixel(view.height),
                  0, 0, pixel(clip.width), pixel(clip.height)}, pixel(clip.x), pixel(clip.y),
                 pixel(cursor.x - clip.x), pixel(top - cursor.y - clip.y), static_cast<int>(scale)};
}

bool SendGamePointer(NSWindow* window, const Surface& surface, int x, int y, bool click) {
  if (!Focused(window) || window.backingScaleFactor != surface.pixels_per_step) return false;
  const auto scale = window.backingScaleFactor;
  const auto top = NSMaxY(NSScreen.screens.firstObject.frame);
  const auto cursor = [NSEvent mouseLocation];
  if (std::lround(cursor.x * scale) != surface.origin_x + surface.cursor_x ||
      std::lround((top - cursor.y) * scale) != surface.origin_y + surface.cursor_y) return false;
  const auto target = CGPointMake((surface.origin_x + x) / scale, (surface.origin_y + y) / scale);
  const auto screen = NSMakePoint(target.x, top - target.y);
  const auto local = [window convertPointFromScreen:screen];
  if (!NSPointInRect(local, window.contentView.bounds) ||
      [NSWindow windowNumberAtPoint:screen belowWindowWithWindowNumber:0] != window.windowNumber) return false;
  // Only move the cursor globally. Mouse events go directly to the verified
  // child NSWindow, never to another application or a background browser.
  if (!click && CGWarpMouseCursorPosition(target) != kCGErrorSuccess) return false;
  if (click && (x != surface.cursor_x || y != surface.cursor_y)) return false;
  CefScopedSendingEvent scope;
  auto event = [&](NSEventType type) {
    return [NSEvent mouseEventWithType:type location:local modifierFlags:0
        timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:window.windowNumber
        context:nil eventNumber:0 clickCount:click ? 1 : 0 pressure:type == NSEventTypeLeftMouseDown ? 1.f : 0.f];
  };
  if (click) {
    auto down = event(NSEventTypeLeftMouseDown);
    auto up = event(NSEventTypeLeftMouseUp);
    if (!down || !up) return false;
    [window retain];
    [window sendEvent:down];
    [window sendEvent:up];
    [window release];
  } else {
    auto moved = event(NSEventTypeMouseMoved);
    if (!moved) return false;
    [window sendEvent:moved];
  }
  return true;
}
}  // namespace starryfish::mac
