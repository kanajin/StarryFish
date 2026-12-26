#include "model_view.h"
#include "include/cef_parser.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include <random>
#include <sstream>

namespace starryfish::cef {
ModelView::ModelView(CefRefPtr<CefBrowser> game, CefRefPtr<CefBrowser> tarou, std::function<bool()> current)
    : current_(std::move(current)) {
  panes_[0].browser = game; panes_[1].browser = tarou;
  ticket_ = (uint64_t(std::random_device{}()) << 32) | std::random_device{}();
}
bool ModelView::Current() const {
  if (failed_ || !current_ || !current_()) return false;
  for (const auto& pane : panes_)
    if (!pane.browser || !pane.browser->IsValid() || pane.browser->IsLoading()) return false;
  return true;
}
bool ModelView::Start() {
  if (!Current()) return false;
  deadline_ = Clock::now()+std::chrono::seconds(4);
  for (int i=0; i<2; ++i) {
    auto& pane = panes_[i];
    const auto view = i ? model::Tarou : model::Game;
    auto host = pane.browser->GetHost();
    pane.registration = host->AddDevToolsMessageObserver(this);
    if (!pane.registration) return false;
    auto p = CefDictionaryValue::Create();
    p->SetInt("width",view.CssWidth()); p->SetInt("height",view.CssHeight());
    p->SetDouble("deviceScaleFactor",model::Scale); p->SetBool("mobile",false);
    pane.pending = Send(pane,"Emulation.setDeviceMetricsOverride",p);
    if (!pane.pending) return false;
  }
  return true;
}
int ModelView::Send(Pane& pane, const char* method, CefRefPtr<CefDictionaryValue> params) {
  sending_ = true;
  const auto id = pane.browser->GetHost()->ExecuteDevToolsMethod(0,method,params);
  sending_ = false;
  return id;
}
int ModelView::Mouse(bool pressed) {
  auto browser = panes_[0].browser;
  if (!browser || !browser->IsValid()) return 0;
  auto p = CefDictionaryValue::Create();
  p->SetString("type",pressed ? "mousePressed" : "mouseReleased");
  p->SetDouble("x",x_); p->SetDouble("y",y_);
  p->SetString("button","left"); p->SetInt("buttons",pressed ? 1 : 0); p->SetInt("clickCount",1);
  return Send(panes_[0],"Input.dispatchMouseEvent",p);
}
void ModelView::ReleasePress() {
  if (!pressed_) return;
  task_ = Task::Release;
  panes_[0].pending = Mouse(false);
  pressed_ = false;
  if (!panes_[0].pending) failed_ = true;
}
void ModelView::Stop() {
  current_ = {}; observation_.Reset();
  ReleasePress();
  for (auto& pane : panes_) {
    if (pane.browser && pane.browser->IsValid() && pane.registration)
      pane.browser->GetHost()->ExecuteDevToolsMethod(0,"Emulation.clearDeviceMetricsOverride",nullptr);
    pane.registration = nullptr;
    pane.browser = nullptr;
  }
}
bool ModelView::Poll() {
  if (!Current()) return false;
  const auto now = Clock::now();
  if (task_ != Task::Idle && now >= deadline_) return false;
  auto request = socket_.Poll();
  if (task_ != Task::Metrics && task_ != Task::Idle && !socket_.Waiting()) return false;
  if (task_ == Task::Hold && now >= release_) ReleasePress();
  if (request) Command(*request);
  return !failed_;
}
void ModelView::Command(const std::string& request) {
  if (task_ != Task::Idle) { socket_.Reply("BUSY"); return; }
  if (request == "READY") { socket_.Reply("OK"); return; }
  deadline_ = Clock::now()+std::chrono::seconds(5);
  if (request == "FRAME") {
    observation_.Reset();
    task_ = Task::Capture;
    for (auto& pane : panes_) {
      auto p = CefDictionaryValue::Create();
      p->SetString("format","png"); p->SetBool("fromSurface",true);
      p->SetBool("captureBeyondViewport",false);
      pane.pending = Send(pane,"Page.captureScreenshot",p);
      if (!pane.pending) { failed_ = true; return; }
    }
    return;
  }
  std::istringstream in(request);
  std::string operation; uint64_t ticket = 0;
  if (!(in >> operation >> ticket) || !observation_.Consume(ticket,1) || Clock::now() >= valid_until_) {
    socket_.Reply("ERROR"); return;
  }
  if (operation == "REFRESH" && in.eof()) {
    socket_.Reply("OK");
    socket_.Poll();
    panes_[0].browser->Reload();
    return;
  }
  int x, y;
  if (operation != "GESTURE" || !(in >> x >> y >> hold_) || !in.eof() ||
      hold_ < 0 || hold_ > model::MaxHoldMs || !model::GamePoint(x,y,x_,y_)) {
    socket_.Reply("ERROR"); return;
  }
  task_ = Task::Press;
  panes_[0].pending = Mouse(true);
  pressed_ = panes_[0].pending != 0;
  if (!pressed_) failed_ = true;
}
void ModelView::Complete() {
  if (task_ == Task::Press) {
    task_ = Task::Hold;
    release_ = Clock::now()+std::chrono::milliseconds(hold_);
    if (!hold_) ReleasePress();
    return;
  }
  if (task_ == Task::Capture) {
    if (!++ticket_) ++ticket_;
    observation_.Publish(ticket_,1);
    valid_until_ = Clock::now()+std::chrono::seconds(15);
    socket_.Reply(std::to_string(ticket_)+"\n"+panes_[0].image+"\n"+panes_[1].image);
    for (auto& pane : panes_) pane.image.clear();
  } else if (task_ == Task::Release) socket_.Reply("OK");
  task_ = Task::Idle;
}
void ModelView::OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser, int id, bool ok,
                                      const void* data, size_t size) {
  // Browser-side methods may answer reentrantly before CEF returns the ID.
  if (sending_) {
    if (size > 12*1024*1024) { failed_=true; return; }
    std::string copy(data ? static_cast<const char*>(data) : "", data ? size : 0);
    if (!CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ModelView> owner, CefRefPtr<CefBrowser> source,
                                               int method, bool success, std::string response) {
      owner->OnDevToolsMethodResult(source,method,success,response.data(),response.size());
    }, CefRefPtr<ModelView>(this),browser,id,ok,std::move(copy)))) failed_=true;
    return;
  }
  for (auto& pane : panes_) {
    if (!pane.pending || id != pane.pending || !pane.browser || !pane.browser->IsSame(browser)) continue;
    pane.pending = 0;
    if (!ok || !Current()) { failed_ = true; return; }
    if (task_ == Task::Capture) {
      if (!data || size > 12*1024*1024) { failed_ = true; return; }
      auto body = CefParseJSON(CefString(static_cast<const char*>(data),size),JSON_PARSER_RFC);
      if (!body || body->GetType()!=VTYPE_DICTIONARY) { failed_ = true; return; }
      pane.image = body->GetDictionary()->GetString("data").ToString();
      if (pane.image.empty()) { failed_ = true; return; }
    }
    if (!panes_[0].pending && !panes_[1].pending) Complete();
    return;
  }
}
}  // namespace starryfish::cef
