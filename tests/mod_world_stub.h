#pragma once
#include "mods/ModHost.h"

/**
 * A ModGameAccess that answers "nothing" to everything.
 *
 * ModGameAccess is deliberately all-pure-virtual: forgetting to implement a new
 * method in the game's real GameModAccess must be a BUILD ERROR, not a call
 * that silently returns 0 and looks like an empty world. The cost is that every
 * test fixture has to stub all 114 methods whether it exercises them or not, and
 * Gearbox 1.1 alone added ninety of them.
 *
 * So the neutral defaults live here, once, in the test tree only. A fixture
 * derives from this and overrides the handful it actually cares about. When the
 * interface grows, this is the single file the tests have to follow it to --
 * and the game's own implementation still has to implement the new method for
 * real, because this class is not in its inheritance chain.
 *
 * Neutral means 0, 0.0, false or "" for a value, and 0xFFFFFFFF for the id
 * lookups, which is what the host treats as "no such thing" throughout the ABI.
 */
struct StubWorld : ModGameAccess {
    uint32_t turnNumber() override { return 0; }
    uint32_t countryCount() override { return 0; }
    uint32_t countryAt(uint32_t) override { return 0xFFFFFFFFu; }
    bool countryExists(uint32_t) override { return false; }
    std::string countryName(uint32_t) override { return {}; }
    double countryTreasury(uint32_t) override { return 0.0; }
    uint32_t countryProvinceCount(uint32_t) override { return 0; }
    long long provincePopulation(uint32_t) override { return 0; }
    uint32_t provinceOwner(uint32_t) override { return 0xFFFFFFFFu; }
    // -1 is the ABI's "no monument here", the same way 0xFFFFFFFF is its "no
    // such thing" for an id.
    int32_t  provinceMonument(uint32_t) override { return -1; }
    int32_t  provinceMonumentLevel(uint32_t) override { return 0; }
    bool     provinceMonumentActive(uint32_t) override { return false; }
    uint32_t mapWidth() override { return 0; }
    uint32_t mapHeight() override { return 0; }
    uint32_t provinceCount() override { return 0; }
    uint32_t provinceAt(uint32_t) override { return 0xFFFFFFFFu; }
    bool provinceExists(uint32_t) override { return false; }
    std::string provinceName(uint32_t) override { return {}; }
    double provinceCenterX(uint32_t) override { return 0.0; }
    double provinceCenterY(uint32_t) override { return 0.0; }
    bool provinceIsLand(uint32_t) override { return false; }
    uint32_t provinceNeighborCount(uint32_t) override { return 0; }
    uint32_t provinceNeighborAt(uint32_t, uint32_t) override { return 0xFFFFFFFFu; }
    bool atWar(uint32_t, uint32_t) override { return false; }
    bool allied(uint32_t, uint32_t) override { return false; }
    bool nonAggression(uint32_t, uint32_t) override { return false; }
    bool guaranteed(uint32_t, uint32_t) override { return false; }
    bool proposeWar(uint32_t, uint32_t) override { return false; }
    bool setCountryTreasury(uint32_t, double) override { return false; }
    bool addCountryTreasury(uint32_t, double) override { return false; }
    bool setProvinceOwner(uint32_t, uint32_t) override { return false; }
    bool setProvincePopulation(uint32_t, long long) override { return false; }
    uint32_t shipCount() override { return 0; }
    uint32_t shipAt(uint32_t) override { return 0xFFFFFFFFu; }
    bool shipExists(uint32_t) override { return false; }
    uint32_t shipOwner(uint32_t) override { return 0xFFFFFFFFu; }
    std::string shipType(uint32_t) override { return {}; }
    double shipLon(uint32_t) override { return 0.0; }
    double shipLat(uint32_t) override { return 0.0; }
    int32_t shipHealth(uint32_t) override { return 0; }
    int32_t shipCrew(uint32_t) override { return 0; }
    double shipRange(uint32_t) override { return 0.0; }
    uint32_t armyStackCount(uint32_t) override { return 0; }
    uint32_t armyStackOwner(uint32_t, uint32_t) override { return 0xFFFFFFFFu; }
    long long armyStackSize(uint32_t, uint32_t) override { return 0; }
    long long countryArmy(uint32_t) override { return 0; }
    int32_t provinceFortification(uint32_t) override { return 0; }
    int32_t provincePortLevel(uint32_t) override { return 0; }
    bool orderArmyMove(uint32_t, uint32_t, uint32_t) override { return false; }
    bool orderShipMove(uint32_t, double, double) override { return false; }
    bool orderShipEngage(uint32_t, uint32_t) override { return false; }
    bool orderShipBombard(uint32_t, uint32_t, const std::string&) override { return false; }
    uint32_t researchNodeCount() override { return 0; }
    std::string researchNodeId(uint32_t) override { return {}; }
    std::string researchNodeName(uint32_t) override { return {}; }
    std::string researchNodeCategory(uint32_t) override { return {}; }
    int32_t researchNodeCost(uint32_t) override { return 0; }
    bool countryHasResearched(uint32_t, const std::string&) override { return false; }
    double countryResearchFunding(uint32_t) override { return 0.0; }
    bool setCountryResearchFunding(uint32_t, double) override { return false; }
    double countryCompassEcon(uint32_t) override { return 0.0; }
    double countryCompassSocial(uint32_t) override { return 0.0; }
    double provinceUnrest(uint32_t) override { return 0.0; }
    uint32_t policyCount() override { return 0; }
    std::string policyId(uint32_t) override { return {}; }
    std::string policyName(uint32_t) override { return {}; }
    bool countryHasPolicy(uint32_t, const std::string&) override { return false; }
    bool setCountryPolicy(uint32_t, const std::string&, bool) override { return false; }
    uint32_t provinceMinorityCount(uint32_t) override { return 0; }
    std::string provinceMinorityName(uint32_t, uint32_t) override { return {}; }
    double provinceMinorityShare(uint32_t, uint32_t) override { return 0.0; }

