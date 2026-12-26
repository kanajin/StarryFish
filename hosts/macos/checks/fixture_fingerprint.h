#pragma once
#include "local_store.h"
#include "component_package.h"
#include <algorithm>
#include <sys/stat.h>
#include <unistd.h>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <map>

namespace starryfish::mac {
// Test-only: compare closed synthetic trees without opening a browser database.
inline std::string FixtureFingerprint(const std::filesystem::path& root,std::map<std::string,std::string>* entries=nullptr){
  const auto need=[](bool value){if(!value)throw StorageFailure();};
  need(!entries || entries->empty());
  PrivateDirectory held(root);std::vector<std::filesystem::path> paths{root};
  for(auto it=std::filesystem::recursive_directory_iterator(root);it!=std::filesystem::recursive_directory_iterator();++it){
    need(it.depth()<=32 && paths.size()<10000 && !it->is_symlink());paths.push_back(it->path());
  }
  std::sort(paths.begin(),paths.end());std::string inventory;size_t total=0;
  for(const auto& path:paths){
    const auto start=inventory.size();
    struct stat info{};need(!lstat(path.c_str(),&info) && info.st_uid==getuid() && !(info.st_mode&077) && (S_ISDIR(info.st_mode) || (S_ISREG(info.st_mode) && info.st_nlink==1)));
    const auto name=path.lexically_relative(root).string();inventory+=std::to_string(name.size())+'\n'+name;
    inventory+=std::to_string(info.st_dev)+' '+std::to_string(info.st_ino)+' '+std::to_string(info.st_uid)+' '+std::to_string(info.st_mode)+' '+std::to_string(info.st_nlink)+' '+std::to_string(info.st_size)+' '+std::to_string(info.st_mtimespec.tv_sec)+' '+std::to_string(info.st_mtimespec.tv_nsec)+' '+std::to_string(info.st_ctimespec.tv_sec)+' '+std::to_string(info.st_ctimespec.tv_nsec)+'\n';
    if(S_ISREG(info.st_mode)){
      PrivateDirectory parent(path.parent_path());struct File{int fd;~File(){if(fd>=0)close(fd);}} file{openat(parent.fd(),path.filename().c_str(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC)};
      const auto unchanged=[&]{struct stat current{};need(file.fd>=0 && !fstat(file.fd,&current) && current.st_dev==info.st_dev && current.st_ino==info.st_ino && current.st_uid==info.st_uid && current.st_mode==info.st_mode && current.st_nlink==info.st_nlink && current.st_size==info.st_size && current.st_mtimespec.tv_sec==info.st_mtimespec.tv_sec && current.st_mtimespec.tv_nsec==info.st_mtimespec.tv_nsec && current.st_ctimespec.tv_sec==info.st_ctimespec.tv_sec && current.st_ctimespec.tv_nsec==info.st_ctimespec.tv_nsec);};
      unchanged();need(info.st_size>=0 && info.st_size<=16*1024*1024);std::string bytes;std::array<char,16384> buffer{};
      for(;;){const auto count=read(file.fd,buffer.data(),buffer.size());if(count<0 && errno==EINTR)continue;need(count>=0);if(!count)break;need(bytes.size()+count<=16*1024*1024);bytes.append(buffer.data(),count);}
      unchanged();parent.Verify();need(bytes.size()==static_cast<size_t>(info.st_size) && bytes.size()<=64*1024*1024-total);total+=bytes.size();inventory+=HelperDigest(bytes)+'\n';
    }
    if(entries)need(entries->emplace(name,HelperDigest(inventory.substr(start))).second);
  }
  held.Verify();return HelperDigest(inventory);
}
}
