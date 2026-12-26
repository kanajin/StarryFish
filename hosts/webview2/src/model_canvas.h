#pragma once
#include <windows.h>
#include "model_canvas_policy.h"
#include <wincodec.h>
#include <wrl.h>
#include <WebView2.h>
#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <string>

namespace gbrowser::webview::model {
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

// Version 2 is the physical pixel layout of the training canvas. Each renderer
// gets its own stable CSS viewport, even if its host window is much smaller.
using starryfish::model::Width;
using starryfish::model::Height;
using starryfish::model::Stride;
using starryfish::model::Scale;
inline constexpr size_t Bytes = 16 + static_cast<size_t>(Stride) * Height;
inline constexpr UINT Capture = 2004;
struct Plane { RECT bounds; WICRect source; POINT dest; };
constexpr Plane MakePlane(starryfish::model::View view) {
  return {{-view.crop, 0, view.width-view.crop, view.height},
          {view.crop, 0, view.copy_width, view.copy_height}, {view.left, view.top}};
}
inline constexpr Plane Planes[] = {MakePlane(starryfish::model::Game), MakePlane(starryfish::model::Tarou)};
inline bool GamePoint(POINT pt, double& x, double& y) {
  return starryfish::model::GamePoint(pt.x, pt.y, x, y);
}

class Viewport {
 public:
  bool Enable(ICoreWebView2Controller* controller, const RECT& bounds) {
    if (controller_ || !controller || FAILED(controller->QueryInterface(IID_PPV_ARGS(&controller_)))) return false;
    if (FAILED(controller_->get_ShouldDetectMonitorScaleChanges(&automatic_)) ||
        FAILED(controller_->get_RasterizationScale(&scale_)) || FAILED(controller_->get_ZoomFactor(&zoom_)) ||
        FAILED(controller_->get_BoundsMode(&mode_)) || FAILED(controller_->get_Bounds(&bounds_))) {
      controller_.Reset(); return false;
    }
    if (FAILED(controller_->put_ShouldDetectMonitorScaleChanges(FALSE)) ||
        FAILED(controller_->put_BoundsMode(COREWEBVIEW2_BOUNDS_MODE_USE_RAW_PIXELS)) ||
        FAILED(controller_->put_RasterizationScale(Scale)) || FAILED(controller_->put_ZoomFactor(1.0)) ||
        FAILED(controller_->put_Bounds(bounds))) { Restore(); return false; }
    return true;
  }
  bool Ready(const RECT& expected) const {
    double zoom = 0, scale = 0;
    RECT actual{};
    return controller_ && SUCCEEDED(controller_->get_RasterizationScale(&scale)) && scale == Scale &&
        SUCCEEDED(controller_->get_ZoomFactor(&zoom)) && zoom == 1.0 &&
        SUCCEEDED(controller_->get_Bounds(&actual)) && EqualRect(&expected, &actual);
  }
  void Restore() {
    if (!controller_) return;
    controller_->put_BoundsMode(mode_);
    controller_->put_RasterizationScale(scale_);
    controller_->put_ShouldDetectMonitorScaleChanges(automatic_);
    controller_->put_ZoomFactor(zoom_);
    controller_->put_Bounds(bounds_);
    controller_.Reset();
  }
 private:
  ComPtr<ICoreWebView2Controller3> controller_;
  COREWEBVIEW2_BOUNDS_MODE mode_{};
  BOOL automatic_ = TRUE;
  double scale_ = 1, zoom_ = 1;
  RECT bounds_{};
};

// A caller owns the local mapping. Commit only after both renderer callbacks
// have succeeded and the caller's observation still belongs to the same page.
class Frame : public std::enable_shared_from_this<Frame> {
 public:
  static std::shared_ptr<Frame> Open(unsigned cookie) {
    auto frame = std::make_shared<Frame>();
    const auto name = L"Local\\StarryFish.ModelFrame.v2." + std::to_wstring(GetCurrentProcessId()) +
        L"." + std::to_wstring(cookie);
    HANDLE mapping = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name.c_str());
    if (!mapping) return {};
    frame->memory_ = static_cast<BYTE*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, Bytes));
    CloseHandle(mapping);
    if (!frame->memory_ || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&frame->wic_)))) return {};
    return frame;
  }
  ~Frame() { if (memory_) UnmapViewOfFile(memory_); }
  void Start(ICoreWebView2* game, ICoreWebView2* helper, std::function<bool()> valid) {
    valid_ = std::move(valid);
    ZeroMemory(memory_, Bytes);
    ICoreWebView2* cores[]{game,helper};
    for (int i=0; i<2; ++i) {
      ComPtr<IStream> stream;
      if (!cores[i] || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) { Fail(); return; }
      const auto hr = cores[i]->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, stream.Get(),
          Callback<ICoreWebView2CapturePreviewCompletedHandler>(
            [self=shared_from_this(), i, stream](HRESULT result) -> HRESULT {
              if (!self->done_) {
                try {
                  if (FAILED(result)) self->Error(result,i);
                  else if (!self->valid_()) self->Error(E_ABORT,i);
                  else if (!self->Copy(i,stream.Get())) self->Error(E_INVALIDARG,i);
                  else if (++self->count_ == 2) self->Publish(1);
                } catch (...) { self->Fail(); }
              }
              return S_OK;
            }).Get());
      if (FAILED(hr)) { Error(hr,i); return; }
    }
  }
  bool Done() const { return done_; }
  void Fail() { if (!done_) Publish(-1); }
 private:
  void Error(HRESULT hr, int plane) {
    reinterpret_cast<LONG*>(memory_)[1] = hr;
    reinterpret_cast<LONG*>(memory_)[2] = plane;
    Fail();
  }
  void Publish(LONG state) {
    done_ = true;
    InterlockedExchange(reinterpret_cast<LONG*>(memory_),state);
  }
  bool Copy(int index, IStream* stream) {
    const auto& p = Planes[index];
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> image;
    ComPtr<IWICFormatConverter> bgr;
    UINT w = 0, h = 0;
    if (FAILED(stream->Seek({},STREAM_SEEK_SET,nullptr)) ||
        FAILED(wic_->CreateDecoderFromStream(stream,nullptr,WICDecodeMetadataCacheOnDemand,&decoder)) ||
        FAILED(decoder->GetFrame(0,&image)) || FAILED(image->GetSize(&w,&h))) return false;
    reinterpret_cast<DWORD*>(memory_)[3] = MAKELONG(w,h);
    // Chromium snaps fractional CSS extents to the renderer's pixel grid.
    // At 150% a 1921 px controller, for example, may supply 1922 rows.
    const UINT expected_w = static_cast<UINT>(p.bounds.right-p.bounds.left);
    const UINT expected_h = static_cast<UINT>(p.bounds.bottom-p.bounds.top);
    if (w+1 < expected_w || w > expected_w+1 || h+1 < expected_h || h > expected_h+1 ||
        FAILED(wic_->CreateFormatConverter(&bgr)) || FAILED(bgr->Initialize(image.Get(),GUID_WICPixelFormat32bppBGR,
        WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) return false;
    const UINT offset = 16 + p.dest.y * Stride + p.dest.x * 4;
    WICRect crop = p.source;
    crop.Width = (std::min)(crop.Width,static_cast<int>(w)-crop.X);
    crop.Height = (std::min)(crop.Height,static_cast<int>(h)-crop.Y);
    return SUCCEEDED(bgr->CopyPixels(&crop,Stride,static_cast<UINT>(Bytes)-offset,memory_+offset));
  }
  BYTE* memory_ = nullptr;
  ComPtr<IWICImagingFactory> wic_;
  std::function<bool()> valid_;
  bool done_ = false;
  int count_ = 0;
};
}