    // ABI 1.3: who governs. A stub world has no party rules on, so these
    // answer exactly what the real host answers in that case -- 0, empty, and
    // -1 for "nobody governs". Stated rather than defaulted in the interface,
    // because every other accessor here is pure virtual for the same reason:
    // a host that has not thought about a question should not silently be
    // given an answer to it.
    uint32_t countryPartyCount(uint32_t) override { return 0; }
    std::string countryPartyName(uint32_t, uint32_t) override { return {}; }
    std::string countryPartyShortName(uint32_t, uint32_t) override { return {}; }
    double countryPartySupport(uint32_t, uint32_t) override { return 0.0; }
    double countryPartyCompassEcon(uint32_t, uint32_t) override { return 0.0; }
    double countryPartyCompassSocial(uint32_t, uint32_t) override { return 0.0; }
    int32_t countryPartyIsHistorical(uint32_t, uint32_t) override { return 0; }
    int32_t countryRulingParty(uint32_t) override { return -1; }
    double countryIncomeGross(uint32_t) override { return 0.0; }
    double countryIncomeNet(uint32_t) override { return 0.0; }
    double countryArmyUpkeep(uint32_t) override { return 0.0; }
    double countryNavyUpkeep(uint32_t) override { return 0.0; }
    bool countryIsBankrupt(uint32_t) override { return false; }
    int32_t provinceIndustryLevel(uint32_t) override { return 0; }
    std::string provinceIndustrySpecialization(uint32_t) override { return {}; }
    double provinceResource(uint32_t, const std::string&) override { return 0.0; }
    bool setProvinceIndustryLevel(uint32_t, int32_t) override { return false; }
    bool provinceIsCoastal(uint32_t) override { return false; }
    bool seaRouteExists(double, double, double, double) override { return false; }
    bool pointIsLand(double, double) override { return false; }
    bool editorActive() override { return false; }
    uint32_t editorProvinceCount() override { return 0; }
    uint32_t editorProvinceAt(uint32_t) override { return 0xFFFFFFFFu; }
    long long editorProvincePopulation(uint32_t) override { return 0; }
    int32_t editorProvinceIndustryLevel(uint32_t) override { return 0; }
    int32_t editorProvinceFortification(uint32_t) override { return 0; }
    int32_t editorProvincePortLevel(uint32_t) override { return 0; }
    double editorProvinceResource(uint32_t, const std::string&) override { return 0.0; }
    double editorProvinceCompassEcon(uint32_t) override { return 0.0; }
    double editorProvinceCompassSocial(uint32_t) override { return 0.0; }
    bool editorSetProvincePopulation(uint32_t, long long) override { return false; }
    bool editorSetProvinceIndustryLevel(uint32_t, int32_t) override { return false; }
    bool editorSetProvinceFortification(uint32_t, int32_t) override { return false; }
    bool editorSetProvincePortLevel(uint32_t, int32_t) override { return false; }
    bool editorSetProvinceResource(uint32_t, const std::string&, double) override { return false; }
    bool editorSetProvinceCompass(uint32_t, double, double) override { return false; }
    std::string editorMapName() override { return {}; }
    bool editorSetMapName(const std::string&) override { return false; }
    bool editorSetAuthor(const std::string&) override { return false; }
    bool editorSetLicense(const std::string&) override { return false; }
    uint32_t netPeerAt(uint32_t) override { return 0xFFFFFFFFu; }
    std::string netPeerName(uint32_t) override { return {}; }
    uint32_t netMaxMessageBytes() override { return 0; }
    uint32_t neuralModuleCount() override { return 0; }
    std::string neuralModuleName(uint32_t) override { return {}; }
    uint32_t neuralActionCount(uint32_t) override { return 0; }
    std::string neuralActionName(uint32_t, uint32_t) override { return {}; }
    bool neuralCountryIsAI(uint32_t) override { return false; }
    long long neuralUpdateCount() override { return 0; }
    bool neuralModelLoaded() override { return false; }
    uint32_t neuralFeatureCount() override { return 0; }
    uint32_t neuralFeatures(uint32_t, float*, uint32_t) override { return 0; }
    uint32_t neuralRewardCount() override { return 0; }
    double neuralRewardMean(uint32_t) override { return 0.0; }

