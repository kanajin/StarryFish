#include "component_store.h"
#include <iostream>
#include <unistd.h>
int main(int argc,char** argv){
  using namespace starryfish::mac;
  try {
    if(argc<3)return 2;const std::string command=argv[2];const int stop=argc==6?std::stoi(argv[5]):argc==4?std::stoi(argv[3]):0;
    auto root=std::make_shared<PrivateDirectory>(argv[1]);ComponentStore store(root,[stop](ComponentStore::Checkpoint checkpoint){if(stop==static_cast<int>(checkpoint)+1)_exit(73);});
    if(command=="prepare" && (argc==5 || argc==6))store.PrepareLocalPair({argv[3],argv[4]});
    else if(command=="prepare-source" && (argc==5 || argc==6))store.PrepareArchiveBytes({ReadHelperArchive(argv[3]),ReadHelperArchive(argv[4])},"{\"synthetic\":\"public-source\"}\n");
    else if(command=="apply" && (argc==3 || argc==4))store.ApplyPendingBeforeBrowserStart();
    else if(command=="restore" && (argc==3 || argc==4))store.PreparePreviousPair();
    else if(command=="previous" && argc==3){const auto versions=store.PreviousVersions();std::cout<<(versions?(*versions)[0]+" "+(*versions)[1]:"NONE")<<std::endl;return 0;}
    else if(command=="inspect" && argc==3){}
    else if(command=="hold" && argc==3){std::cout<<"READY"<<std::endl;char value;std::cin.get(value);return 0;}
    else return 2;
    HelperAssets assets;const auto paths=store.CurrentPaths(&assets);
    if(!paths[0].empty() && (!assets[0].count("src/views/sidePanel/main.html") || !assets[1].count("src/panel/index.html")))return 1;std::cout<<(paths[0].empty()?"EMPTY":"CURRENT")<<' '<<(store.pending()?"PENDING":"SETTLED")<<std::endl;return 0;
  }catch(...){std::cout<<"REJECTED"<<std::endl;return 1;}
}
