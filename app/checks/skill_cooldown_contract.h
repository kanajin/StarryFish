#pragma once
#include "skill_cooldown_model.h"
namespace gbrowser::cooldown {
template<class Parser, class RequireCheck> void RunContract(Parser Parse, RequireCheck Require) {
    const auto start = Parse(R"({"ability":{"4":{"pos":3,"list":{"3":[{"ability-recast":"8","ability-character-num":"3"}],"1":[{"ability-recast":"7"}],"2":[{"ability-recast":10}]}},"3":{"pos":"2","list":{"1":[{"ability-recast":"6","recaset-default":"9999"}],"2":[{"ability-recast":0}],"3":[{"ability-recast":"0"}]}}}})");
    Require(start && start->cells[2] == std::array<int, 4>{6, 0, 0, kMissing} &&
        start->cells[3] == std::array<int, 4>{7, 10, 8, kMissing} && start->cells[0][0] == kUnknown,
        "CD initialization positional/string/number/missing decoding failed");
    const auto attack = Parse(R"({"status":{"ability":{"arbitrary":{"pos":2,"list":{"1":[{"ability-recast":4}]}}}}})");
    Require(attack && attack->cells[2][0] == 4, "CD attack nested snapshot failed");
    const auto reset = Parse(R"({"status":{"ability":{"2":{"pos":1,"list":{"1":[{"ability-recast":0}],"2":[{"ability-recast":"0"}],"3":[{"ability-recast":0}]}}}}})");
    Require(reset && reset->cells[1] == std::array<int, 4>{0, 0, 0, kMissing}, "CD reset was not authoritative");
    const auto invalid = Parse(R"({"ability":{"1":{"pos":0,"list":{"1":[{"ability-recast":-1}],"2":[{"ability-recast":1.5}],"3":[{"ability-recast":"6x"}],"4":[{"ability-recast":true}]}},"2":{"pos":1,"list":{"1":[{"ability-recast":0,"ability-character-num":3}]}}}})");
    Require(invalid && invalid->cells[0] == Snapshot{}.cells[0] && invalid->cells[1][0] == kUnknown,
        "CD invalid values or foreign character falsely became ready");
    Require(!Parse("opaque") && !Parse(R"({"player":{"recast":100},"summon":{"recast":5}})") &&
        !Parse(std::string(1024 * 1024 + 1, 'x')), "CD parser accepted unrelated or oversized data");
    const auto malformed = Parse(R"({"status":{"ability":[]}})");
    Require(malformed && malformed->cells == Snapshot{}.cells, "CD malformed snapshot retained stale data");
    const auto duplicate = Parse(R"({"ability":{"1":{"pos":0,"list":{"1":[{"ability-recast":6}]}},"2":{"pos":0,"list":{"1":[{"ability-recast":2}]}}}})");
    Require(duplicate && duplicate->cells[0] == Snapshot{}.cells[0], "CD duplicate position accepted");
    State main, secondary;
    const auto epoch = main.epoch();
    Require(main.Apply(epoch, 3, *attack) && !main.Apply(epoch, 2, *start) && main.snapshot().cells[2][0] == 4,
        "CD late callback rolled back state");
    Require(secondary.Apply(secondary.epoch(), 1, *start) && secondary.snapshot().cells[2][0] == 6,
        "CD view isolation failed");
    main.Reset();
    Require(!main.Apply(epoch, 4, *start) && main.snapshot().cells[2][0] == kUnknown,
        "CD old navigation resurrected after reset");
    Require(BattleResponse("https://game.granbluefantasy.jp/rest/multiraid/ability_result.json?x=1") &&
        BattleResponse("https://gbf.game.mbga.jp/rest/raid/summon_result.json") &&
        !BattleResponse("https://game.granbluefantasy.jp.evil.test/rest/raid/start.json") &&
        !BattleResponse("https://game.granbluefantasy.jp/assets/start.json") &&
        BattleRoute("https://game.granbluefantasy.jp/#raid_multi/123") == "raid_multi/123" &&
        BattleRoute("https://game.granbluefantasy.jp/#mypage").empty(), "CD URL scope failed");
}
}