    // Fog of war. The stub world has none, which is the case every read
    // reports "visible" for and every write refuses -- so a capability
    // fixture calling these gets the same answers a fogless game gives.
    bool fogEnabled() override { return false; }
    bool fogCountrySees(uint32_t) override { return false; }
    bool fogProvinceVisible(uint32_t, uint32_t) override { return true; }
    int32_t fogProvinceSeenTurn(uint32_t, uint32_t) override { return -1; }
    uint32_t fogKnownOwner(uint32_t, uint32_t pid) override { return provinceOwner(pid); }
    bool fogPointVisible(uint32_t, double, double) override { return true; }
    bool fogShipVisible(uint32_t, uint32_t) override { return true; }
    long long fogIntelGarrison(uint32_t, uint32_t) override { return 0; }
    long long fogIntelPopulation(uint32_t, uint32_t) override { return 0; }
    int32_t fogIntelIndustry(uint32_t, uint32_t) override { return 0; }
    int32_t fogIntelFort(uint32_t, uint32_t) override { return 0; }
    int32_t fogIntelPort(uint32_t, uint32_t) override { return 0; }
    int32_t fogGrantCount(uint32_t) override { return 0; }
    bool fogAddSight(uint32_t, double, double, double) override { return false; }
    bool fogRevealProvince(uint32_t, uint32_t) override { return false; }
    int32_t fogClearGrants(uint32_t) override { return 0; }

    // ── ABI 1.2 ──
    // Answering "nothing" rather than pretending: these exist so the stub is
    // concrete, and the tests that care about districts, publication or the
    // army by kind use the real Game.
    uint32_t countryDistrictCount(uint32_t) override { return 0; }
    std::string countryDistrictName(uint32_t, uint32_t) override { return {}; }
    int32_t countryDistrictShare(uint32_t, uint32_t) override { return 0; }
    uint32_t countryDistrictProvinceCount(uint32_t, uint32_t) override { return 0; }
    uint32_t countryDistrictProvince(uint32_t, uint32_t, uint32_t) override { return 0xFFFFFFFFu; }
    uint32_t countryDistrictLawCount(uint32_t, uint32_t) override { return 0; }
    std::string countryDistrictLaw(uint32_t, uint32_t, uint32_t) override { return {}; }
    uint32_t districtLawCount() override { return 0; }
    std::string districtLawId(uint32_t) override { return {}; }
    std::string districtLawName(uint32_t) override { return {}; }
    bool countryDiscloses(uint32_t, uint32_t) override { return false; }
    bool setCountryDistrictShare(uint32_t, uint32_t, int32_t) override { return false; }
    bool setCountryDistrictLaw(uint32_t, uint32_t, const std::string&, bool) override { return false; }
    bool setCountryDisclosure(uint32_t, uint32_t, bool) override { return false; }
    double countryExpenses(uint32_t) override { return 0.0; }
    double countryNationalValue(uint32_t) override { return 0.0; }
    int64_t countryPopulation(uint32_t) override { return 0; }
    uint32_t troopTypeCount() override { return 0; }
    std::string troopTypeId(uint32_t) override { return {}; }
    int64_t countryArmyOfType(uint32_t, const std::string&) override { return 0; }
    int64_t provinceTroopsOfType(uint32_t, uint32_t, const std::string&) override { return 0; }
    std::string aiVersion() override { return {}; }
    int32_t aiArch() override { return 0; }
    int32_t countryStance(uint32_t) override { return -1; }
    std::string stanceName(uint32_t) override { return {}; }
    uint32_t stanceCount() override { return 0; }
    uint32_t countryResearchGroups(uint32_t) override { return 1; }
    bool setCountryResearchGroups(uint32_t, int32_t) override { return false; }

