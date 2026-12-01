#pragma once
#include "../src/profile_stage.h"
#include "../src/staged_profile_path.h"
#include <stdexcept>

namespace gbrowser::checks {
template<class Require, class Create>
void ProfileStageContract(Require require, Create create) {
  const auto rejects = [&](auto operation) {
    bool rejected = false; try { operation(); } catch (const std::exception&) { rejected = true; }
    require(rejected);
  };
  require(StagedProfileRelative("State/File.BIN") == "state/file.bin");
  for (const auto* path : {"", "../x", "/x", "x//y", "x/./y", "x/../y", "x/", "x.", "a:b", "a\\b",
      "con", "LPT1.txt", "NAME.TXT", "name.txt/x", "a/b/c/d/e/f/g/h/i"})
    rejects([&] { (void)StagedProfileRelative(path); });
  rejects([&] { (void)StagedProfileRelative(std::string(65,'a')); });
  create([&](NewProfileStage& stage) {
    stage.Write("State/File.BIN", SensitiveBytes(BackupBytes{0,255,3}));
    stage.Write("empty", SensitiveBytes(BackupBytes{}));
    require(stage.Read("STATE/file.bin").bytes() == BackupBytes({0,255,3}) && stage.file_count() == 2);
  }, [&](const NewProfileStage& stage) {
    return stage.Read("state/file.bin").bytes() == BackupBytes({0,255,3}) && stage.Read("empty").bytes().empty();
  });
  const auto verified = [](const NewProfileStage&) { return true; };
  const auto empty = [](NewProfileStage&) {};
  rejects([&] { create(empty, [](const NewProfileStage&) { return false; }); });
  rejects([&] { create([](NewProfileStage&) { throw std::runtime_error("synthetic prepare failure"); }, verified); });
  rejects([&] { create(empty, [](const NewProfileStage&) -> bool { throw std::runtime_error("synthetic verify failure"); }); });
  for (const auto* path : {"../outside", "name.txt", "a//b"})
    rejects([&] { create([&](NewProfileStage& stage) {
      // Swallowing an operation failure must not restore publication eligibility.
      rejects([&] { stage.Write(path,SensitiveBytes(BackupBytes{1})); });
    }, verified); });
  rejects([&] { create([&](NewProfileStage& stage) {
    stage.Write("one",SensitiveBytes(BackupBytes{1}));
    rejects([&] { stage.Write("ONE",SensitiveBytes(BackupBytes{2})); });
  }, verified); });
  rejects([&] { create([&](NewProfileStage& stage) {
    rejects([&] { (void)stage.Read("unknown"); });
  }, verified); });
  rejects([&] { create(empty, [&](const NewProfileStage& stage) {
    rejects([&] { const_cast<NewProfileStage&>(stage).Write("late",SensitiveBytes(BackupBytes{1})); });
    return true;
  }); });
  create([](NewProfileStage& stage) {
    stage.Write("maximum",SensitiveBytes(BackupBytes(kBackupPayloadLimit,0xa7)));
  }, [&](const NewProfileStage& stage) {
    const auto data=stage.Read("maximum"); return data.bytes().size()==kBackupPayloadLimit && data.bytes().back()==0xa7;
  });
  rejects([&] { create([](NewProfileStage& stage) {
    stage.Write("maximum",SensitiveBytes(BackupBytes(kBackupPayloadLimit)));
    stage.Write("one-more",SensitiveBytes(BackupBytes{1}));
  }, verified); });
  size_t written=0;
  rejects([&] { create([&](NewProfileStage& stage) {
    for (size_t i=0;i<=512;++i) { stage.Write("entry-"+std::to_string(i),SensitiveBytes(BackupBytes{})); ++written; }
  }, verified); });
  require(written==512);
}
}
