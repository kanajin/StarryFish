#import <Cocoa/Cocoa.h>
#include "skill_overlay.h"
#include "skill_overlay_geometry.h"
using gbrowser::cooldown::kStripWidth;
using gbrowser::cooldown::kStripHeight;
namespace {
NSColor* Color(unsigned rgb) { return [NSColor colorWithSRGBRed:((rgb>>16)&255)/255.0 green:((rgb>>8)&255)/255.0 blue:(rgb&255)/255.0 alpha:1]; }
void CenterText(NSString* text, NSRect rect, NSFont* font, NSColor* color) {
  NSDictionary* attributes = @{NSFontAttributeName:font, NSForegroundColorAttributeName:color};
  NSSize size = [text sizeWithAttributes:attributes];
  if (size.width > rect.size.width - 2) {
    font = [NSFont fontWithDescriptor:font.fontDescriptor size:font.pointSize * (rect.size.width - 2) / size.width];
    attributes = @{NSFontAttributeName:font, NSForegroundColorAttributeName:color};
    size = [text sizeWithAttributes:attributes];
  }
  [text drawAtPoint:NSMakePoint(NSMidX(rect) - size.width / 2, NSMidY(rect) - size.height / 2)
     withAttributes:attributes];
}
NSWindow* NativeWindow(void* handle) {
  id object=(__bridge id)handle;
  return [object isKindOfClass:[NSWindow class]]?object:([object isKindOfClass:[NSView class]]?[object window]:nil);
}
}
@interface StarryFishCDPanel : NSPanel
@end
@implementation StarryFishCDPanel
- (BOOL)canBecomeKeyWindow { return NO; }
- (BOOL)canBecomeMainWindow { return NO; }
@end
@interface StarryFishCDView : NSView {
 @public
  gbrowser::cooldown::Snapshot snapshot_;
  bool secondary_,dark_,hover_,moving_,resizing_,close_down_,initialized_;
  NSPoint offset_,start_,start_offset_;
  NSSize start_size_;
  int start_percent_;
  NSTrackingArea* tracking_;
  std::function<void()> close_;
  std::function<void(double,double)> move_;
  std::function<void(int,double,double,double,double)> resize_;
  std::function<void(int)> percent_;
}
@end
@implementation StarryFishCDView
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)event { return YES; }
- (void)dealloc { if(tracking_) { [self removeTrackingArea:tracking_];[tracking_ release]; } [super dealloc]; }
- (void)updateTrackingAreas {
  [super updateTrackingAreas];if(tracking_) { [self removeTrackingArea:tracking_];[tracking_ release]; }
  tracking_=[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseMoved|NSTrackingMouseEnteredAndExited|NSTrackingActiveAlways|NSTrackingInVisibleRect owner:self userInfo:nil];
  [self addTrackingArea:tracking_];
}
- (NSPoint)logicalPoint:(NSEvent*)event {
  auto point=[self convertPoint:event.locationInWindow fromView:nil];const double scale=self.bounds.size.width/kStripWidth;
  return NSMakePoint(point.x/scale,point.y/scale);
}
- (BOOL)closeHit:(NSPoint)p { return p.x>=471 && p.x<496 && p.y>=0 && p.y<=31; }
- (BOOL)resizeHit:(NSPoint)p { return p.x>=476 && p.x<500 && p.y>=32 && p.y<54; }
- (void)mouseMoved:(NSEvent*)event { const auto p=[self logicalPoint:event];hover_=p.x>=464 && p.y<32;self.needsDisplay=YES; }
- (void)mouseExited:(NSEvent*)event { hover_=false;self.needsDisplay=YES; }
- (void)mouseDown:(NSEvent*)event {
  const auto point=[self logicalPoint:event];start_=[NSEvent mouseLocation];start_offset_=offset_;start_size_=self.bounds.size;
  start_percent_=static_cast<int>(std::lround(start_size_.width*100/kStripWidth));
  close_down_=[self closeHit:point];resizing_=!close_down_ && [self resizeHit:point];moving_=!close_down_ && !resizing_;
  if(resizing_ && event.clickCount==2) {resizing_=false;percent_(100);}
}
- (void)mouseDragged:(NSEvent*)event {
  const auto now=[NSEvent mouseLocation];const double dx=now.x-start_.x,dy=start_.y-now.y;
  if(resizing_) resize_(start_percent_,start_size_.width,start_size_.height,dx,dy);
  else if(moving_) move_(start_offset_.x+dx,start_offset_.y+dy);
}
- (void)mouseUp:(NSEvent*)event {
  const bool close=close_down_ && [self closeHit:[self logicalPoint:event]];
  moving_=resizing_=close_down_=false;if(close && close_) close_();
}
- (void)drawRect:(NSRect)dirty {
  [NSGraphicsContext saveGraphicsState];
  NSAffineTransform* transform = [NSAffineTransform transform];
  [transform scaleBy:self.bounds.size.width / kStripWidth];
  [transform concat];

  NSColor* ink = Color(dark_ ? 0xebf4f6 : 0x203641);
  NSColor* muted = Color(dark_ ? 0xb2c3cc : 0x4f6571);
  NSColor* rule = Color(dark_ ? 0x415462 : 0xc7d5db);
  NSColor* track = Color(dark_ ? 0x293d4b : 0xe4edf0);
  NSColor* zeroFill = Color(dark_ ? 0x73d3d0 : 0xb4e5e2);
  NSColor* zeroInk = Color(0x124c51);
  NSBezierPath* plate = [NSBezierPath bezierPathWithRoundedRect:
      NSMakeRect(0.5, 0.5, kStripWidth - 1, kStripHeight - 1) xRadius:10 yRadius:10];
  [Color(dark_ ? 0x1b2a35 : 0xf6f9fa) setFill];
  [plate fill];
  [rule setStroke];
  [plate stroke];

  NSFont* heading = [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold];
  NSFont* caption = [NSFont systemFontOfSize:10.5 weight:NSFontWeightMedium];
  NSFont* counter = [NSFont monospacedDigitSystemFontOfSize:14 weight:NSFontWeightSemibold];
  CenterText(@"技能 CD", NSMakeRect(3, 7, 51, 21), heading, ink);
  CenterText(secondary_ ? @"副窗" : @"主窗", NSMakeRect(3, 27, 51, 18), caption, muted);
  for (int position = 0; position < 4; ++position) {
    const int left = 62 + position * 103;
    [rule setFill];
    NSRectFill(NSMakeRect(left - 7, 10, 1, 34));
    CenterText([NSString stringWithFormat:@"%d 号位", position + 1],
               NSMakeRect(left, 3, 91, 18), caption, muted);
    NSRect group = NSMakeRect(left, 22, 91, 25);
    [track setFill];
    [[NSBezierPath bezierPathWithRoundedRect:group xRadius:5 yRadius:5] fill];
    for (int skill = 0; skill < 4; ++skill) {
      const int value = snapshot_.cells[position][skill];
      NSRect cell = NSMakeRect(left + skill * 23, NSMinY(group), 22, NSHeight(group));
      if (value == 0) {
        [zeroFill setFill];
        [[NSBezierPath bezierPathWithRoundedRect:cell xRadius:5 yRadius:5] fill];
      } else if (skill && snapshot_.cells[position][skill - 1] != 0) {
        [rule setFill];
        NSRectFill(NSMakeRect(cell.origin.x - 1, NSMinY(cell) + 6, 1, NSHeight(cell) - 12));
      }
      NSString* text = value == gbrowser::cooldown::kUnknown ? @"?" :
          value == gbrowser::cooldown::kMissing ? @"×" : [NSString stringWithFormat:@"%d", value];
      CenterText(text, cell, counter, value == 0 ? zeroInk : value > 0 ? ink : muted);
    }
  }
  if (hover_) {
    NSRect button = NSMakeRect(474, 5, 18, 18);
    [track setFill];
    [[NSBezierPath bezierPathWithOvalInRect:button] fill];
    CenterText(@"×", button, [NSFont systemFontOfSize:14 weight:NSFontWeightSemibold], ink);
  }
  [muted setStroke];
  for (int inset : {6, 10}) {
    NSBezierPath* line = [NSBezierPath bezierPath];
    line.lineCapStyle = NSLineCapStyleRound;
    [line moveToPoint:NSMakePoint(493 - inset, 47)];
    [line lineToPoint:NSMakePoint(493, 47 - inset)];
    [line stroke];
  }
  [NSGraphicsContext restoreGraphicsState];
}
@end
namespace starryfish::mac {
struct CooldownOverlay::State {
  StarryFishCDPanel* panel=nil;
  StarryFishCDView* view=nil;
  NSWindow* parent=nil;
  gbrowser::panes::Rect area{},bounds{};
  double x=100,y=80;
  int percent=100;
  bool requested=false;
  void Align() {
    if(!requested || !parent || parent.miniaturized || !parent.visible || [NSApp modalWindow] || ![NSApp isActive] || area.width<=0 || area.height<=0) {
      view->moving_=view->resizing_=view->close_down_=false;[panel orderOut:nil];return;
    }
    const auto dpi=gbrowser::cooldown::FittedDpi(96,percent,area.width,area.height);
    const int width=static_cast<int>(std::lround(kStripWidth*dpi/96.0)),height=static_cast<int>(std::lround(kStripHeight*dpi/96.0));
    x=std::clamp(x,0.0,static_cast<double>(std::max(0,area.width-width)));y=std::clamp(y,0.0,static_cast<double>(std::max(0,area.height-height)));
    view->offset_=NSMakePoint(x,y);bounds={area.x+static_cast<int>(x),area.y+static_cast<int>(y),width,height};
    [panel setFrame:NSMakeRect(bounds.x,NSMaxY(NSScreen.screens.firstObject.frame)-bounds.y-height,width,height) display:YES];
    if(panel.parentWindow!=parent) { [panel.parentWindow removeChildWindow:panel];[parent addChildWindow:panel ordered:NSWindowAbove]; }
    [panel orderFront:nil];
  }
};
CooldownOverlay::CooldownOverlay(std::function<void()> close):state_(std::make_unique<State>()) {
  auto& s=*state_;
  s.panel=[[StarryFishCDPanel alloc] initWithContentRect:NSMakeRect(0,0,500,54) styleMask:NSWindowStyleMaskBorderless|NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
  s.panel.releasedWhenClosed=NO;s.panel.floatingPanel=NO;s.panel.hidesOnDeactivate=YES;s.panel.level=NSNormalWindowLevel;s.panel.opaque=NO;s.panel.backgroundColor=NSColor.clearColor;s.panel.hasShadow=YES;
  s.view=[[StarryFishCDView alloc] initWithFrame:NSMakeRect(0,0,500,54)];s.panel.contentView=s.view;
  s.view->close_=std::move(close);s.view->move_=[this](double x,double y){MoveTo(x,y);};
  s.view->resize_=[this](int p,double w,double h,double dx,double dy){Resize(p,w,h,dx,dy);};s.view->percent_=[this](int p){SetPercent(p);};
  s.view.toolTip=@"数字：剩余回合；亮格：CD 0，不代表一定可用；×：无此技能；?：等待可信数据。拖动移动；右下角缩放 50%–200%，双击恢复。靠近右上角可关闭。";
  s.view.accessibilityRole=NSAccessibilityGroupRole;
}
CooldownOverlay::~CooldownOverlay() { auto& s=*state_;[s.panel.parentWindow removeChildWindow:s.panel];[s.panel orderOut:nil];[s.panel close];[s.view release];[s.panel release]; }
void CooldownOverlay::Update(const gbrowser::cooldown::Snapshot& snapshot,bool secondary,bool dark) {
  auto view=state_->view;
  if(view->initialized_ && view->snapshot_.cells==snapshot.cells && view->secondary_==secondary && view->dark_==dark) return;
  view->initialized_=true;view->snapshot_=snapshot;view->secondary_=secondary;view->dark_=dark;view.needsDisplay=YES;
  NSMutableString* label=[NSMutableString stringWithString:secondary?@"副窗技能 CD":@"主窗技能 CD"];
  for(int p=0;p<4;++p) for(int k=0;k<4;++k) {
    const int value=snapshot.cells[p][k];NSString* text=value==gbrowser::cooldown::kUnknown?@"未知":value==gbrowser::cooldown::kMissing?@"无此技能":[NSString stringWithFormat:@"%d",value];
    [label appendFormat:@"，%d 号位技能 %d：%@",p+1,k+1,text];
  }
  view.accessibilityLabel=label;
}
void CooldownOverlay::Align(void* parent,gbrowser::panes::Rect area,bool visible) {state_->parent=NativeWindow(parent);state_->area=area;state_->requested=visible;state_->Align();}
bool CooldownOverlay::Owns(void* window) const {return (__bridge id)window==state_->panel;}
bool CooldownOverlay::visible() const {return state_->panel.visible;}
int CooldownOverlay::percent() const {return state_->percent;}
gbrowser::panes::Rect CooldownOverlay::bounds() const {return state_->bounds;}
bool CooldownOverlay::secondary() const {return state_->view->secondary_;}
const gbrowser::cooldown::Snapshot& CooldownOverlay::snapshot() const {return state_->view->snapshot_;}
#ifdef STARRYFISH_SHELL_SMOKE
std::string CooldownOverlay::RenderFixture() const {
  auto view=state_->view;auto image=[view bitmapImageRepForCachingDisplayInRect:view.bounds];
  [view cacheDisplayInRect:view.bounds toBitmapImageRep:image];
  NSData* data=[image representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
  return data?std::string(static_cast<const char*>(data.bytes),data.length):std::string{};
}
#endif
void CooldownOverlay::MoveTo(double x,double y) {state_->x=x;state_->y=y;state_->Align();}
void CooldownOverlay::Resize(int initial,double width,double height,double dx,double dy) {SetPercent(gbrowser::cooldown::ResizePercent(initial,width,height,dx,dy));}
void CooldownOverlay::SetPercent(int percent) {state_->percent=std::clamp(percent,50,200);state_->Align();}
}
