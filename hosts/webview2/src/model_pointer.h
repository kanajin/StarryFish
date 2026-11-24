#pragma once
#include <windows.h>
#include <wrl.h>
#include <WebView2.h>
#include <string>
#include "callback_gate.h"

namespace gbrowser::webview {
// Same-desktop protocol, integer arguments only. All coordinates are physical
// standardized canvas pixels. A request id acknowledges one gesture (including release).
inline constexpr UINT_PTR kModelReleaseTimer = 15;
inline UINT ModelMessage() {
  static const UINT id = RegisterWindowMessageW(L"StarryFish.ModelInput.v2");
  return id;
}

class ModelPointer {
 public:
  int Status(WPARAM id) const { return id && id == serial_ ? status_ : -1; }
  bool Busy() const { return status_ == 0; }

  int Start(HWND window, ICoreWebView2* core, double x, double y, UINT duration) {
    if (Busy() || !core || duration > 2000) return 0;
    if (++serial_ > 0x7fffffff) serial_ = 1;
    window_ = window;
    target_ = core;
    point_ = L",\"x\":" + std::to_wstring(x) + L",\"y\":" + std::to_wstring(y)
        + L",\"button\":\"left\",\"clickCount\":1}";
    status_ = 0;
    cancelled_ = false;
    releasing_ = false;
    const auto ticket = callbacks_.Track();
    const auto id = serial_;
    const HRESULT hr = Send(L"{\"type\":\"mousePressed\",\"buttons\":1",
        Microsoft::WRL::Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
          [this, ticket, duration, id](HRESULT result, LPCWSTR) -> HRESULT {
            if (!ticket.Complete() || serial_ != id || releasing_) return S_OK;
            if (FAILED(result)) Finish(false);
            else if (cancelled_ || !duration || !SetTimer(window_, kModelReleaseTimer, duration, nullptr))
              Release(duration == 0);
            return S_OK;
          }).Get());
    if (FAILED(hr)) Finish(false);
    return static_cast<int>(serial_);
  }

  void Cancel() {
    if (Busy()) {
      cancelled_ = true;
      Release(false);
    }
  }
  void Release(bool ok = true) {
    if (!Busy() || releasing_) return;
    KillTimer(window_, kModelReleaseTimer);
    releasing_ = true;
    const auto ticket = callbacks_.Track();
    // On cancellation release off the original hit target to avoid a click.
    const auto hr = Send(cancelled_ ? L"{\"type\":\"mouseReleased\",\"buttons\":0,\"button\":\"left\",\"clickCount\":1,\"x\":-1,\"y\":-1}" :
        L"{\"type\":\"mouseReleased\",\"buttons\":0",
        Microsoft::WRL::Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
          [this, ticket, ok](HRESULT result, LPCWSTR) -> HRESULT {
            if (ticket.Complete()) Finish(ok && !cancelled_ && SUCCEEDED(result));
            return S_OK;
          }).Get());
    if (FAILED(hr)) Finish(false);
  }
 private:
  HRESULT Send(std::wstring params, ICoreWebView2CallDevToolsProtocolMethodCompletedHandler* done) {
    if (params.back() != L'}') params += point_;
    return target_->CallDevToolsProtocolMethod(L"Input.dispatchMouseEvent", params.c_str(), done);
  }
  void Finish(bool ok) { target_.Reset(); status_ = ok ? 1 : -1; }
  CallbackGate callbacks_;
  Microsoft::WRL::ComPtr<ICoreWebView2> target_;
  HWND window_ = nullptr;
  unsigned serial_ = 0;
  int status_ = -1;
  bool releasing_ = false, cancelled_ = false;
  std::wstring point_;
};
}
