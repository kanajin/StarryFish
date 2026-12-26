#pragma once
#include "capture_session.h"
#include "capture_json_model.h"
#include <sys/types.h>
namespace starryfish::capture {
std::string CaptureBody(const std::string& bytes,const std::string& mime,bool base64=false);
std::string CaptureFrameFields(const std::string& bytes,bool text_frame=true);
std::string CaptureHeaders(const std::string& json,bool& redacted);
std::string CaptureMetadata(const std::string& json);
std::string CaptureValue(const std::string& json,bool& redacted);
gbrowser::capture::InitiatorSources CaptureSources(const std::string& json);
class CaptureSession {
 public:
  explicit CaptureSession(size_t capacity=128*1024*1024,size_t limit=2*1024*1024);
  std::string Call(const std::string& method,const std::string& arguments);
  std::string Active() {return model_.Active();}
  gbrowser::capture::Status Current() {return model_.Current();}
  void Stop() {model_.Stop();}
  void Clear() {model_.Clear();}
  void Loss(const std::string& id) {model_.Loss(id);}
  void Filtered(const std::string& id) {model_.Filtered(id);}
  // Only observer output that has already passed body/header redaction belongs here.
  void Add(const std::string& id,size_t view,const std::string& request,const std::string& kind,const std::string& sanitized_json);
 private:
  gbrowser::capture::SessionModel model_;
};
std::string CaptureCommand(CaptureSession&,const std::string& command);
int RunCaptureMcp(pid_t browser);
}

#ifdef __APPLE__
namespace starryfish::mac {
using capture::CaptureBody;
using capture::CaptureFrameFields;
using capture::CaptureHeaders;
using capture::CaptureMetadata;
using capture::CaptureValue;
using capture::CaptureSources;
using capture::CaptureSession;
using capture::CaptureCommand;
using capture::RunCaptureMcp;
}
#endif
