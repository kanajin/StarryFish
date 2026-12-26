#pragma once
#include <stdexcept>
#include <string>
namespace gbrowser::checks {
template<class Extract> void CaptureFrameContract(Extract extract) {
  const auto check=[](bool value){if(!value) throw std::runtime_error("capture WebSocket candidate contract mismatch");};
  const auto count=[&](const std::string& output,int expected) {
    const auto position=output.find("\"field_count\":");check(position!=output.npos);
    check(std::stod(output.substr(position+14))==expected);
  };
  auto result=extract(R"(42["battle",{"party":[{"abilities":[{"cooldown":4},{"recast":"7"}]}],"token":"hidden"}])",true);
  count(result,2);check(result.find("prefixed_json")!=result.npos && result.find("unverified_candidates")!=result.npos && result.find("hidden")==result.npos && result.find("battle")==result.npos);
  result=extract("skill_cd=6&password=hidden",true);count(result,1);check(result.find("hidden")==result.npos);
  result=extract(R"({"damage":42,"session":"hidden"})",true);count(result,0);check(result.find("no_cd_fields")!=result.npos && result.find("hidden")==result.npos);
  result=extract("opaque",false);count(result,0);check(result.find("binary_skipped")!=result.npos);
  result=extract(R"({"secret":{"skill_cd":42},"%2573ession":{"abilities":[{"cd":43}]},"cooldown":{"token":{"value":44}},"abilities":[{"cd":5}]})",true);
  count(result,1);check(result.find("42")==result.npos && result.find("43")==result.npos && result.find("44")==result.npos);
  count(extract(R"({"first":{"cooldown":5},"second":{"cooldown":5}})",true),2);
  count(extract("ability_cd=5&ability_cd=5&session[skill_cd]=42",true),2);
  count(extract(R"({"skill_cd":[0,99,"7",-1,100,1.5,"7x",true,null]})",true),3);
  for(const auto* malformed:{R"(~m~12~m~{"skill_cd":6})",R"(42["event",{"skill_cd":6}]trailing)"})
    check(extract(malformed,true).find("unrecognized_frame")!=std::string::npos);
  check(extract(std::string(1024*1024+1,'x'),true).find("body_limit")!=std::string::npos);
  std::string fields="{\"skill_cd\":[";
  for(int i=0;i<65;++i) fields+=(i?",5":"5");
  fields+="]}";
  result=extract(fields,true);count(result,64);check(result.find("\"truncated\":true")!=result.npos);
  std::string array="[";
  for(int i=0;i<4100;++i) array+=(i?",0":"0");
  array+="]";
  check(extract(array,true).find("\"truncated\":true")!=std::string::npos);
  std::string deep=R"({"skill_cd":5})";for(int i=0;i<34;++i) deep="["+deep+"]";
  check(extract(deep,true).find("\"truncated\":true")!=std::string::npos);
}
}
