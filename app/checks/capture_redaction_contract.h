#pragma once
#include <stdexcept>
#include <string>
#include "../src/capture_json_model.h"
namespace gbrowser::checks {
template<class Inspect> void CaptureSourcesContract(Inspect inspect) {
  using namespace gbrowser::capture;
  const auto check=[](bool value){if(!value) throw std::runtime_error("capture source attribution mismatch");};
  check(CapturableChildTarget("worker","https://example.test/worker.js") && CapturableChildTarget("iframe","https://example.test/"));
  for(const auto* type:{"service_worker","shared_worker","background_page","page",""}) check(!CapturableChildTarget(type,"https://example.test/"));
  check(!CapturableChildTarget("worker","chrome-extension://fixture/worker.js") && !CapturableChildTarget("iframe","CHROME-EXTENSION://fixture/page.html"));
  auto sources=inspect(R"({"stack":{"callFrames":[{"url":"chrome-extension://fixture/script.js"}]}})");
  check(sources.extension && !sources.page && !sources.incomplete);
  check(ExcludeSource("","https://example.test/",false,sources));
  check(!ExcludeSource("https://game.granbluefantasy.jp/","https://example.test/",true,sources));
  check(ExcludeSource("chrome-extension://fixture/","https://example.test/",true,sources));
  sources=inspect(R"({"stack":{"callFrames":[{"url":"chrome-extension://fixture/script.js"},{"url":"https://example.test/script.js"}]}})");
  check(sources.extension && sources.page && !ExcludeSource("","https://example.test/",false,sources));
  std::string deep=R"({"url":"chrome-extension://fixture/script.js"})";
  for(int i=0;i<34;++i) deep="{\"parent\":"+deep+"}";
  sources=inspect(deep);check(sources.incomplete && !ExcludeSource("","https://example.test/",false,sources));
}
template<class Body,class Headers> void CaptureRedactionContract(Body body,Headers headers) {
  const auto check=[](bool value){if(!value) throw std::runtime_error("capture JSON redaction contract mismatch");};
  auto result=body(R"({"damage":42,"nested":[{"refresh_token":"hidden","sessionId":"hidden"}],"url":"https://example.test/?password=hidden","inline":"DATA:text/plain,hidden"})","application/json",false);
  check(result.find("hidden")==std::string::npos && result.find("42")!=std::string::npos && result.find("[REDACTED]")!=std::string::npos);
  result=body("turn=3&%2573ession=hidden&password=hidden","application/x-www-form-urlencoded",false);
  check(result.find("hidden")==std::string::npos && result.find("turn=3")!=std::string::npos);
  for(const auto& raw:{"hidden", "\"hidden\"", "42", "<html>hidden</html>", "{\"token\":\"hidden"}) {
    result=body(raw,"application/json",false);
    check(result.find("hidden")==std::string::npos && result.find("unstructured_body")!=std::string::npos);
  }
  result=body("aGlkZGVu","application/octet-stream",true);
  check(result.find("aGlkZGVu")==std::string::npos && result.find("base64_withheld")!=std::string::npos && result.find("opaque_binary")!=std::string::npos);
  result=body(std::string(1024*1024+1,'x'),"application/json",false);
  check(result.find("body_limit")!=std::string::npos && result.find("truncated")!=std::string::npos && result.size()<1024);
  std::string deep="\"hidden\"";
  for(int i=0;i<66;++i) deep="{\"value\":"+deep+"}";
  result=body(deep,"application/json",false);
  check(result.find("hidden")==std::string::npos && (result.find("depth limit")!=std::string::npos || result.find("unstructured_body")!=std::string::npos));
  bool redacted=false;
  result=headers(R"({"Cookie":"hidden","Authorization":"hidden","X-Api-Key":"hidden","Location":"https://example.test/?token=hidden","Referer":"https://u:hidden@example.test/","Content-Type":"application/json","number":42})",redacted);
  check(redacted && result.find("hidden")==std::string::npos && result.find("application/json")!=std::string::npos && result.find("number")==std::string::npos);
}
}
