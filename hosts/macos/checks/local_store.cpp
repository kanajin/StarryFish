#include "local_store.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
using namespace starryfish::mac;
namespace fs = std::filesystem;
void Check(bool value) { if (!value) { std::cerr << "local-store check failed\n"; std::abort(); } }
template <class F> void Rejected(F action) {
  bool rejected = false; try { action(); } catch (const StorageFailure&) { rejected = true; } Check(rejected);
}
struct Temporary {
  fs::path root;
  Temporary() { char name[] = "/private/tmp/starryfish-store-XXXXXX"; auto value = mkdtemp(name); Check(value); root = value; }
  ~Temporary() { fs::remove_all(root); } // Only this test's fresh generated root, never a user path.
};
int main() {
  Temporary temp;
  {
    ProfileStore identities(PrivateDirectory::CreateUnder(temp.root,"identity-data")->path());
    auto profile=identities.OpenProfile(identities.selected());
    EnsureBundledExtensionIdentity(*profile);
    const auto record=profile->Read("extensions.identity"); Check(record && record->rfind("SF-MAC-BUNDLED-EXTENSIONS-1\n",0)==0 && !profile->Read("extensions.identity.pending"));
    PrivateDirectory browser(profile->path()/"Browser"); browser.CreateFile("synthetic","retained");
    EnsureBundledExtensionIdentity(*profile); Check(profile->Read("extensions.identity")==record && browser.Read("synthetic")=="retained");
    auto legacy=identities.OpenProfile(identities.Create("Legacy")); PrivateDirectory legacy_browser(legacy->path()/"Browser"); legacy_browser.CreateFile("synthetic","legacy retained");
    const auto names=legacy->Entries(); Rejected([&]{EnsureBundledExtensionIdentity(*legacy);});
    Check(legacy->Entries()==names && legacy_browser.Read("synthetic")=="legacy retained" && !legacy->Read("extensions.identity"));
    auto interrupted=identities.OpenProfile(identities.Create("Interrupted")); interrupted->CreateFile("extensions.identity.pending",*record);
    Rejected([&]{EnsureBundledExtensionIdentity(*interrupted);}); Check(interrupted->Read("extensions.identity.pending")==record && !interrupted->Read("extensions.identity"));
    auto mismatched=identities.OpenProfile(identities.Create("Mismatched")); mismatched->CreateFile("extensions.identity","unknown namespace\n");
    Rejected([&]{EnsureBundledExtensionIdentity(*mismatched);}); Check(mismatched->Read("extensions.identity")=="unknown namespace\n");
  }
  auto standard = temp.root / "standard"; fs::create_directory(standard); chmod(standard.c_str(), 0755);
  auto owned = PrivateDirectory::CreateUnder(standard, "StarryFish"); Check(owned->Empty());
  fs::create_directory_symlink(owned->path(), standard / "linked");
  Rejected([&] { PrivateDirectory::CreateUnder(standard, "linked"); });
  chmod(standard.c_str(), 0777); Rejected([&] { PrivateDirectory::CreateUnder(standard, "another"); });
  auto root = temp.root / "data"; fs::create_directory(root); chmod(root.c_str(), 0700);
  std::string first, second;
  {
    ProfileStore store(root); first = store.selected();
    Rejected([&] { ProfileStore::OpenExistingReadOnly(root); });
    second = store.Create("合成资料 B");
    Rejected([&] { ProfileStore other(root); });
    Rejected([&] { store.Create("合成资料 B"); });
    Rejected([&] { store.Create("bad\nname"); });
    Rejected([&] { store.Create(std::string(1, '\xff')); });
    auto held = store.OpenProfile(second);
    held->CreateFile("synthetic.state", "keep-this-fake-data");
    store.Rename(second, "改名 B"); store.Activate(second);
    Rejected([&] { store.Retire(second); });
    store.Retire(first); Rejected([&] { store.Activate(first); });
    store.Restore(first); store.Activate(first);
    Check(held->Read("synthetic.state") == "keep-this-fake-data");
    store.Retire(second);
  }
  {
    const auto before = PrivateDirectory(root).Read("profiles.state");
    auto readonly = ProfileStore::OpenExistingReadOnly(root); readonly->CheckReadOnly();
    Check(readonly->selected() == first && readonly->profiles().size() == 2);
    Rejected([&] { ProfileStore other(root); });
    Rejected([&] { readonly->Create("blocked"); });
    Rejected([&] { readonly->Rename(first, "blocked"); });
    Rejected([&] { readonly->Activate(second); });
    Rejected([&] { readonly->Retire(second); });
    Rejected([&] { readonly->Restore(second); });
    Rejected([&] { readonly->CheckCleanup(PrivateDirectory(root)); });
    readonly->CheckReadOnly(); Check(PrivateDirectory(root).Read("profiles.state") == before);
  }
  for (int kind = 0; kind < 4; ++kind) {
    auto path = PrivateDirectory::CreateUnder(temp.root, "missing-" + std::to_string(kind));
    if (kind) { ProfileStore created(path->path()); }
    const std::string missing = kind == 1 ? "catalogue.lock" : kind == 2 ? "profiles.state" : "Profiles";
    if (kind) fs::rename(path->path() / missing, temp.root / ("held-" + std::to_string(kind)));
    const auto names = path->Entries(); Rejected([&] { ProfileStore::OpenExistingReadOnly(path->path()); });
    Check(path->Entries() == names && (!kind ? path->Empty() : !fs::exists(path->path() / missing)));
  }
  {
    ProfileStore store(root);
    Check(store.selected() == first && store.profiles().size() == 2 && store.profiles()[1].name == "改名 B");
    Check(store.OpenProfile(second)->Read("synthetic.state") == "keep-this-fake-data");
    auto browser = root / "Profiles" / second / "Browser";
    fs::rename(browser, browser.string() + "-held"); fs::create_directory_symlink(temp.root, browser);
    Rejected([&] { store.OpenProfile(second); });
    fs::remove(browser); fs::rename(browser.string() + "-held", browser);
  }
  auto dir = std::make_shared<PrivateDirectory>(root);
  Rejected([&] { dir->Entries(1); });
  AtomicState state(dir, "settings"); state.Save("one"); state.Save("two");
  Check(dir->Read("settings") == "two");
  { std::ofstream out(root / "settings"); out << "unexpected-content"; }
  Rejected([&] { state.Save("three"); }); Check(dir->Read("settings") == "unexpected-content");
  fs::create_hard_link(root / "settings", root / "hardlink");
  Rejected([&] { dir->Read("settings"); }); fs::remove(root / "hardlink");
  fs::create_symlink(root / "settings", root / "link");
  Rejected([&] { dir->Read("link"); }); Rejected([&] { dir->CreateFile("link", "overwrite"); });
  Rejected([&] { dir->Read("../settings"); });
  chmod((root / "settings").c_str(), 0644); Rejected([&] { dir->Read("settings"); });
  auto moved = temp.root / "moved"; fs::rename(root, moved);
  fs::create_directory(root); chmod(root.c_str(), 0700);
  Rejected([&] { dir->Verify(); }); Rejected([&] { state.Save("four"); });
  Check(fs::is_empty(root));
  { std::ofstream out(root / "unrelated"); out << "unrelated"; }
  Rejected([&] { ProfileStore invalid(root); }); Check(fs::exists(root / "unrelated"));
  fs::create_directory_symlink(moved, temp.root / "linked");
  Rejected([&] { PrivateDirectory invalid(temp.root / "linked"); });
  chmod(root.c_str(), 0755); Rejected([&] { PrivateDirectory invalid(root); });
  std::cout << "PASS local store: private roots, links, replacement, atomic state, exclusive catalogue, profile lifecycle\n";
}
