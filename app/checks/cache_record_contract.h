#pragma once
#include "../src/cache_record_model.h"
namespace gbrowser::checks {
template<class Hash,class Check> void CacheRecordContract(Hash hash,Check check) {
  using namespace gbrowser::cache;
  Entry entry;entry.url="https://game.granbluefantasy.jp/assets/fixture.png?v=123";entry.stored=1000;entry.expires=2000;
  entry.headers="Content-Type: image/png\r\nX-Content-Type-Options: nosniff\r\n";entry.body=std::string("A\0B\n",4);
  const auto encoded=EncodeRecord(entry,hash);const auto decoded=DecodeRecord(encoded,hash);
  check(decoded.url==entry.url && decoded.headers==entry.headers && decoded.body==entry.body && decoded.stored==entry.stored && decoded.expires==entry.expires,"cache record roundtrip changed");
  const auto rejects=[&](const std::string& bytes){bool rejected=false;try {DecodeRecord(bytes,hash);} catch(...) {rejected=true;}check(rejected,"invalid cache record accepted");};
  auto corrupt=encoded;corrupt.back()='X';rejects(corrupt);rejects(encoded+"\n");rejects(encoded.substr(1));
  auto invalid=entry;invalid.url="https://game.granbluefantasy.jp/rest/raid/start.json";rejects(EncodeRecord(invalid,hash));
  invalid=entry;invalid.expires=invalid.stored+kIdleLimit+1;rejects(EncodeRecord(invalid,hash));
  invalid=entry;invalid.body.clear();rejects(EncodeRecord(invalid,hash));
  invalid=entry;invalid.headers=std::string(16385,'x');rejects(EncodeRecord(invalid,hash));
  const auto canonical=std::to_string(entry.stored)+" "+std::to_string(entry.expires)+" "+std::to_string(entry.url.size())+" "+std::to_string(entry.headers.size())+" "+std::to_string(entry.body.size())+"\n"+entry.url+entry.headers+entry.body;
  const auto payload="0"+canonical;rejects("STARRYFISH-CACHE-1\n"+hash(payload)+"\n"+payload);
}
}