    // ABI 1.4. The ABI's neutral answers: 0 for a quantity, -1 for "no good
    // assigned", false for every write -- an empty world refuses them all.
    bool canBuildMonument(uint32_t, uint32_t, int32_t) override { return false; }
    int32_t countryMonumentSlotsUsed(uint32_t) override { return 0; }
    double countryMonumentUpkeep(uint32_t) override { return 0.0; }
    double countryMonumentNextSlotCost(uint32_t) override { return 0.0; }
    bool buildMonument(uint32_t, uint32_t, int32_t) override { return false; }
    bool upgradeMonument(uint32_t, uint32_t) override { return false; }
    bool dismantleMonument(uint32_t, uint32_t) override { return false; }
    bool setMonumentActive(uint32_t, uint32_t, bool) override { return false; }
    bool moveMonument(uint32_t, uint32_t, uint32_t) override { return false; }
    double countrySectorTax(uint32_t, const std::string&) override { return 0.0; }
    double countrySectorTaxTarget(uint32_t, const std::string&) override { return 0.0; }
    double countrySectorTaxRoom(uint32_t) override { return 0.0; }
    double countrySectorSubsidyRoom(uint32_t) override { return 0.0; }
    bool setCountrySectorTax(uint32_t, const std::string&, double) override { return false; }
    bool goodsEconomyOn() override { return false; }
    double countryGoodStock(uint32_t, int32_t) override { return 0.0; }
    double countryRawStock(uint32_t, int32_t) override { return 0.0; }
    double countryGoodDemand(uint32_t, int32_t) override { return 0.0; }
    double countryGoodShortfall(uint32_t, int32_t) override { return 0.0; }
    double countryLivingStandards(uint32_t) override { return 0.0; }
    int32_t provinceOutput(uint32_t) override { return -1; }
    bool provinceOutputDirected(uint32_t) override { return false; }
    int32_t countryDirectableFactories(uint32_t) override { return 0; }
    int32_t countryDirectedFactories(uint32_t) override { return 0; }
    int32_t countryAutoSellPct(uint32_t) override { return 0; }
    bool setProvinceOutput(uint32_t, uint32_t, int32_t) override { return false; }
    bool countryNationalised(uint32_t, const std::string&) override { return false; }
    int32_t countryNationalisationCap(uint32_t) override { return 0; }
    bool setCountryNationalised(uint32_t, const std::string&, bool) override { return false; }
    int64_t provinceCombatWidth(uint32_t) override { return 0; }
    uint32_t provinceBattleAttacker(uint32_t) override { return 0; }
    bool proposeTreaty(uint32_t, uint32_t, const std::string&) override { return false; }
    bool proposeDeal(uint32_t, uint32_t, bool, const std::string&) override { return false; }
    bool countryClaimsProvince(uint32_t, uint32_t) override { return false; }
    bool setCountryClaim(uint32_t, uint32_t, bool) override { return false; }
    bool orderWithdraw(uint32_t, uint32_t) override { return false; }
    int32_t countryMilitaryBudget(uint32_t, int32_t) override { return 0; }
    double countryMilitaryBill(uint32_t, int32_t) override { return 0.0; }
    bool setCountryMilitaryBudget(uint32_t, int32_t, int32_t) override { return false; }
    int32_t shipWear(uint32_t) override { return 0; }
    int32_t provinceAirStructure(uint32_t) override { return 0; }
    int32_t provinceAirLevel(uint32_t) override { return 0; }
    int32_t provinceAirDamage(uint32_t) override { return 0; }
    int32_t provinceAircraft(uint32_t) override { return 0; }
    int64_t countryAircraft(uint32_t) override { return 0; }
    bool buildAirStructure(uint32_t, uint32_t, int32_t) override { return false; }
    uint32_t orderAircraft(uint32_t, int32_t, uint32_t, int32_t) override { return 0; }
    uint32_t orderAirMission(uint32_t, int32_t, uint32_t, uint32_t) override { return 0; }
    bool orderRecruit(uint32_t, uint32_t, const std::string&, int32_t) override { return false; }
    int32_t countryTerritoryLost(uint32_t) override { return 0; }
    double troopTypeStat(const std::string&, int32_t) override { return 0.0; }
    bool countryTroopTypeUnlocked(uint32_t, const std::string&) override { return false; }
    bool orderArmyMoveKind(uint32_t, uint32_t, uint32_t, const std::string&) override { return false; }
    int64_t forecastAssault(uint32_t, uint32_t, uint32_t, uint32_t, int32_t w) override { return w == 0 ? -1 : 0; }
    int32_t battleCount() override { return 0; }
    int64_t battleField(uint32_t, int32_t) override { return 0; }
};
