#pragma once
#include "capture_redaction.h"
#include <stdexcept>
namespace gbrowser::capture {
inline bool IsExtensionUrl(const std::string& url) {
  const auto text=Lower(url);return text.rfind("chrome-extension://",0)==0 || text.rfind("extension://",0)==0;
}
inline bool CapturableChildTarget(const std::string& type,const std::string& url) {
  return (type=="iframe" || type=="worker") && !IsExtensionUrl(url);
}
struct InitiatorSources {bool extension=false,page=false,incomplete=false;size_t visited=0;};
template<class J> void InspectSources(const typename J::Value& value,InitiatorSources& sources,unsigned depth=0) {
  if(depth>32 || sources.visited>=4096) {sources.incomplete=true;return;}
  ++sources.visited;
  if(J::IsObject(value)) J::EachObject(value,[&](const std::string& key,const auto& item) {
    if(sources.visited>=4096) {sources.incomplete=true;return;}
    if(key=="url" && J::IsString(item)) {
      const auto url=Lower(J::Text(item));sources.extension|=IsExtensionUrl(url);
      sources.page|=url.rfind("https://",0)==0 || url.rfind("http://",0)==0 || url.rfind("blob:https://",0)==0 || url.rfind("blob:http://",0)==0;
    }
    InspectSources<J>(item,sources,depth+1);
  });
  else if(J::IsArray(value)) J::EachArray(value,[&](const auto& item) {
    if(sources.visited>=4096) {sources.incomplete=true;return;}InspectSources<J>(item,sources,depth+1);
  });
}
inline bool ExcludeSource(const std::string& document,const std::string& request,bool game_document,const InitiatorSources& sources) {
  return IsExtensionUrl(document) || IsExtensionUrl(request) || (sources.extension && !sources.page && !sources.incomplete && !game_document);
}
// Traits supply only platform JSON operations; filtering rules remain shared.
template<class J> typename J::Value RedactJson(const typename J::Value& value,bool& redacted,unsigned depth=0) {
  if(depth>64) {redacted=true;return J::String("[REDACTED: depth limit]");}
  if(J::IsObject(value)) {
    auto output=J::Object();
    J::EachObject(value,[&](const std::string& key,const auto& item) {
      if(Sensitive(key)) {J::Set(output,key,J::String("[REDACTED]"));redacted=true;}
      else J::Set(output,key,RedactJson<J>(item,redacted,depth+1));
    });return output;
  }
  if(J::IsArray(value)) {
    auto output=J::Array();J::EachArray(value,[&](const auto& item){J::Append(output,RedactJson<J>(item,redacted,depth+1));});return output;
  }
  if(J::IsString(value)) {
    const auto text=J::Text(value);
    if(text.find("://")!=std::string::npos || Lower(text.substr(0,5))=="data:") return J::String(RedactUrl(text,redacted));
  }
  return value;
}
template<class J> typename J::Value RedactBody(const std::string& bytes,const std::string& mime,bool base64=false) {
  auto result=J::Object();
  J::Set(result,"original_bytes",J::Number(static_cast<double>(bytes.size())));
  J::Set(result,"content_type",J::String(mime));J::Set(result,"encoding",J::String("utf-8"));
  bool redacted=false;
  try {
    if(base64) throw std::runtime_error("opaque");
    if(bytes.empty()) {J::Set(result,"text",J::String(""));return result;}
    if(bytes.size()>1024*1024) {J::Set(result,"truncated",J::Bool(true));throw std::runtime_error("oversize");}
    if(Lower(mime).find("x-www-form-urlencoded")!=std::string::npos) J::Set(result,"text",J::String(RedactPairs(bytes,redacted)));
    else {
      const auto parsed=J::Parse(bytes);
      if(!J::IsObject(parsed) && !J::IsArray(parsed)) throw std::runtime_error("opaque");
      J::Set(result,"json",RedactJson<J>(parsed,redacted));
    }
    J::Set(result,"redacted",J::Bool(redacted));
  } catch(...) {
    J::Set(result,"body_unavailable",J::Bool(true));J::Set(result,"redacted",J::Bool(true));
    J::Set(result,"reason",J::String(base64?"opaque_binary":bytes.size()>1024*1024?"body_limit":"unstructured_body"));
    if(base64) {
      const size_t padding=!bytes.empty() && bytes.back()=='='?(bytes.size()>1 && bytes[bytes.size()-2]=='='?2:1):0;
      const auto decoded=bytes.size()/4*3;
      J::Set(result,"original_bytes",J::Number(static_cast<double>(decoded>=padding?decoded-padding:0)));
      J::Set(result,"encoding",J::String("base64_withheld"));
    }
  }
  return result;
}
template<class J> typename J::Value RedactHeaders(const typename J::Value& headers,bool& redacted) {
  auto result=J::Object();
  J::EachObject(headers,[&](const std::string& key,const auto& item) {
    if(Sensitive(key)) {J::Set(result,key,J::String("[REDACTED]"));redacted=true;}
    else if(J::IsString(item)) {
      auto text=J::Text(item);const auto lower=Lower(key);
      if(lower=="location" || lower=="referer" || lower=="origin") text=RedactUrl(text,redacted);
      J::Set(result,key,J::String(text));
    }
  });return result;
}
}
