#include "../../../app/checks/capture_contract.h"
#include "../../../app/checks/capture_redaction_contract.h"
#include "../../../app/checks/capture_frame_contract.h"
#include "capture_host.h"
#include "capture_transport.h"
#include <iostream>
#include <unistd.h>
namespace {
void HostContract() {
  starryfish::mac::CaptureSession session(8192,2048);
  const auto started=session.Call("gbf_capture_start","{}");
  const auto id=session.Active();
  const auto args="{\"capture_id\":\""+id+"\"}";
  const auto check=[](bool value){if(!value) throw std::runtime_error("mac capture JSON mismatch");};
  check(!id.empty() && started.find("\"observer_state\"")!=std::string::npos);
  for(const auto& bad:{"[]","{", "{\"duration_seconds\":true}"}) {
    bool rejected=false;try {session.Call("gbf_capture_start",bad);} catch(const std::exception&) {rejected=true;}
    check(rejected);
  }
  session.Add(id,7,"request","response",R"({"status":200,"body":{"json":{"damage":42}}})");
  auto page=session.Call("gbf_capture_read",args);
  check(page.find("\"view_id\":7")!=std::string::npos && page.find("\"damage\":42")!=std::string::npos &&
      page.find("\"record_id\":1")!=std::string::npos && page.find("\"has_more\":false")!=std::string::npos);
  session.Add(id,7,"large","response","{\"url\":\"https://example.test/?token=hidden\",\"body\":\""+std::string(4000,'x')+"\"}");
  page=session.Call("gbf_capture_read",args);
  check(page.find("hidden")==std::string::npos && page.find("\"reason\":\"record_limit\"")!=std::string::npos);
  check(session.Current().truncated_records==1 && session.Current().record_count==2);
  session.Call("gbf_capture_stop",args);
  session.Add(id,7,"late","response","invalid ignored after stop");
  check(session.Active().empty() && session.Current().record_count==2);
  session.Call("gbf_capture_clear",args);
  check(session.Current().state=="cleared" && session.Current().record_count==0);
}
}
int main(int argc,char** argv) {
  if(argc==3 && std::string(argv[1])=="--capture-mcp") return starryfish::mac::RunCaptureMcp(std::stoi(argv[2]));
  if(argc==2 && std::string(argv[1])=="--fixture-server") {
    starryfish::mac::CaptureSession session;
    std::string previous;
    starryfish::mac::CaptureServer server([&](const std::string& request) {
      auto response=starryfish::mac::CaptureCommand(session,request);const auto active=session.Active();
      if(!active.empty() && active!=previous) {
        previous=active;
        session.Add(active,7,"fixture","response","{\"body\":"+starryfish::mac::CaptureBody(R"({"damage":42,"token":"hidden"})","application/json")+"}");
      }
      return response;
    });
    std::cout<<getpid()<<std::endl;std::string stop;std::getline(std::cin,stop);return 0;
  }
  if(argc!=1) return 2;
  try {
    gbrowser::checks::CaptureContract();HostContract();
    gbrowser::checks::CaptureRedactionContract(starryfish::mac::CaptureBody,starryfish::mac::CaptureHeaders);
    gbrowser::checks::CaptureSourcesContract(starryfish::mac::CaptureSources);
    gbrowser::checks::CaptureFrameContract(starryfish::mac::CaptureFrameFields);
    std::cout<<"PASS shared capture session, body/header/URL redaction and mac JSON adapter\n";return 0;
  }
  catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
