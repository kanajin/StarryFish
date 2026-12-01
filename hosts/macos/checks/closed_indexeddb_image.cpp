#include "closed_indexeddb_image.h"
#include "bundled_extensions.h"
#include "closed_leveldb.h"
#include "fixture_fingerprint.h"
#include "leveldb/db.h"
#include "leveldb/comparator.h"
#include <CommonCrypto/CommonDigest.h>
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <source_location>
#include <string_view>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace starryfish::mac;
namespace fs=std::filesystem;
namespace {
std::string executable;
constexpr char native_marker[]="StarryFish native IndexedDB image fixture v1\n";
constexpr char p0_marker[]="StarryFish synthetic IndexedDB mock-keychain v1\n";
const std::string database_leaf="chrome-extension_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa_0.indexeddb.leveldb";
const std::string blob_leaf="chrome-extension_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa_0.indexeddb.blob";
void Check(bool value,const std::source_location where=std::source_location::current()) { if (!value) throw std::runtime_error("synthetic IndexedDB image check failed at "+std::to_string(where.line())); }
template<class F> void Rejected(F action) { bool failed=false; try { action(); } catch (const StorageFailure&) { failed=true; } Check(failed); }
void Wait(pid_t pid,int expected=0) {
  int status=0; pid_t done; do { done=waitpid(pid,&status,0); } while (done<0 && errno==EINTR);
  Check(done==pid && WIFEXITED(status) && WEXITSTATUS(status)==expected);
}
void Busy(const fs::path& lock) {
  const auto path=lock.string(); const auto pid=fork(); Check(pid>=0);
  if (!pid) { const int fd=open(path.c_str(),O_RDWR|O_NOFOLLOW|O_CLOEXEC); if (fd<0) _exit(1);
    struct flock value{}; value.l_type=F_WRLCK; value.l_whence=SEEK_SET;
    const bool busy=!fcntl(fd,F_GETLK,&value) && value.l_type==F_WRLCK && value.l_pid==getppid(); close(fd); _exit(busy ? 0 : 1); }
  Wait(pid);
}
class Comparator : public leveldb::Comparator {
 public:
  const char* Name() const override { return "idb_cmp1"; }
  int Compare(const leveldb::Slice& a,const leveldb::Slice& b) const override { return leveldb::BytewiseComparator()->Compare(a,b); }
  void FindShortestSeparator(std::string*,const leveldb::Slice&) const override {}
  void FindShortSuccessor(std::string*) const override {}
};
struct Fixture {
  fs::path root,indexed,blob,outputs;
  Fixture() {
    char name[]="/private/tmp/sf-idb-image-XXXXXX"; const auto temporary=mkdtemp(name); Check(temporary); root=temporary;
    PrivateDirectory directory(root); directory.CreateFile("fixture",native_marker); directory.CreateChild("IndexedDB"); directory.CreateChild("outputs");
    indexed=root/"IndexedDB"; outputs=root/"outputs"; const auto source=root.string(); const auto pid=fork(); Check(pid>=0);
    if (!pid) { execl(executable.c_str(),executable.c_str(),"--fixture-create",source.c_str(),nullptr); _exit(3); } Wait(pid);
    PrivateDirectory parent(indexed); parent.CreateChild(blob_leaf); PrivateDirectory blobs(indexed/blob_leaf); blobs.CreateChild("1");
    PrivateDirectory db(blobs.path()/"1"); db.CreateChild("00"); blob=db.path()/"00/1"; PrivateDirectory(blob.parent_path()).CreateFile("1",std::string("blob\0data",9));
  }
  ~Fixture() { fs::remove_all(root); }
};
std::string Identity(const std::string& value) {
  unsigned char hash[32]; CC_SHA256(value.data(),static_cast<CC_LONG>(value.size()),hash); std::string result;
  for (int i=0;i<16;++i) { result+='a'+(hash[i]>>4); result+='a'+(hash[i]&15); } return result;
}
void Actual(int argc,char** argv) {
  Check(argc==5 && (std::string(argv[2])=="clone" || std::string(argv[2])=="omega-clone")); const bool omega=std::string(argv[2])=="omega-clone";
  PrivateDirectory source(argv[1]),first(argv[3]),second(argv[4]);
  constexpr char engine_marker[]="StarryFish synthetic P0 mock-keychain v2";
  Check(source.Read("starryfish-p0-synthetic")== (omega ? std::string(engine_marker,sizeof(engine_marker)) : p0_marker) && first.Empty() && second.Empty() && first.path()!=second.path());
  Check(first.path().string().rfind(second.path().string()+'/',0)!=0 && second.path().string().rfind(first.path().string()+'/',0)!=0);
  for (const auto* target:{&first,&second}) Check(target->path().string().rfind(source.path().string()+'/',0)!=0 && source.path().string().rfind(target->path().string()+'/',0)!=0 && target->path()!=source.path());
  const auto extension=(omega ? fs::path(executable).parent_path().parent_path()/"StarryFishP0.app/Contents/Resources/zeroomega" : source.path()/"IndexedExtension").string();
  const auto prefix="chrome-extension_"+(omega ? std::string(kZeroOmegaId) : Identity(extension))+"_0.indexeddb";
  PrivateDirectory indexed(source.path()/"Default/IndexedDB"); auto names=indexed.Entries(); std::sort(names.begin(),names.end());
  Check(names==std::vector<std::string>{prefix+".blob",prefix+".leveldb"} || (omega && names==std::vector<std::string>{prefix+".leveldb"}));
  const auto before=FixtureFingerprint(source.path());
  { ClosedIndexedDbImage image(indexed,prefix+".leveldb"); Busy(indexed.path()/(prefix+".leveldb")/"LOCK");
    for (const auto* target:{&first,&second}) {
      target->CreateFile("starryfish-p0-synthetic",p0_marker);
      target->CreateFile("indexeddb-clone-ready",omega ? "StarryFish synthetic ZeroOmega IndexedDB clone v1\n" : "StarryFish synthetic IndexedDB clone v1\n");
      target->CreateFile(omega ? "source-extension-key" : "source-extension-path",omega ? kZeroOmegaKey : extension); target->CreateChild("Default"); PrivateDirectory browser(target->path()/"Default");
      image.CopyTo(browser,"IndexedDB"); image.Check(); Busy(indexed.path()/(prefix+".leveldb")/"LOCK");
    }
  }
  Check(FixtureFingerprint(source.path())==before);
  std::cout<<"CAPTURE original_lock_retained=1\nCAPTURE blob_inventory_verified=1\nCAPTURE source_unchanged=1\nPASS native bounded IndexedDB read images; no publication capability\n";
}
}
int main(int argc,char** argv) { try {
  umask(0077); executable=fs::canonical(argv[0]).string();
  if (argc==3 && (std::string_view(argv[1])=="--fixture-create" || std::string_view(argv[1])=="--fixture-crash")) {
    PrivateDirectory root(argv[2]); Check(root.path().filename().string().starts_with("sf-idb-image-") && root.Read("fixture")==native_marker);
    if (std::string_view(argv[1])=="--fixture-crash") {
      PrivateDirectory source(root.path()/"IndexedDB"),target(root.path()/"outputs"); ClosedIndexedDbImage image(source,database_leaf);
      image.CopyTo(target,"crashed",[] { _exit(91); }); return 1;
    }
    Comparator comparator; leveldb::Options options; options.create_if_missing=true; options.comparator=&comparator;
    leveldb::DB* raw=nullptr; Check(leveldb::DB::Open(options,(root.path()/"IndexedDB"/database_leaf).string(),&raw).ok());
    std::unique_ptr<leveldb::DB> db(raw); leveldb::WriteOptions write; write.sync=true;
    Check(db->Put(write,"synthetic","opaque bytes, deliberately not real IDB rows").ok()); return 0;
  }
  if (argc!=1) { Actual(argc,argv); return 0; }
  { Fixture fixture; const auto before=FixtureFingerprint(fixture.indexed);
    Rejected([&] { ClosedLevelDb db(fixture.indexed/database_leaf); db.Read([](auto,auto) {}); });
    { PrivateDirectory source(fixture.indexed),target(fixture.outputs); ClosedIndexedDbImage image(source,database_leaf);
      Rejected([&] { ClosedIndexedDbImage duplicate(source,database_leaf); }); image.Check(); Busy(fixture.indexed/database_leaf/"LOCK");
      image.CopyTo(target,"one"); image.CopyTo(target,"two"); image.Check(); Busy(fixture.indexed/database_leaf/"LOCK");
      Check(!fs::equivalent(fixture.blob,fixture.outputs/"one"/blob_leaf/"1/00/1"));
    }
    // No fingerprint opener runs while LOCK is held.
    Check(FixtureFingerprint(fixture.indexed)==before);
  }
  { Fixture fixture; int ready[2],release[2]; Check(!pipe(ready) && !pipe(release));
    const auto path=(fixture.indexed/database_leaf/"LOCK").string(); const auto pid=fork(); Check(pid>=0);
    if (!pid) {
      close(ready[0]); close(release[1]); const int fd=open(path.c_str(),O_RDWR|O_NOFOLLOW|O_CLOEXEC);
      struct flock lock{}; lock.l_type=F_WRLCK; lock.l_whence=SEEK_SET;
      if (fd<0 || fcntl(fd,F_SETLK,&lock)) _exit(2);
      if (write(ready[1],"r",1)!=1) _exit(3); char value; if (read(release[0],&value,1)!=1) _exit(4); close(fd); _exit(0);
    }
    close(ready[1]); close(release[0]); char value; Check(read(ready[0],&value,1)==1); close(ready[0]);
    PrivateDirectory source(fixture.indexed); Rejected([&] { ClosedIndexedDbImage image(source,database_leaf); });
    Check(write(release[1],"r",1)==1); close(release[1]); Wait(pid); Check(PrivateDirectory(fixture.outputs).Empty());
  }
  for (bool absent:{false,true}) {
    Fixture fixture; fs::remove_all(fixture.indexed/blob_leaf); if (!absent) PrivateDirectory(fixture.indexed).CreateChild(blob_leaf);
    const auto before=FixtureFingerprint(fixture.indexed);
    { PrivateDirectory source(fixture.indexed),target(fixture.outputs); ClosedIndexedDbImage image(source,database_leaf); image.CopyTo(target,"empty");
      Check(fs::exists(fixture.outputs/"empty"/blob_leaf)==!absent); image.Check(); Busy(fixture.indexed/database_leaf/"LOCK");
    } Check(FixtureFingerprint(fixture.indexed)==before);
  }
  { Fixture fixture,other; ClosedLevelDb held(other.indexed/database_leaf);
    fs::remove(fixture.blob); fs::rename(other.indexed/database_leaf/"LOCK",fixture.blob);
    PrivateDirectory source(fixture.indexed); Rejected([&] { ClosedIndexedDbImage image(source,database_leaf); });
    Busy(fixture.blob); Check(PrivateDirectory(fixture.outputs).Empty());
  }
  for (int kind=0;kind<5;++kind) {
    Fixture fixture; const auto before=FixtureFingerprint(fixture.indexed);
    { PrivateDirectory source(fixture.indexed),target(fixture.outputs); ClosedIndexedDbImage image(source,database_leaf);
      if (kind==0) target.CreateFile("occupied","retain");
      if (kind==1) target.CreateChild("occupied");
      if (kind==2) fs::create_symlink(fixture.indexed,fixture.outputs/"occupied");
      if (kind<3) Rejected([&] { image.CopyTo(target,"occupied"); });
      else if (kind==3) Rejected([&] { image.CopyTo(source,"nested"); });
      else Rejected([&] { image.CopyTo(target,"../bad"); });
      Busy(fixture.indexed/database_leaf/"LOCK");
    } Check(FixtureFingerprint(fixture.indexed)==before);
  }
  for (int kind=0;kind<5;++kind) {
    Fixture fixture;
    if (kind==0) { fs::remove(fixture.blob); fs::create_symlink("missing",fixture.blob); }
    if (kind==1) fs::create_hard_link(fixture.blob,fixture.blob.parent_path()/"2");
    if (kind==2) Check(!chmod(fixture.blob.c_str(),0644));
    if (kind==3) { fs::remove(fixture.blob); Check(!mkfifo(fixture.blob.c_str(),0600)); }
    if (kind==4) fs::resize_file(fixture.blob,64*1024*1024);
    PrivateDirectory source(fixture.indexed); Rejected([&] { ClosedIndexedDbImage image(source,database_leaf); });
    Check(PrivateDirectory(fixture.outputs).Empty());
  }
  { Fixture fixture; const auto before=FixtureFingerprint(fixture.indexed);
    { PrivateDirectory source(fixture.indexed),target(fixture.outputs); ClosedIndexedDbImage image(source,database_leaf); bool unknown=false;
      try { image.CopyTo(target,"failed",[] { throw std::runtime_error("synthetic interruption"); }); } catch (const StorageFailure& error) { unknown=error.outcome==WriteOutcome::Unknown; }
      Check(unknown && fs::is_directory(fixture.outputs/"failed")); Rejected([&] { image.Check(); }); Busy(fixture.indexed/database_leaf/"LOCK");
    } Check(FixtureFingerprint(fixture.indexed)==before);
  }
  { Fixture fixture; PrivateDirectory source(fixture.indexed),target(fixture.outputs); ClosedIndexedDbImage image(source,database_leaf); bool unknown=false;
    try { image.CopyTo(target,"mutated",[&] { std::ofstream file(fixture.blob,std::ios::app); file<<'x'; }); } catch (const StorageFailure& error) { unknown=error.outcome==WriteOutcome::Unknown; }
    Check(unknown); Rejected([&] { image.Check(); }); Busy(fixture.indexed/database_leaf/"LOCK");
  }
  for (bool replace:{false,true}) {
    Fixture fixture; const auto before=FixtureFingerprint(fixture.indexed);
    { PrivateDirectory source(fixture.indexed),target(fixture.outputs); ClosedIndexedDbImage image(source,database_leaf); bool unknown=false,done=false;
      try { image.CopyTo(target,"foreign",[&] {
        if (done) return; done=true;
        if (replace) { fs::rename(fixture.outputs/"foreign"/database_leaf,fixture.outputs/"foreign/retained"); PrivateDirectory(fixture.outputs/"foreign").CreateChild(database_leaf); }
        else PrivateDirectory(fixture.outputs/"foreign").CreateFile("foreign","retain");
      }); } catch (const StorageFailure& error) { unknown=error.outcome==WriteOutcome::Unknown; }
      Check(unknown && fs::is_directory(fixture.outputs/"foreign")); Rejected([&] { image.Check(); }); Busy(fixture.indexed/database_leaf/"LOCK");
    } Check(FixtureFingerprint(fixture.indexed)==before);
  }
  { Fixture fixture; PrivateDirectory source(fixture.indexed); ClosedIndexedDbImage image(source,database_leaf);
    const auto pid=fork(); Check(pid>=0); if (!pid) { try { image.Check(); _exit(1); } catch (const StorageFailure&) { _exit(0); } }
    Wait(pid); image.Check(); Busy(fixture.indexed/database_leaf/"LOCK");
  }
  { Fixture fixture; const auto path=fixture.root.string(); const auto pid=fork(); Check(pid>=0);
    if (!pid) { execl(executable.c_str(),executable.c_str(),"--fixture-crash",path.c_str(),nullptr); _exit(3); } Wait(pid,91);
    Check(fs::is_directory(fixture.outputs/"crashed")); PrivateDirectory source(fixture.indexed),target(fixture.outputs); ClosedIndexedDbImage retry(source,database_leaf);
    Rejected([&] { retry.CopyTo(target,"crashed"); });
  }
  std::cout<<"PASS opaque comparator-independent IndexedDB/Blob image, retained exclusion, private no-overwrite copies, bounds, mutation and process interruption\n"; return 0;
} catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; } }
