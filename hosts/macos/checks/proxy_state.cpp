#include "proxy_state.h"
#include "../../../app/checks/proxy_contract.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>
using namespace starryfish::mac;
void Check(bool value) { if(!value) std::abort(); }
template<class F> void Rejected(F action) { bool failed=false;try{action();}catch(const std::exception&){failed=true;}Check(failed); }
int main() {
  gbrowser::checks::ProxyContract();
  char name[]="/private/tmp/starryfish-proxy-state-XXXXXX";const char* path=mkdtemp(name);Check(path);
  const auto dir=std::make_shared<PrivateDirectory>(path);
  Check(!PrepareProxySetup(dir,false)); Check(PrepareProxySetup(dir,true)); Check(PrepareProxySetup(dir,false));
  BeginProxySetup(dir); Check(!PrepareProxySetup(dir,true)); Rejected([&]{BeginProxySetup(dir);});
  { ProxyPreference state(dir);Check(!state.state().choice);state.BeginWrite(false);Check(state.state().uncertain); }
  { ProxyPreference state(dir);Check(state.state().uncertain);Rejected([&]{state.BeginWrite(false);});
    state.BeginWrite(true);state.Matched(gbrowser::ProxyAction::Custom,"direct"); }
  { ProxyPreference state(dir);Check(!state.state().uncertain && state.state().custom_name=="direct");
    {std::ofstream out(dir->path()/"proxy-choice.state");out<<"external change";}
    Rejected([&]{state.BeginWrite(true);});Check(dir->Read("proxy-choice.state")=="external change"); }
  Rejected([&]{ProxyPreference state(dir);});
  std::filesystem::remove_all(path); // Only this test's fresh mkdtemp root.
  std::cout<<"PASS shared proxy codec and private once-only setup/uncertain selection journal\n";
}
