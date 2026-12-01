#import <Foundation/Foundation.h>
#include "component_package.h"
#include "checked_json.h"
#include <CommonCrypto/CommonDigest.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <cstring>
#include <fcntl.h>
#include <set>
#include <stdexcept>
#include <string_view>
#include <sys/stat.h>
#include <sys/mount.h>
#include <unistd.h>
#include <vector>
#include <zlib.h>

namespace starryfish::mac {
namespace {
constexpr size_t ArchiveLimit=64*1024*1024,TotalLimit=32*1024*1024;
void Need(bool ok){if(!ok) throw std::runtime_error("助手压缩包格式、权限或内容未通过核验；原有助手保持不变。");}
std::string Text(NSString* value){Need([value isKindOfClass:[NSString class]]);auto bytes=[value dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];Need(bytes);return {static_cast<const char*>(bytes.bytes),bytes.length};}
std::string Lower(std::string value){for(auto& c:value) if(c>='A' && c<='Z') c+='a'-'A';return value;}
void Member(const std::string& name){
  Need(!name.empty() && name.size()<=240 && std::all_of(name.begin(),name.end(),[](unsigned char c){return c>=32 && c<127 && std::string("<>:\"|?*\\").find(c)==std::string::npos;}));
  size_t start=0,depth=0;
  for(;;){const auto end=name.find('/',start);auto part=name.substr(start,end-start);
    Need(++depth<=16 && !part.empty() && part!="." && part!=".." && part.back()!='.' && part.back()!=' ');
    auto device=Lower(part.substr(0,part.find('.')));
    Need(device!="con" && device!="prn" && device!="aux" && device!="nul" && device!="conin$" && device!="conout$" &&
        !(device.size()==4 && (device.substr(0,3)=="com" || device.substr(0,3)=="lpt") && device[3]>='1' && device[3]<='9'));
    if(end==name.npos) break;start=end+1;
  }
}
uint32_t U32(const std::string& raw,size_t offset){Need(offset<=raw.size() && raw.size()-offset>=4);uint32_t n=0;for(int i=0;i<4;++i)n|=uint32_t(static_cast<unsigned char>(raw[offset+i]))<<(8*i);return n;}
uint16_t U16(const std::string& raw,size_t offset){Need(offset<=raw.size() && raw.size()-offset>=2);return static_cast<unsigned char>(raw[offset])|(uint16_t(static_cast<unsigned char>(raw[offset+1]))<<8);}
void Extra(const std::string& raw,size_t offset,size_t length){
  Need(offset<=raw.size() && length<=raw.size()-offset);const auto end=offset+length;std::set<unsigned> seen;
  while(offset<end){Need(end-offset>=4);const auto kind=U16(raw,offset),size=U16(raw,offset+2);offset+=4;Need(seen.insert(kind).second && size<=end-offset);
    if(kind==0x5455) Need(size>=1 && size<=13 && !(static_cast<unsigned char>(raw[offset])&~7) && (size-1)%4==0);
    else if(kind==0x7875){Need(size>=3 && raw[offset]==1);const auto uid=static_cast<unsigned char>(raw[offset+1]);Need(uid>=1 && uid<=8 && 2+uid<size);const auto gid=static_cast<unsigned char>(raw[offset+2+uid]);Need(gid>=1 && gid<=8 && size==3+uid+gid);}
    else Need(false);
    offset+=size;
  }
}
struct Entry {std::string name;bool directory;uint32_t crc;size_t size,packed,start,body,end;uint16_t flags,method;};
std::vector<Entry> Directory(const std::string& raw){
  Need(raw.size()>=22 && raw.size()<=ArchiveLimit && U32(raw,0)==0x04034b50);
  size_t end=raw.size()-22;bool found=false;
  for(;;){if(U32(raw,end)==0x06054b50){found=true;break;}if(!end || raw.size()-end>=65557)break;--end;}
  Need(found && !U16(raw,end+4) && !U16(raw,end+6));const auto count=U16(raw,end+10);const size_t offset=U32(raw,end+16),central=U32(raw,end+12);
  Need(count && count<=4096 && count==U16(raw,end+8) && offset<=end && central==end-offset && end+22+U16(raw,end+20)==raw.size());
  std::map<std::string,std::string> paths;std::set<std::string> explicit_names;std::vector<Entry> entries;size_t position=offset,total=0,compressed=0;
  while(position<end){
    Need(entries.size()<count && end-position>=46 && U32(raw,position)==0x02014b50);
    const size_t length=U16(raw,position+28),extra=U16(raw,position+30),note=U16(raw,position+32);
    Need(length && length<=241 && length+extra+note<=end-position-46 && !U16(raw,position+34));
    const auto name=raw.substr(position+46,length);const bool directory=name.back()=='/';const auto canonical=directory?name.substr(0,name.size()-1):name;
    Member(canonical);Need(explicit_names.insert(Lower(canonical)).second);size_t part=0;
    for(;;){const auto slash=canonical.find('/',part);const auto path=canonical.substr(0,slash);const auto identity=path+(slash!=canonical.npos || directory?"/":"");
      auto [it,inserted]=paths.emplace(Lower(path),identity);Need(inserted || it->second==identity);if(slash==canonical.npos)break;part=slash+1;
    }
    const auto attr=U32(raw,position+38),kind=(attr>>16)&0xf000;
    Need((!kind || kind==(directory?0x4000:0x8000)) && !(attr&0x400) && (directory || !(attr&0x10)));
    Entry entry{name,directory,U32(raw,position+16),U32(raw,position+24),U32(raw,position+20),U32(raw,position+42),0,0,U16(raw,position+8),U16(raw,position+10)};
    Need((entry.method==0 || entry.method==8) && !(entry.flags&~(8|0x800|(entry.method==8?6:0))) && entry.size<=TotalLimit && entry.packed<=ArchiveLimit &&
        entry.size<=std::max(size_t(1),entry.packed)*200 && (!directory || !entry.size) && (entry.size || entry.packed<=64) && (entry.method!=0 || entry.size==entry.packed));
    total+=entry.size;compressed+=entry.packed;Need(total<=TotalLimit && compressed<=raw.size());Extra(raw,position+46+length,extra);
    const auto start=entry.start;Need(start<=offset && offset-start>=30 && U32(raw,start)==0x04034b50 && U16(raw,start+6)==entry.flags && U16(raw,start+8)==entry.method);
    const size_t local_name=U16(raw,start+26),local_extra=U16(raw,start+28);entry.body=start+30+local_name+local_extra;
    Need(local_name==length && entry.body<=offset && raw.substr(start+30,local_name)==name && entry.packed<=offset-entry.body);Extra(raw,start+30+local_name,local_extra);
    entry.end=entry.body+entry.packed;const auto crc=U32(raw,start+14),packed=U32(raw,start+18),unpacked=U32(raw,start+22);
    if(entry.flags&8){Need((!crc || crc==entry.crc) && (!packed || packed==entry.packed) && (!unpacked || unpacked==entry.size));
      const auto descriptor=entry.end+(entry.end+4<=offset && U32(raw,entry.end)==0x08074b50?4:0);
      Need(descriptor<=offset && offset-descriptor>=12 && U32(raw,descriptor)==entry.crc && U32(raw,descriptor+4)==entry.packed && U32(raw,descriptor+8)==entry.size);entry.end=descriptor+12;
    } else Need(crc==entry.crc && packed==entry.packed && unpacked==entry.size);
    entries.push_back(entry);position+=46+length+extra+note;
  }
  Need(position==end && entries.size()==count);auto ordered=entries;std::sort(ordered.begin(),ordered.end(),[](const auto& a,const auto& b){return a.start<b.start;});
  size_t previous=0;for(const auto& entry:ordered){Need(entry.start>=previous && (previous || !entry.start));previous=entry.end;}
  return entries;
}
std::string Expand(const std::string& raw,const Entry& entry){
  std::string bytes(entry.size,'\0');
  if(entry.method==0) bytes=raw.substr(entry.body,entry.packed);
  else {
    z_stream stream{};Need(inflateInit2(&stream,-MAX_WBITS)==Z_OK);
    struct End {z_stream* stream;~End(){inflateEnd(stream);}} end{&stream};
    unsigned char empty=0;stream.next_in=reinterpret_cast<Bytef*>(const_cast<char*>(raw.data()+entry.body));stream.avail_in=static_cast<uInt>(entry.packed);
    stream.next_out=entry.size?reinterpret_cast<Bytef*>(bytes.data()):&empty;stream.avail_out=static_cast<uInt>(entry.size?entry.size:1);
    Need(inflate(&stream,Z_FINISH)==Z_STREAM_END && stream.total_in==entry.packed && stream.total_out==entry.size);
  }
  Need(bytes.size()==entry.size && crc32(0,reinterpret_cast<const Bytef*>(bytes.data()),static_cast<uInt>(bytes.size()))==entry.crc);return bytes;
}
// Foundation supplies Unicode/number decoding. This pass rejects duplicate
// decoded keys and bounds depth/nodes before Foundation chooses object values.
class JsonCheck {
 public:
  JsonCheck(const std::string& raw,size_t limit,std::vector<JsonMemberSpan>* members=nullptr):raw_(raw),members_(members){Need(limit<=16*1024*1024 && !raw.empty() && raw.size()<=limit);Value(0);Space();Need(at_==raw_.size());}
 private:
  void Space(){while(at_<raw_.size() && std::string(" \t\r\n").find(raw_[at_])!=std::string::npos)++at_;}
  bool Eat(char c){Space();if(at_<raw_.size() && raw_[at_]==c){++at_;return true;}return false;}
  std::string String(){Space();const auto start=at_;Need(at_<raw_.size() && raw_[at_++]=='"');bool ended=false;
    while(at_<raw_.size()){const auto c=static_cast<unsigned char>(raw_[at_++]);if(c=='"'){ended=true;break;}Need(c>=32);if(c=='\\'){Need(at_<raw_.size());const char escape=raw_[at_++];
      if(escape=='u'){Need(raw_.size()-at_>=4);for(int i=0;i<4;++i)Need(std::isxdigit(static_cast<unsigned char>(raw_[at_++])));}else Need(std::string("\"\\/bfnrt").find(escape)!=std::string::npos);
    }}
    Need(ended);auto data=[NSData dataWithBytes:raw_.data()+start length:at_-start];id value=[NSJSONSerialization JSONObjectWithData:data options:NSJSONReadingFragmentsAllowed error:nil];
    Need([value isKindOfClass:[NSString class]] && [value dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO]);return Text(value);
  }
  void Value(size_t depth){Space();Need(depth<=32 && ++nodes_<=65536 && at_<raw_.size());
    if(Eat('{')){std::set<std::string> keys;if(Eat('}'))return;do{
      Space();const auto key_begin=at_;auto key=String();const auto key_end=at_;Need(keys.insert(std::move(key)).second && Eat(':'));
      Space();const auto value_begin=at_;Value(depth+1);if(members_ && !depth)members_->push_back({key_begin,key_end,value_begin,at_});
    }while(Eat(','));Need(Eat('}'));return;}
    if(Eat('[')){if(Eat(']'))return;do{Value(depth+1);}while(Eat(','));Need(Eat(']'));return;}
    if(raw_[at_]=='"'){String();return;}
    for(const auto* word:{"true","false","null"}){const size_t size=std::strlen(word);if(raw_.compare(at_,size,word)==0){at_+=size;return;}}
    const auto start=at_;if(raw_[at_]=='-')++at_;Need(at_<raw_.size());
    if(raw_[at_]=='0')++at_;else {Need(raw_[at_]>='1' && raw_[at_]<='9');while(at_<raw_.size() && std::isdigit(static_cast<unsigned char>(raw_[at_])))++at_;}
    if(at_<raw_.size() && raw_[at_]=='.'){++at_;const auto digits=at_;while(at_<raw_.size() && std::isdigit(static_cast<unsigned char>(raw_[at_])))++at_;Need(at_>digits);}
    if(at_<raw_.size() && (raw_[at_]=='e' || raw_[at_]=='E')){++at_;if(at_<raw_.size() && (raw_[at_]=='+' || raw_[at_]=='-'))++at_;const auto digits=at_;while(at_<raw_.size() && std::isdigit(static_cast<unsigned char>(raw_[at_])))++at_;Need(at_>digits);}
    Need(at_-start<=64);
  }
  const std::string& raw_;std::vector<JsonMemberSpan>* members_;size_t at_=0,nodes_=0;
};
NSDictionary* Object(id value){Need([value isKindOfClass:[NSDictionary class]]);return value;}
NSArray* Array(id value,size_t maximum){Need([value isKindOfClass:[NSArray class]] && [value count]<=maximum);return value;}
void Keys(NSDictionary* object,const std::set<std::string>& allowed){for(id key in object)Need(allowed.count(Text(key)));}
void Scope(id value,const std::set<std::string>& allowed,bool nonempty=false){auto array=value?Array(value,256):@[];Need(!nonempty || [array count]);std::set<std::string> seen;for(id item in array){const auto s=Text(item);Need(allowed.count(s) && seen.insert(s).second);}}
std::string Manifest(const std::map<std::string,std::string>& files,HelperRole role){
  const auto found=files.find("manifest.json");Need(found!=files.end());auto m=Object(CheckedJson(found->second,256*1024));
  Keys(m,{"manifest_version","name","version","description","icons","permissions","optional_permissions","host_permissions","optional_host_permissions","background","content_scripts","web_accessible_resources","action","minimum_chrome_version","author","short_name","version_name","homepage_url","default_locale"});
  id mv=m[@"manifest_version"];Need([mv isKindOfClass:[NSNumber class]] && CFGetTypeID((__bridge CFTypeRef)mv)!=CFBooleanGetTypeID() && !CFNumberIsFloatType((__bridge CFNumberRef)mv) && [mv longLongValue]==3);
  const bool tarou=role==HelperRole::Tarou;Need(Text(m[@"name"])==(tarou?"Tarou":"arcarum-dungeon"));const auto version=Text(m[@"version"]);Need(!version.empty() && version.size()<=23);
  size_t start=0,parts=0;bool positive=false;for(;;){const auto end=version.find('.',start);const auto part=version.substr(start,end-start);Need(++parts<=4 && !part.empty() && part.size()<=5 && (part.size()==1 || part[0]!='0') && part.find_first_not_of("0123456789")==part.npos);const auto n=std::stoul(part);Need(n<=65535);positive|=n>0;if(end==version.npos)break;start=end+1;}Need(positive);
  std::set<std::string> permissions={"storage","tabs","scripting"},hosts={"*://*.granbluefantasy.jp/*","*://gbf.game.mbga.jp/*","*://*.akamaized.net/*"},matches={"*://*.granbluefantasy.jp/*","*://gbf.game.mbga.jp/*"};
  if(tarou){permissions.insert({"unlimitedStorage","notifications","debugger","webRequest","contextMenus","sidePanel"});hosts.insert("*://localhost/*");matches.insert("*://localhost/*");}else permissions.insert("windows");
  for(NSString* key in @[@"permissions",@"optional_permissions"])Scope(m[key],permissions);
  for(NSString* key in @[@"host_permissions",@"optional_host_permissions"])Scope(m[key],hosts);
  const auto asset=[&](id value){auto path=Text(value);if(path.rfind("./",0)==0)path.erase(0,2);Member(path);Need(path.find_first_of("%#")==path.npos && files.count(path));};
  const auto assets=[&](id value){for(id item in Array(value,4096))asset(item);};
  const auto icons=[&](id value){if([value isKindOfClass:[NSString class]])asset(value);else {auto table=Object(value);Need(table.count<=128);for(id key in table)asset(table[key]);}};
  if(m[@"icons"])icons(m[@"icons"]);
  if(m[@"background"]){auto b=Object(m[@"background"]);Keys(b,{"service_worker","type"});asset(b[@"service_worker"]);Need(!b[@"type"] || [b[@"type"] isEqual:@"module"]);}
  if(m[@"content_scripts"])for(id item in Array(m[@"content_scripts"],256)){auto s=Object(item);Keys(s,{"matches","js","css","run_at","world"});Scope(s[@"matches"],matches,true);Need(!s[@"world"] || [s[@"world"] isEqual:@"ISOLATED"]);Need(!s[@"run_at"] || [s[@"run_at"] isEqual:@"document_end"]);for(NSString* key in @[@"js",@"css"])if(s[key])assets(s[key]);}
  if(m[@"web_accessible_resources"])for(id item in Array(m[@"web_accessible_resources"],64)){auto group=Object(item);Keys(group,{"matches","resources"});Need(group.count==2);Scope(group[@"matches"],matches,true);auto list=Array(group[@"resources"],1);Need(list.count==1 && Text(list[0])==(tarou?"inject.js":"src/content/inject.js"));assets(list);}
  if(m[@"action"]){auto a=Object(m[@"action"]);Keys(a,{"default_title","default_icon","default_popup"});if(a[@"default_icon"])icons(a[@"default_icon"]);if(a[@"default_popup"] && ![a[@"default_popup"] isEqual:@""])asset(a[@"default_popup"]);}
  Need(files.count(tarou?"src/views/sidePanel/main.html":"src/panel/index.html"));return version;
}
}
id CheckedJson(const std::string& bytes,size_t limit){
  JsonCheck checked(bytes,limit);auto data=[NSData dataWithBytes:bytes.data() length:bytes.size()];
  id value=[NSJSONSerialization JSONObjectWithData:data options:NSJSONReadingFragmentsAllowed error:nil];Need(value);return value;
}
std::vector<JsonMemberSpan> CheckedJsonObjectMembers(const std::string& bytes,size_t limit){
  std::vector<JsonMemberSpan> result;JsonCheck checked(bytes,limit,&result);
  auto data=[NSData dataWithBytes:bytes.data() length:bytes.size()];id value=[NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
  Need([value isKindOfClass:[NSDictionary class]] && [value count]==result.size());return result;
}
std::string HelperDigest(const std::string& bytes){unsigned char digest[CC_SHA256_DIGEST_LENGTH];CC_SHA256(bytes.data(),static_cast<CC_LONG>(bytes.size()),digest);std::string result;for(auto c:digest){result+="0123456789abcdef"[c>>4];result+="0123456789abcdef"[c&15];}return result;}
HelperPackage CheckHelperFiles(std::map<std::string,std::string> files,HelperRole role){
  @autoreleasepool {Need(!files.empty() && files.size()<=1024);size_t total=0;std::string tree="[";std::set<std::string> folded;
    std::map<std::string,std::string> paths;
    for(const auto& [name,bytes]:files){Member(name);Need(folded.insert(Lower(name)).second);size_t start=0;
      for(;;){const auto slash=name.find('/',start);const auto path=name.substr(0,slash);const auto identity=path+(slash==name.npos?"":"/");auto [it,inserted]=paths.emplace(Lower(path),identity);Need(inserted || it->second==identity);if(slash==name.npos)break;start=slash+1;}
      total+=bytes.size();Need(total<=TotalLimit);if(tree.size()>1)tree+=',';tree+="[\""+name+"\",\""+HelperDigest(bytes)+"\"]";
    }
    tree+=']';auto version=Manifest(files,role);return {role,version,"",HelperDigest(tree),std::move(files),""};
  }
}
HelperPackage InspectHelperArchive(const std::string& raw,HelperRole role){
  const auto entries=Directory(raw);std::string root;size_t manifests=0;
  for(const auto& e:entries)if(!e.directory && Lower(e.name.substr(e.name.find_last_of('/')==e.name.npos?0:e.name.find_last_of('/')+1))=="manifest.json"){Need(e.name.ends_with("manifest.json") && e.size && e.size<=256*1024);root=e.name.substr(0,e.name.size()-13);++manifests;}Need(manifests==1);
  std::map<std::string,std::string> files;
  for(const auto& e:entries){Need(e.name.rfind(root,0)==0 || (e.directory && root.rfind(e.name,0)==0));auto bytes=Expand(raw,e);if(!e.directory){Need(files.size()<1024);files.emplace(e.name.substr(root.size()),std::move(bytes));}}
  auto result=CheckHelperFiles(std::move(files),role);result.archive_sha256=HelperDigest(raw);result.archive_prefix=root;return result;
}
std::string ReadHelperArchive(const std::filesystem::path& path){
  Need(path.is_absolute() && path==path.lexically_normal() && path.native().size()<=8192 && path.native().find('\0')==std::string::npos && Lower(path.extension().string())==".zip");std::vector<int> fds;std::vector<std::string> names;
  struct Close {std::vector<int>& fds;~Close(){for(int fd:fds)close(fd);}} closer{fds};
  const int root=open("/",O_RDONLY|O_DIRECTORY|O_CLOEXEC);Need(root>=0);fds.push_back(root);
  for(const auto& component:path.parent_path().relative_path()){const auto name=component.string();Need(name!="." && name!=".." && !name.empty());const int next=openat(fds.back(),name.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);Need(next>=0);fds.push_back(next);names.push_back(name);}
  const auto leaf=path.filename().string();const int file=openat(fds.back(),leaf.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);Need(file>=0);fds.push_back(file);names.push_back(leaf);struct stat before{},after{};
  struct statfs volume{};Need(!fstatfs(file,&volume) && (volume.f_flags&MNT_LOCAL));
  Need(!fstat(file,&before) && S_ISREG(before.st_mode) && before.st_nlink==1 && before.st_size>=22 && static_cast<uint64_t>(before.st_size)<=ArchiveLimit);
  std::string raw(static_cast<size_t>(before.st_size),'\0');size_t at=0;while(at<raw.size()){const auto count=read(file,raw.data()+at,raw.size()-at);if(count<0 && errno==EINTR)continue;Need(count>0);at+=count;}char extra;Need(read(file,&extra,1)==0 && !fstat(file,&after));
  Need(before.st_dev==after.st_dev && before.st_ino==after.st_ino && before.st_size==after.st_size && before.st_mtimespec.tv_sec==after.st_mtimespec.tv_sec && before.st_mtimespec.tv_nsec==after.st_mtimespec.tv_nsec);
  for(size_t i=1;i<fds.size();++i){struct stat held{},current{};Need(!fstat(fds[i],&held) && !fstatat(fds[i-1],names[i-1].c_str(),&current,AT_SYMLINK_NOFOLLOW) && held.st_dev==current.st_dev && held.st_ino==current.st_ino);}
  return raw;
}
}
