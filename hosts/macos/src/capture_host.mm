#import <Foundation/Foundation.h>
#include "capture_host.h"
#include "capture_frame_model.h"
#include "capture_protocol.h"
#include "capture_transport.h"
#include <cerrno>
#include <csignal>
#include <stdexcept>
#include <unistd.h>
namespace starryfish::capture {
using posix::CaptureRequest;
namespace {
NSString* String(const std::string& value) {
  auto result=[[[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding] autorelease];
  if(!result) throw std::runtime_error("invalid_utf8");
  return result;
}
std::string Bytes(NSString* value) {
  auto data=[value dataUsingEncoding:NSUTF8StringEncoding];
  return std::string(static_cast<const char*>(data.bytes),data.length);
}
NSMutableDictionary* Object(const std::string& json) {
  auto data=[NSData dataWithBytes:json.data() length:json.size()];
  id value=[NSJSONSerialization JSONObjectWithData:data options:NSJSONReadingMutableContainers error:nil];
  if(![value isKindOfClass:[NSDictionary class]]) throw std::runtime_error("invalid_json_object");
  return value;
}
std::string Encode(id value) {
  auto data=[NSJSONSerialization dataWithJSONObject:value options:NSJSONWritingSortedKeys|NSJSONWritingWithoutEscapingSlashes error:nil];
  if(!data) throw std::runtime_error("invalid_json_value");
  return std::string(static_cast<const char*>(data.bytes),data.length);
}
std::string Text(NSDictionary* value,NSString* key) {
  id item=value[key];return [item isKindOfClass:[NSString class]]?Bytes(item):std::string{};
}
struct JsonTraits {
  using Value=id;
  static Value Object() {return [NSMutableDictionary dictionary];}
  static Value Array() {return [NSMutableArray array];}
  static Value String(const std::string& value) {return starryfish::capture::String(value);}
  static Value Number(double value) {return @(value);}
  static Value Bool(bool value) {return @(value);}
  static Value Parse(const std::string& text) {
    auto data=[NSData dataWithBytes:text.data() length:text.size()];
    id value=[NSJSONSerialization JSONObjectWithData:data options:NSJSONReadingFragmentsAllowed error:nil];
    if(!value) throw std::runtime_error("invalid_json");return value;
  }
  static bool IsObject(Value value) {return [value isKindOfClass:[NSDictionary class]];}
  static bool IsArray(Value value) {return [value isKindOfClass:[NSArray class]];}
  static bool IsNumber(Value value) {return [value isKindOfClass:[NSNumber class]] && CFGetTypeID((CFTypeRef)value)!=CFBooleanGetTypeID();}
  static double Double(Value value) {return [value doubleValue];}
  static size_t Size(Value value) {return [value count];}
  static Value At(Value value,size_t index) {return [value objectAtIndex:index];}
  static bool IsString(Value value) {return [value isKindOfClass:[NSString class]];}
  static Value Field(Value object,const char* key) {return [object objectForKey:String(key)];}
  static std::string Text(Value value) {return Bytes(value);}
  static void Set(Value object,const std::string& key,Value value) {[object setObject:value forKey:String(key)];}
  static void Append(Value array,Value value) {[array addObject:value];}
  template<class F> static void EachObject(Value object,F visit) {for(NSString* key in object) visit(Bytes(key),[object objectForKey:key]);}
  template<class F> static void EachArray(Value array,F visit) {for(id value in array) visit(value);}
};
NSMutableDictionary* Status(const gbrowser::capture::Status& value) {
  return [[@{@"capture_id":String(value.capture_id),@"state":String(value.state),
      @"mode":String(value.mode),@"retention_seconds":@(value.retention_seconds),@"expired_records":@(value.expired_records),
      @"started_at_ms":@(value.started_at_ms),@"deadline_ms":@(value.deadline_ms),
      @"buffer_bytes":@(value.buffer_bytes),@"record_count":@(value.record_count),
      @"dropped_records":@(value.dropped_records),@"truncated_records":@(value.truncated_records),
      @"filtered_requests":@(value.filtered_requests),@"capacity_bytes":@(value.capacity_bytes),
      @"record_limit_bytes":@(value.record_limit_bytes),@"next_cursor":@(value.next_cursor)} mutableCopy] autorelease];
}
NSMutableDictionary* Metadata(NSDictionary* input) {
  auto output=[NSMutableDictionary dictionary];bool redacted=false;
  for(NSString* key in @[@"url",@"documentURL"])
    if(input[key]) output[key]=String(gbrowser::capture::RedactUrl(Text(input,key),redacted));
  for(NSString* key in @[@"method",@"mimeType",@"protocol",@"type",@"frameId",@"loaderId",@"target_session",@"cdp_request_id"])
    if(input[key]) output[key]=String(Text(input,key));
  for(NSString* key in @[@"status",@"timestamp",@"wallTime",@"encodedDataLength"])
    if([input[key] isKindOfClass:[NSNumber class]]) output[key]=input[key];
  output[@"redacted"]=@(redacted);return output;
}
}
std::string CaptureFrameFields(const std::string& bytes,bool text_frame) {
  @autoreleasepool {return Encode(gbrowser::capture::GbfCooldownExtraction<JsonTraits>(bytes,text_frame));}
}
std::string CaptureBody(const std::string& bytes,const std::string& mime,bool base64) {
  @autoreleasepool {return Encode(gbrowser::capture::RedactBody<JsonTraits>(bytes,mime,base64));}
}
std::string CaptureHeaders(const std::string& json,bool& redacted) {
  @autoreleasepool {return Encode(gbrowser::capture::RedactHeaders<JsonTraits>(Object(json),redacted));}
}
std::string CaptureMetadata(const std::string& json) {
  @autoreleasepool {
    auto input=Object(json);auto result=Metadata(input);bool redacted=[result[@"redacted"] boolValue];
    if([input[@"headers"] isKindOfClass:[NSDictionary class]]) result[@"headers"]=gbrowser::capture::RedactHeaders<JsonTraits>(input[@"headers"],redacted);
    result[@"redacted"]=@(redacted);return Encode(result);
  }
}
std::string CaptureValue(const std::string& json,bool& redacted) {
  @autoreleasepool {return Encode(gbrowser::capture::RedactJson<JsonTraits>(JsonTraits::Parse(json),redacted));}
}
gbrowser::capture::InitiatorSources CaptureSources(const std::string& json) {
  @autoreleasepool {gbrowser::capture::InitiatorSources sources;gbrowser::capture::InspectSources<JsonTraits>(Object(json),sources);return sources;}
}
CaptureSession::CaptureSession(size_t capacity,size_t limit):model_(std::to_string(getpid()),capacity,limit) {}
std::string CaptureSession::Call(const std::string& method,const std::string& arguments) {
  @autoreleasepool {
    if(arguments.size()>65536) throw std::runtime_error("arguments_too_large");
    const auto args=gbrowser::capture::ParseToolArguments<JsonTraits>(method,Object(arguments));
    if(method=="gbf_capture_start") {
      auto result=Status(model_.Start(args.duration_seconds));
      result[@"observer_state"]=@"arming; wait for observer_ready records before triggering actions";
      return Encode(result);
    }
    const auto& id=args.capture_id;
    if(method=="gbf_capture_status") return Encode(Status(model_.Get(id)));
    if(method=="gbf_capture_stop") return Encode(Status(model_.Stop(id)));
    if(method=="gbf_capture_clear") return Encode(Status(model_.Clear(id)));
    const auto page=model_.Read(id,args.cursor,args.limit);
    auto result=Status(page.status);auto records=[NSMutableArray array];
    for(const auto& record:page.records) [records addObject:Object(record)];
    result[@"records"]=records;result[@"next_cursor"]=@(page.next_cursor);
    result[@"has_more"]=@(page.has_more);result[@"cursor_gap"]=@(page.cursor_gap);
    return Encode(result);
  }
}
void CaptureSession::Add(const std::string& id,size_t view,const std::string& request,const std::string& kind,const std::string& json) {
  @autoreleasepool {
    model_.Add(id,[&](uint64_t record_id,uint64_t observed,size_t limit) {
      auto record=Object(json);
      const auto identity=[&] {
        record[@"capture_id"]=String(id);record[@"request_id"]=String(request);record[@"kind"]=String(kind);
        record[@"record_id"]=@(record_id);record[@"view_id"]=@(view);record[@"observed_at_ms"]=@(observed);
      };
      identity();auto encoded=Encode(record);bool truncated=false;
      if(encoded.size()+128>limit) {
        record=Metadata(record);identity();
        NSString* url=record[@"url"];
        if([url lengthOfBytesUsingEncoding:NSUTF8StringEncoding]>4096) {
          // Bound on complete Unicode characters rather than splitting UTF-8 bytes.
          NSUInteger count=0;
          while(count<url.length) {
            const auto next=NSMaxRange([url rangeOfComposedCharacterSequenceAtIndex:count]);
            if([[url substringToIndex:next] lengthOfBytesUsingEncoding:NSUTF8StringEncoding]>4096) break;
            count=next;
          }
          record[@"url"]=[url substringToIndex:count];
        }
        record[@"truncated"]=@YES;record[@"body_unavailable"]=@YES;record[@"reason"]=@"record_limit";
        encoded=Encode(record);truncated=true;
      } else truncated=encoded.find("\"truncated\":true")!=std::string::npos;
      return gbrowser::capture::EncodedRecord{std::move(encoded),truncated};
    });
  }
}
std::string CaptureCommand(CaptureSession& session,const std::string& command) {
  @autoreleasepool {
    auto response=[NSMutableDictionary dictionary];
    try {
      if(command.size()>65536) throw std::runtime_error("invalid_capture_request_size");
      auto request=Object(command);id arguments=request[@"arguments"]?:@{};
      if(![arguments isKindOfClass:[NSDictionary class]]) throw std::runtime_error("invalid_capture_arguments");
      response[@"result"]=Object(session.Call(Text(request,@"method"),Encode(arguments)));
    } catch(const std::exception& e) {response[@"error"]=String(e.what());}
    catch(...) {response[@"error"]=@"invalid_capture_request";}
    return Encode(response);
  }
}
int RunCaptureMcp(pid_t browser) {
  if(browser<=0) return 2;
  signal(SIGPIPE,SIG_IGN);
  std::string line;
  for(;;) {
    char byte=0;const auto count=read(STDIN_FILENO,&byte,1);
    if(count<0 && errno==EINTR) continue;
    if(count<0) return 3;
    if(!count) return 0;
    if(byte!='\n') {if(line.size()>=65536) return 2;line+=byte;continue;}
    @autoreleasepool {
      auto response=[NSMutableDictionary dictionaryWithObject:@"2.0" forKey:@"jsonrpc"];
      try {
        auto request=Object(line);line.clear();
        if(!request[@"id"]) continue;
        response[@"id"]=request[@"id"];
        const auto method=Text(request,@"method");auto result=[NSMutableDictionary dictionary];
        id parameters=request[@"params"]?:@{};
        if(![parameters isKindOfClass:[NSDictionary class]]) throw std::runtime_error("invalid_parameters");
        if(method=="initialize") {
          auto protocol=Text(parameters,@"protocolVersion");
          if(protocol!="2024-11-05" && protocol!="2025-03-26" && protocol!="2025-06-18") protocol="2025-06-18";
          result[@"protocolVersion"]=String(protocol);result[@"capabilities"]=@{@"tools":@{}};
          result[@"serverInfo"]=@{@"name":@"starryfish-gbf-capture",@"version":@"1"};
          result[@"instructions"]=String(gbrowser::capture::Instructions());
        } else if(method=="ping") {}
        else if(method=="tools/list") result[@"tools"]=JsonTraits::Parse(gbrowser::capture::ToolsJson());
        else if(method=="tools/call") {
          const auto name=Text(parameters,@"name");
          if(!gbrowser::capture::IsTool(name)) throw std::runtime_error("unknown_tool");
          id arguments=[parameters objectForKey:@"arguments"]?:@{};
          if(![arguments isKindOfClass:[NSDictionary class]]) throw std::runtime_error("invalid_arguments");
          auto payload=[NSMutableDictionary dictionary];
          try {payload=Object(CaptureRequest(browser,Encode(@{@"method":String(name),@"arguments":arguments})));}
          catch(const std::exception& e) {payload[@"error"]=String(e.what());}
          result[@"content"]=@[@{@"type":@"text",@"text":String(Encode(payload))}];
          result[@"isError"]=@(payload[@"error"]!=nil);
        } else throw std::runtime_error("unknown_method");
        response[@"result"]=result;
      } catch(...) {
        line.clear();if(!response[@"id"]) response[@"id"]=[NSNull null];
        response[@"error"]=@{@"code":@(-32600),@"message":@"Invalid request or unsupported method"};
      }
      const auto output=Encode(response)+"\n";size_t offset=0;
      while(offset<output.size()) {
        const auto written=write(STDOUT_FILENO,output.data()+offset,output.size()-offset);
        if(written<0 && errno==EINTR) continue;
        if(written<=0) return 3;
        offset+=static_cast<size_t>(written);
      }
    }
  }
}
}
