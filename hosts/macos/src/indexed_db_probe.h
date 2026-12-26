#pragma once
#include "include/cef_app.h"
#include "local_store.h"
// Synthetic capability experiment only. No normal profile or backup adapter.
std::string PrepareIndexedDbFixture(const starryfish::mac::PrivateDirectory& root,
    const std::string& port,const std::string& phase);
CefRefPtr<CefApp> MakeIndexedDbProbe(const std::string& extension,const std::string& id,int expected_starts,
    std::shared_ptr<starryfish::mac::PrivateDirectory> root,const std::string& phase);
void CloseIndexedDbProbe();
int IndexedDbProbeExitCode();
