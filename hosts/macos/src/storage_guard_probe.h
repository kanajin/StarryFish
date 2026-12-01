#pragma once
#include "include/cef_app.h"
#include "local_store.h"

// Synthetic capability experiment only; never accepts a normal profile.
void PrepareStorageGuardFixture(const starryfish::mac::PrivateDirectory& root, const std::string& port, bool resume);
CefRefPtr<CefApp> MakeStorageGuardProbe(const std::string& extension, const std::string& id, bool guarded);
void CloseStorageGuardProbe();
int StorageGuardExitCode();
