#import <Foundation/Foundation.h>
#include "component_package.h"
#include <iostream>
int main(int argc,char** argv){
  using namespace starryfish::mac;
  @autoreleasepool {
    try {
      if(argc!=3 || (std::string(argv[2])!="tarou" && std::string(argv[2])!="arcarum-dungeon"))return 2;
      const auto package=InspectHelperArchive(ReadHelperArchive(argv[1]),std::string(argv[2])=="tarou"?HelperRole::Tarou:HelperRole::Arcarum);
      auto text=[](const std::string& value){return [NSString stringWithUTF8String:value.c_str()];};
      auto output=@{@"version":text(package.version),@"archive_sha256":text(package.archive_sha256),@"tree_sha256":text(package.tree_sha256),@"files":@(package.files.size())};
      auto bytes=[NSJSONSerialization dataWithJSONObject:output options:NSJSONWritingSortedKeys error:nil];
      std::cout.write(static_cast<const char*>(bytes.bytes),bytes.length);std::cout<<std::endl;return 0;
    }catch(...){std::cout<<"REJECTED"<<std::endl;return 1;}
  }
}
