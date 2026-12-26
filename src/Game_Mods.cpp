// Mod menu, mod panel rendering, and the bridge from the game world to the
// GameState.Read capability.
//
// The menu is the only place a mod is ever loaded (docs/modding.md, "Lifecycle
// rules"), so everything that can start or stop a mod lives in this file.

#include "Game.h"
#include "Theme.h"   // chromeLedger (force-included in the client, not the server)
#include "map/RasterScale.h"
#include "TextInput.h"
#include "Audio.h"
#include "GameInternals.h"
#include "mods/ModManager.h"
#include "mods/ModUpdates.h"
#include "mods/ModHost.h"
#include "renderer/EffectPass.h"
#include "rlgl.h"
#include "net/Host.h"
#include "net/Session.h"
#include "net/Lobby.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <cctype>
#include <cmath>
#include "ai/AISystem.h"
#include "ai/AIVersion.h"
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include "util/OpenLink.h"

// ----------------------------------------------------- world access -------

namespace {

// Bridges the game's containers to the mod-facing getters. Deliberately narrow:
// a mod sees exactly these fields and nothing else about the world.
class GameModAccess : public ModGameAccess {
public:
    explicit GameModAccess(Game* g) : m_game(g) {}

    uint32_t turnNumber() override { return (uint32_t)m_game->modTurnNumber(); }
    uint32_t countryCount() override { return (uint32_t)m_game->modCountryIds().size(); }

    uint32_t countryAt(uint32_t index) override {
        const auto& ids = m_game->modCountryIds();
        if (index >= ids.size()) return 0xFFFFFFFFu;
        return (uint32_t)ids[index];
    }
    bool countryExists(uint32_t cid) override { return m_game->modCountryExists((int)cid); }
    std::string countryName(uint32_t cid) override { return m_game->modCountryName((int)cid); }
    double countryTreasury(uint32_t cid) override { return m_game->modCountryTreasury((int)cid); }
    uint32_t countryProvinceCount(uint32_t cid) override {
        return (uint32_t)m_game->modCountryProvinceCount((int)cid);
    }
    long long provincePopulation(uint32_t pid) override {
        return m_game->modProvincePopulation((int)pid);
    }
    uint32_t provinceOwner(uint32_t pid) override {
        int o = m_game->modProvinceOwner((int)pid);
        return o <= 0 ? 0xFFFFFFFFu : (uint32_t)o;
    }
    // Straight through to the one place that answers, like every other read
    // here: a mod, a map script, the panel and the AI must agree about what
    // stands in a province. See src/Game_Monuments.cpp.
    int32_t provinceMonument(uint32_t pid) override {
        return (int32_t)m_game->modProvinceMonument((int)pid);
    }
    int32_t provinceMonumentLevel(uint32_t pid) override {
        return (int32_t)m_game->modProvinceMonumentLevel((int)pid);
    }
    bool provinceMonumentActive(uint32_t pid) override {
        return m_game->modProvinceMonumentActive((int)pid);
    }

    // ── ABI 1.4 ── Each one line through to a Game::mod* that calls the rule.
    bool canBuildMonument(uint32_t c, uint32_t p, int32_t k) override { return m_game->modCanBuildMonument((int)c, (int)p, k); }
    int32_t countryMonumentSlotsUsed(uint32_t c) override { return m_game->modCountryMonumentSlotsUsed((int)c); }
    double countryMonumentUpkeep(uint32_t c) override { return m_game->modCountryMonumentUpkeep((int)c); }
    double countryMonumentNextSlotCost(uint32_t c) override { return m_game->modCountryMonumentNextSlotCost((int)c); }
    bool buildMonument(uint32_t c, uint32_t p, int32_t k) override { return m_game->modBuildMonument((int)c, (int)p, k); }
    bool upgradeMonument(uint32_t c, uint32_t p) override { return m_game->modUpgradeMonument((int)c, (int)p); }
    bool dismantleMonument(uint32_t c, uint32_t p) override { return m_game->modDismantleMonument((int)c, (int)p); }
    bool setMonumentActive(uint32_t c, uint32_t p, bool on) override { return m_game->modSetMonumentActive((int)c, (int)p, on); }
    bool moveMonument(uint32_t c, uint32_t f, uint32_t t) override { return m_game->modMoveMonument((int)c, (int)f, (int)t); }
    double countrySectorTax(uint32_t c, const std::string& r) override { return m_game->modCountrySectorTax((int)c, r); }
    double countrySectorTaxTarget(uint32_t c, const std::string& r) override { return m_game->modCountrySectorTaxTarget((int)c, r); }
    double countrySectorTaxRoom(uint32_t c) override { return m_game->modCountrySectorTaxRoom((int)c); }
    double countrySectorSubsidyRoom(uint32_t c) override { return m_game->modCountrySectorSubsidyRoom((int)c); }
    bool setCountrySectorTax(uint32_t c, const std::string& r, double pct) override { return m_game->modSetCountrySectorTax((int)c, r, pct); }
    bool goodsEconomyOn() override { return m_game->modGoodsEconomyOn(); }
    double countryGoodStock(uint32_t c, int32_t g) override { return m_game->modCountryGoodStock((int)c, g); }
    double countryRawStock(uint32_t c, int32_t r) override { return m_game->modCountryRawStock((int)c, r); }
    double countryGoodDemand(uint32_t c, int32_t g) override { return m_game->modCountryGoodDemand((int)c, g); }
    double countryGoodShortfall(uint32_t c, int32_t g) override { return m_game->modCountryGoodShortfall((int)c, g); }
    double countryLivingStandards(uint32_t c) override { return m_game->modCountryLivingStandards((int)c); }
    int32_t provinceOutput(uint32_t p) override { return m_game->modProvinceOutput((int)p); }
    bool provinceOutputDirected(uint32_t p) override { return m_game->modProvinceOutputDirected((int)p); }
    int32_t countryDirectableFactories(uint32_t c) override { return m_game->modCountryDirectableFactories((int)c); }
    int32_t countryDirectedFactories(uint32_t c) override { return m_game->modCountryDirectedFactories((int)c); }
    int32_t countryAutoSellPct(uint32_t c) override { return m_game->modCountryAutoSellPct((int)c); }
    bool setProvinceOutput(uint32_t c, uint32_t p, int32_t g) override { return m_game->modSetProvinceOutput((int)c, (int)p, g); }
    bool countryNationalised(uint32_t c, const std::string& r) override { return m_game->modCountryNationalised((int)c, r); }
    int32_t countryNationalisationCap(uint32_t c) override { return m_game->modCountryNationalisationCap((int)c); }
    bool setCountryNationalised(uint32_t c, const std::string& r, bool on) override { return m_game->modSetCountryNationalised((int)c, r, on); }
    int64_t provinceCombatWidth(uint32_t p) override { return m_game->modProvinceCombatWidth((int)p); }
    uint32_t provinceBattleAttacker(uint32_t p) override { return (uint32_t)m_game->modProvinceBattleAttacker((int)p); }
    bool proposeTreaty(uint32_t a, uint32_t b, const std::string& act) override { return m_game->modProposeTreaty((int)a, (int)b, act); }
    bool proposeDeal(uint32_t a, uint32_t b, bool trade, const std::string& j) override { return m_game->modProposeDeal((int)a, (int)b, trade, j); }
    bool countryClaimsProvince(uint32_t c, uint32_t p) override { return m_game->modCountryClaimsProvince((int)c, (int)p); }
    bool setCountryClaim(uint32_t c, uint32_t p, bool on) override { return m_game->modSetCountryClaim((int)c, (int)p, on); }
    bool orderWithdraw(uint32_t c, uint32_t p) override { return m_game->modOrderWithdraw((int)c, (int)p); }
    int32_t countryMilitaryBudget(uint32_t c, int32_t b) override { return m_game->modCountryMilitaryBudget((int)c, b); }
    double countryMilitaryBill(uint32_t c, int32_t b) override { return m_game->modCountryMilitaryBill((int)c, b); }
    bool setCountryMilitaryBudget(uint32_t c, int32_t b, int32_t pm) override { return m_game->modSetCountryMilitaryBudget((int)c, b, pm); }
    int32_t shipWear(uint32_t s) override { return m_game->modShipWear((int)s); }
    int32_t provinceAirStructure(uint32_t p) override { return m_game->modProvinceAirStructure((int)p); }
    int32_t provinceAirLevel(uint32_t p) override { return m_game->modProvinceAirLevel((int)p); }
    int32_t provinceAirDamage(uint32_t p) override { return m_game->modProvinceAirDamage((int)p); }
    int32_t provinceAircraft(uint32_t p) override { return m_game->modProvinceAircraft((int)p); }
    int64_t countryAircraft(uint32_t c) override { return m_game->modCountryAircraft((int)c); }
    bool buildAirStructure(uint32_t c, uint32_t p, int32_t k) override { return m_game->modBuildAirStructure((int)c, (int)p, k); }
    uint32_t orderAircraft(uint32_t c, int32_t r, uint32_t p, int32_t q) override { return (uint32_t)m_game->modOrderAircraft((int)c, r, (int)p, q); }
    uint32_t orderAirMission(uint32_t c, int32_t t, uint32_t b, uint32_t tg) override { return (uint32_t)m_game->modOrderAirMission((int)c, t, (int)b, (int)tg); }
    bool orderRecruit(uint32_t c, uint32_t p, const std::string& t, int32_t n) override { return m_game->modOrderRecruit((int)c, (int)p, t, n); }
    int32_t countryTerritoryLost(uint32_t c) override { return m_game->modCountryTerritoryLost((int)c); }
    double troopTypeStat(const std::string& t, int32_t s) override { return m_game->modTroopTypeStat(t, s); }
    bool countryTroopTypeUnlocked(uint32_t c, const std::string& t) override { return m_game->modCountryTroopTypeUnlocked((int)c, t); }
    bool orderArmyMoveKind(uint32_t f, uint32_t t, uint32_t pct, const std::string& k) override { return m_game->modOrderArmyMoveKind((int)f, (int)t, (int)std::min<uint32_t>(pct, 100), k); }
    int64_t forecastAssault(uint32_t c, uint32_t f, uint32_t t, uint32_t pct, int32_t w) override { return m_game->modForecastAssault((int)c, (int)f, (int)t, (int)std::min<uint32_t>(pct, 100), w); }
    int32_t battleCount() override { return m_game->modBattleCount(); }
    int64_t battleField(uint32_t i, int32_t f) override { return m_game->modBattleField((int)i, f); }

private:
    Game* m_game;
    uint32_t mapWidth() override  { return (uint32_t)m_game->modMapWidth(); }
    uint32_t mapHeight() override { return (uint32_t)m_game->modMapHeight(); }
    uint32_t provinceCount() override {
        return (uint32_t)m_game->modProvinceIds().size();
    }
    uint32_t provinceAt(uint32_t index) override {
        const auto& ids = m_game->modProvinceIds();
        return index < ids.size() ? (uint32_t)ids[index] : 0xFFFFFFFFu;
    }
    bool provinceExists(uint32_t pid) override {
        return m_game->modProvinceExists((int)pid);
    }
    std::string provinceName(uint32_t pid) override {
        return m_game->modProvinceName((int)pid);
    }
    double provinceCenterX(uint32_t pid) override {
        return m_game->modProvinceCenterX((int)pid);
    }
    double provinceCenterY(uint32_t pid) override {
        return m_game->modProvinceCenterY((int)pid);
    }
    bool provinceIsLand(uint32_t pid) override {
        return m_game->modProvinceIsLand((int)pid);
    }
    uint32_t provinceNeighborCount(uint32_t pid) override {
        return (uint32_t)m_game->modProvinceNeighborCount((int)pid);
    }
    uint32_t provinceNeighborAt(uint32_t pid, uint32_t index) override {
        int n = m_game->modProvinceNeighborAt((int)pid, (int)index);
        return n < 0 ? 0xFFFFFFFFu : (uint32_t)n;
    }
    bool atWar(uint32_t a, uint32_t b) override {
        return m_game->modAtWar((int)a, (int)b);
    }
    bool allied(uint32_t a, uint32_t b) override {
        return m_game->modAllied((int)a, (int)b);
    }
    bool nonAggression(uint32_t a, uint32_t b) override {
        return m_game->modNonAggression((int)a, (int)b);
    }
    bool guaranteed(uint32_t a, uint32_t b) override {
        return m_game->modGuaranteed((int)a, (int)b);
    }
    bool proposeWar(uint32_t a, uint32_t b) override {
        return m_game->modProposeWar((int)a, (int)b);
    }
    bool setCountryTreasury(uint32_t cid, double v) override {
        return m_game->modSetCountryTreasury((int)cid, v);
    }
    bool addCountryTreasury(uint32_t cid, double d) override {
        return m_game->modAddCountryTreasury((int)cid, d);
    }
    bool setProvinceOwner(uint32_t pid, uint32_t cid) override {
        return m_game->modSetProvinceOwner((int)pid, (int)cid);
    }
    bool setProvincePopulation(uint32_t pid, long long v) override {
        return m_game->modSetProvincePopulation((int)pid, v);
    }
    int morphProvince(uint32_t pid, const std::string& svg, uint32_t mode) override {
        return m_game->modMorphProvince((int)pid, svg, (int)mode);
    }
    int terrainEdit(const std::string& svg, uint32_t toLand) override {
        return m_game->modTerrainEdit(svg, toLand != 0);
    }
    // ── Gearbox 1.1 ──────────────────────────────────────────────────────────
    // Forwards, nothing more. Every bound, clamp and validity test lives either
    // in the Game accessor or, for the four order calls, in the turn resolver.
    uint32_t shipCount() override { return (uint32_t)m_game->modShipCount(); }
    uint32_t shipAt(uint32_t i) override {
        return i < (uint32_t)m_game->modShipCount() ? i : 0xFFFFFFFFu;
    }
    bool shipExists(uint32_t s) override { return m_game->modShipExists((int)s); }
    uint32_t shipOwner(uint32_t s) override { return (uint32_t)m_game->modShipOwner((int)s); }
    std::string shipType(uint32_t s) override { return m_game->modShipType((int)s); }
    double shipLon(uint32_t s) override { return m_game->modShipLon((int)s); }
    double shipLat(uint32_t s) override { return m_game->modShipLat((int)s); }
    int32_t shipHealth(uint32_t s) override { return m_game->modShipHealth((int)s); }
    int32_t shipCrew(uint32_t s) override { return m_game->modShipCrew((int)s); }
    double shipRange(uint32_t s) override { return m_game->modShipRange((int)s); }
    uint32_t armyStackCount(uint32_t p) override { return (uint32_t)m_game->modArmyStackCount((int)p); }
    uint32_t armyStackOwner(uint32_t p, uint32_t i) override { return (uint32_t)m_game->modArmyStackOwner((int)p, (int)i); }
    long long armyStackSize(uint32_t p, uint32_t i) override { return m_game->modArmyStackSize((int)p, (int)i); }
    long long countryArmy(uint32_t c) override { return m_game->modCountryArmy((int)c); }
    int32_t provinceFortification(uint32_t p) override { return m_game->modProvinceFortification((int)p); }
    int32_t provincePortLevel(uint32_t p) override { return m_game->modProvincePortLevel((int)p); }

    bool orderArmyMove(uint32_t f, uint32_t t, uint32_t pct) override {
        return m_game->modOrderArmyMove((int)f, (int)t, (int)pct);
    }
    bool orderShipMove(uint32_t s, double lon, double lat) override {
        return m_game->modOrderShipMove((int)s, lon, lat);
    }
    bool orderShipEngage(uint32_t s, uint32_t t) override {
        return m_game->modOrderShipEngage((int)s, (int)t);
    }
    bool orderShipBombard(uint32_t s, uint32_t p, const std::string& ammo) override {
        return m_game->modOrderShipBombard((int)s, (int)p, ammo);
    }

    uint32_t researchNodeCount() override { return (uint32_t)m_game->modResearchNodeCount(); }
    std::string researchNodeId(uint32_t i) override { return m_game->modResearchNodeId((int)i); }
    std::string researchNodeName(uint32_t i) override { return m_game->modResearchNodeName((int)i); }
    std::string researchNodeCategory(uint32_t i) override { return m_game->modResearchNodeCategory((int)i); }
    int32_t researchNodeCost(uint32_t i) override { return m_game->modResearchNodeCost((int)i); }
    bool countryHasResearched(uint32_t c, const std::string& n) override { return m_game->modCountryHasResearched((int)c, n); }
    double countryResearchFunding(uint32_t c) override { return m_game->modCountryResearchFunding((int)c); }
    bool setCountryResearchFunding(uint32_t c, double v) override { return m_game->modSetCountryResearchFunding((int)c, v); }

    double countryCompassEcon(uint32_t c) override { return m_game->modCountryCompassEcon((int)c); }
    double countryCompassSocial(uint32_t c) override { return m_game->modCountryCompassSocial((int)c); }
    double provinceUnrest(uint32_t p) override { return m_game->modProvinceUnrest((int)p); }
    uint32_t policyCount() override { return (uint32_t)m_game->modPolicyCount(); }
    std::string policyId(uint32_t i) override { return m_game->modPolicyId((int)i); }
    std::string policyName(uint32_t i) override { return m_game->modPolicyName((int)i); }
    bool countryHasPolicy(uint32_t c, const std::string& p) override { return m_game->modCountryHasPolicy((int)c, p); }
    bool setCountryPolicy(uint32_t c, const std::string& p, bool on) override { return m_game->modSetCountryPolicy((int)c, p, on); }
    uint32_t provinceMinorityCount(uint32_t p) override { return (uint32_t)m_game->modProvinceMinorityCount((int)p); }
    std::string provinceMinorityName(uint32_t p, uint32_t i) override { return m_game->modProvinceMinorityName((int)p, (int)i); }
    double provinceMinorityShare(uint32_t p, uint32_t i) override { return m_game->modProvinceMinorityShare((int)p, (int)i); }

    uint32_t countryPartyCount(uint32_t c) override { return (uint32_t)m_game->modCountryPartyCount((int)c); }
    std::string countryPartyName(uint32_t c, uint32_t i) override { return m_game->modCountryPartyName((int)c, (int)i); }
    std::string countryPartyShortName(uint32_t c, uint32_t i) override { return m_game->modCountryPartyShortName((int)c, (int)i); }
    double countryPartySupport(uint32_t c, uint32_t i) override { return m_game->modCountryPartySupport((int)c, (int)i); }
    double countryPartyCompassEcon(uint32_t c, uint32_t i) override { return m_game->modCountryPartyCompassEcon((int)c, (int)i); }
    double countryPartyCompassSocial(uint32_t c, uint32_t i) override { return m_game->modCountryPartyCompassSocial((int)c, (int)i); }
    int32_t countryPartyIsHistorical(uint32_t c, uint32_t i) override { return m_game->modCountryPartyIsHistorical((int)c, (int)i); }
    int32_t countryRulingParty(uint32_t c) override { return m_game->modCountryRulingParty((int)c); }

    double countryIncomeGross(uint32_t c) override { return m_game->modCountryIncomeGross((int)c); }
    double countryIncomeNet(uint32_t c) override { return m_game->modCountryIncomeNet((int)c); }
    double countryArmyUpkeep(uint32_t c) override { return m_game->modCountryArmyUpkeep((int)c); }
    double countryNavyUpkeep(uint32_t c) override { return m_game->modCountryNavyUpkeep((int)c); }
    bool countryIsBankrupt(uint32_t c) override { return m_game->modCountryIsBankrupt((int)c); }
    int32_t provinceIndustryLevel(uint32_t p) override { return m_game->modProvinceIndustryLevel((int)p); }
    std::string provinceIndustrySpecialization(uint32_t p) override { return m_game->modProvinceIndustrySpecialization((int)p); }
    double provinceResource(uint32_t p, const std::string& w) override { return m_game->modProvinceResource((int)p, w); }
    bool setProvinceIndustryLevel(uint32_t p, int32_t l) override { return m_game->modSetProvinceIndustryLevel((int)p, l); }

    // ── ABI 1.2 ──
    uint32_t countryDistrictCount(uint32_t c) override { return (uint32_t)m_game->modCountryDistrictCount((int)c); }
    std::string countryDistrictName(uint32_t c, uint32_t i) override { return m_game->modCountryDistrictName((int)c, (int)i); }
    int32_t countryDistrictShare(uint32_t c, uint32_t i) override { return m_game->modCountryDistrictShare((int)c, (int)i); }
    uint32_t countryDistrictProvinceCount(uint32_t c, uint32_t i) override { return (uint32_t)m_game->modCountryDistrictProvinceCount((int)c, (int)i); }
    uint32_t countryDistrictProvince(uint32_t c, uint32_t i, uint32_t n) override {
        const int pid = m_game->modCountryDistrictProvince((int)c, (int)i, (int)n);
        return pid < 0 ? 0xFFFFFFFFu : (uint32_t)pid;   // GEARBOX_INVALID
    }
    uint32_t countryDistrictLawCount(uint32_t c, uint32_t i) override { return (uint32_t)m_game->modCountryDistrictLawCount((int)c, (int)i); }
    std::string countryDistrictLaw(uint32_t c, uint32_t i, uint32_t n) override { return m_game->modCountryDistrictLaw((int)c, (int)i, (int)n); }
    uint32_t districtLawCount() override { return (uint32_t)m_game->modDistrictLawCount(); }
    std::string districtLawId(uint32_t i) override { return m_game->modDistrictLawId((int)i); }
    std::string districtLawName(uint32_t i) override { return m_game->modDistrictLawName((int)i); }
    bool countryDiscloses(uint32_t c, uint32_t f) override { return m_game->modCountryDiscloses((int)c, (int)f); }
    bool setCountryDistrictShare(uint32_t c, uint32_t i, int32_t pct) override { return m_game->modSetCountryDistrictShare((int)c, (int)i, pct); }
    bool setCountryDistrictLaw(uint32_t c, uint32_t i, const std::string& law, bool on) override { return m_game->modSetCountryDistrictLaw((int)c, (int)i, law, on); }
    bool setCountryDisclosure(uint32_t c, uint32_t f, bool on) override { return m_game->modSetCountryDisclosure((int)c, (int)f, on); }
    double countryExpenses(uint32_t c) override { return m_game->modCountryExpenses((int)c); }
    double countryNationalValue(uint32_t c) override { return m_game->modCountryNationalValue((int)c); }
    int64_t countryPopulation(uint32_t c) override { return m_game->modCountryPopulation((int)c); }
    uint32_t troopTypeCount() override { return (uint32_t)m_game->modTroopTypeCount(); }
    std::string troopTypeId(uint32_t i) override { return m_game->modTroopTypeId((int)i); }
    int64_t countryArmyOfType(uint32_t c, const std::string& t) override { return m_game->modCountryArmyOfType((int)c, t); }
    int64_t provinceTroopsOfType(uint32_t p, uint32_t c, const std::string& t) override { return m_game->modProvinceTroopsOfType((int)p, (int)c, t); }
    uint32_t countryResearchGroups(uint32_t c) override { return (uint32_t)m_game->modCountryResearchGroups((int)c); }
    bool setCountryResearchGroups(uint32_t c, int32_t g) override { return m_game->modSetCountryResearchGroups((int)c, g); }

    bool provinceIsCoastal(uint32_t p) override { return m_game->modProvinceIsCoastal((int)p); }
    bool seaRouteExists(double a, double b, double c, double d) override { return m_game->modSeaRouteExists(a, b, c, d); }
    bool pointIsLand(double lon, double lat) override { return m_game->modPointIsLand(lon, lat); }


    // ── mapeditor (ABI 1.1) ──
    bool editorActive() override { return m_game->modEditorActive(); }
    uint32_t editorProvinceCount() override { return (uint32_t)m_game->modEditorProvinceCount(); }
    uint32_t editorProvinceAt(uint32_t i) override {
        int p = m_game->modEditorProvinceAt((int)i);
        return p < 0 ? 0xFFFFFFFFu : (uint32_t)p;
    }
    long long editorProvincePopulation(uint32_t p) override { return m_game->modEditorProvincePopulation((int)p); }
    int32_t editorProvinceIndustryLevel(uint32_t p) override { return m_game->modEditorProvinceIndustryLevel((int)p); }
    int32_t editorProvinceFortification(uint32_t p) override { return m_game->modEditorProvinceFortification((int)p); }
    int32_t editorProvincePortLevel(uint32_t p) override { return m_game->modEditorProvincePortLevel((int)p); }
    double editorProvinceResource(uint32_t p, const std::string& w) override { return m_game->modEditorProvinceResource((int)p, w); }
    double editorProvinceCompassEcon(uint32_t p) override { return m_game->modEditorProvinceCompassEcon((int)p); }
    double editorProvinceCompassSocial(uint32_t p) override { return m_game->modEditorProvinceCompassSocial((int)p); }
    bool editorSetProvincePopulation(uint32_t p, long long v) override { return m_game->modEditorSetProvincePopulation((int)p, v); }
    bool editorSetProvinceIndustryLevel(uint32_t p, int32_t v) override { return m_game->modEditorSetProvinceIndustryLevel((int)p, v); }
    bool editorSetProvinceFortification(uint32_t p, int32_t v) override { return m_game->modEditorSetProvinceFortification((int)p, v); }
    bool editorSetProvincePortLevel(uint32_t p, int32_t v) override { return m_game->modEditorSetProvincePortLevel((int)p, v); }
    bool editorSetProvinceResource(uint32_t p, const std::string& w, double v) override { return m_game->modEditorSetProvinceResource((int)p, w, v); }
    bool editorSetProvinceCompass(uint32_t p, double e2, double so) override { return m_game->modEditorSetProvinceCompass((int)p, e2, so); }
    std::string editorMapName() override { return m_game->modEditorMapName(); }
    bool editorSetMapName(const std::string& n) override { return m_game->modEditorSetMapName(n); }
    bool editorSetAuthor(const std::string& a) override { return m_game->modEditorSetAuthor(a); }
    bool editorSetLicense(const std::string& l) override { return m_game->modEditorSetLicense(l); }

    // ── net (ABI 1.1) ──
    uint32_t netPeerAt(uint32_t i) override {
        int p = m_game->modNetPeerAt((int)i);
        return p < 0 ? 0xFFFFFFFFu : (uint32_t)p;
    }
    std::string netPeerName(uint32_t i) override { return m_game->modNetPeerName((int)i); }
    uint32_t netMaxMessageBytes() override { return (uint32_t)m_game->modNetMaxMessageBytes(); }

    // ── neural (ABI 1.1) ──
    uint32_t neuralModuleCount() override { return (uint32_t)m_game->modNeuralModuleCount(); }
    std::string neuralModuleName(uint32_t m) override { return m_game->modNeuralModuleName((int)m); }
    uint32_t neuralActionCount(uint32_t m) override { return (uint32_t)m_game->modNeuralActionCount((int)m); }
    std::string neuralActionName(uint32_t m, uint32_t a) override { return m_game->modNeuralActionName((int)m, (int)a); }
    bool neuralCountryIsAI(uint32_t c) override { return m_game->modNeuralCountryIsAI((int)c); }
    long long neuralUpdateCount() override { return m_game->modNeuralUpdateCount(); }
    bool neuralModelLoaded() override { return m_game->modNeuralModelLoaded(); }
    std::string aiVersion() override { return m_game->modAiVersion(); }
    int32_t aiArch() override { return (int32_t)m_game->modAiArch(); }
    int32_t countryStance(uint32_t c) override { return (int32_t)m_game->modCountryStance((int)c); }
    std::string stanceName(uint32_t i) override { return m_game->modStanceName((int)i); }
    uint32_t stanceCount() override { return (uint32_t)m_game->modStanceCount(); }

    uint32_t neuralFeatureCount() override {
        return (uint32_t)m_game->modNeuralFeatureCount();
    }
    uint32_t neuralFeatures(uint32_t cid, float* out, uint32_t cap) override {
        return (uint32_t)m_game->modNeuralFeatures((int)cid, out, (int)cap);
    }
    uint32_t neuralRewardCount() override {
        return (uint32_t)m_game->modNeuralRewardCount();
    }
    double neuralRewardMean(uint32_t i) override {
        return m_game->modNeuralRewardMean((int)i);
    }

    // --- fog of war ---
    bool fogEnabled() override { return m_game->modFogEnabled(); }
    bool fogCountrySees(uint32_t cid) override {
        return m_game->modFogCountrySees((int)cid);
    }
    bool fogProvinceVisible(uint32_t cid, uint32_t pid) override {
        return m_game->modFogProvinceVisible((int)cid, (int)pid);
    }
    int32_t fogProvinceSeenTurn(uint32_t cid, uint32_t pid) override {
        return m_game->modFogProvinceSeenTurn((int)cid, (int)pid);
    }
    uint32_t fogKnownOwner(uint32_t cid, uint32_t pid) override {
        int o = m_game->modFogKnownOwner((int)cid, (int)pid);
        return o <= 0 ? 0xFFFFFFFFu : (uint32_t)o;   // GEARBOX_INVALID, as elsewhere
    }
    bool fogPointVisible(uint32_t cid, double x, double y) override {
        return m_game->modFogPointVisible((int)cid, x, y);
    }
    bool fogShipVisible(uint32_t cid, uint32_t ship) override {
        return m_game->modFogShipVisible((int)cid, (int)ship);
    }
    long long fogIntelGarrison(uint32_t cid, uint32_t pid) override {
        return m_game->modFogIntelGarrison((int)cid, (int)pid);
    }
    long long fogIntelPopulation(uint32_t cid, uint32_t pid) override {
        return m_game->modFogIntelPopulation((int)cid, (int)pid);
    }
    int32_t fogIntelIndustry(uint32_t cid, uint32_t pid) override {
        return m_game->modFogIntelIndustry((int)cid, (int)pid);
    }
    int32_t fogIntelFort(uint32_t cid, uint32_t pid) override {
        return m_game->modFogIntelFort((int)cid, (int)pid);
    }
    int32_t fogIntelPort(uint32_t cid, uint32_t pid) override {
        return m_game->modFogIntelPort((int)cid, (int)pid);
    }
    int32_t fogGrantCount(uint32_t cid) override {
        return m_game->modFogGrantCount((int)cid);
    }
    bool fogAddSight(uint32_t cid, double x, double y, double r) override {
        return m_game->modFogAddSight((int)cid, x, y, r);
    }
    bool fogRevealProvince(uint32_t cid, uint32_t pid) override {
        return m_game->modFogRevealProvince((int)cid, (int)pid);
    }
    int32_t fogClearGrants(uint32_t cid) override {
        return m_game->modFogClearGrants((int)cid);
    }
};

GameModAccess* g_access = nullptr;

// macOS-only native picker, mirroring the one in Game_Browsers.cpp (which is
// static to that translation unit). Everywhere else, drag-and-drop is the path
// -- and on web it is the only one.
std::string pickOdmodFile() {
#ifdef __APPLE__
    std::string script =
        "osascript -e 'POSIX path of (choose file with prompt \"Select a .odmod file\" "
        "of type {\"odmod\"})' 2>/dev/null";
    FILE* pipe = popen(script.c_str(), "r");
    if (!pipe) return "";
    char buf[1024];
    std::string out;
    while (fgets(buf, sizeof buf, pipe)) out += buf;
    pclose(pipe);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
#else
    return "";
#endif
}

// A mod's own art, decoded once and kept.
//
// KEYED BY (mod id, asset name), NOT BY NAME. Two mods that both ship
// "bg.png" are two different pictures, and a shared cache would hand one mod
// the other's -- a way to read another mod's package that the assets module
// carefully does not give.
//
// Decoding happens HERE rather than in ModHost because the host does not link
// raylib. Bytes come out of the mod's package by the same readAsset the assets
// capability uses, so a mod still cannot name a file outside its own .odmod.
//
// A name that fails to decode is remembered as a null entry, so a mod drawing a
// broken image every frame costs one failed decode, not sixty a second.
std::map<std::pair<std::string, std::string>, Texture2D> g_modImages;

const Texture2D* modImage(const std::string& modId, const std::string& name) {
    auto key = std::make_pair(modId, name);
    auto it = g_modImages.find(key);
    if (it != g_modImages.end())
        return it->second.id > 0 ? &it->second : nullptr;

    Texture2D tex{};
    const ModPackage* pkg = nullptr;
    for (const auto& m : ModManager::get().mods())
        if (m.id == modId) { pkg = m.package.get(); break; }
    // Decompression-bomb guard. A few hundred PNG bytes can declare an enormous
    // frame, and stb_image would try to allocate width*height*4 for it before we
    // ever see a result -- an easy way for a mod to OOM the host through a
    // decoder that runs OUTSIDE the wasm sandbox. Read the IHDR and refuse the
    // image up front when its pixels would exceed the cap. Other formats fall
    // through to the size-bounded decode below; see SECURITY.md on why the mod
    // boundary is "wasm sandbox + host decoder", not the sandbox alone.
    auto pngPixelsOver = [](const std::vector<uint8_t>& b, uint64_t cap) -> bool {
        if (b.size() < 24) return false;
        static const unsigned char sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
        if (memcmp(b.data(), sig, 8) != 0 || memcmp(b.data() + 12, "IHDR", 4) != 0)
            return false;                       // not a PNG: let the decoder judge
        auto be = [&](size_t o) {
            return ((uint32_t)b[o] << 24) | ((uint32_t)b[o + 1] << 16) |
                   ((uint32_t)b[o + 2] << 8) | (uint32_t)b[o + 3];
        };
        const uint64_t w = be(16), h = be(20);
        return w == 0 || h == 0 || w * h > cap;
    };

    std::vector<uint8_t> bytes;
    if (pkg && pkg->readAsset(name, bytes) && !bytes.empty() &&
        bytes.size() < 32u * 1024 * 1024 && !pngPixelsOver(bytes, 4096ull * 4096ull)) {
        // The extension decides the decoder; raylib needs it and the name a mod
        // passed is the only hint available.
        std::string ext = ".png";
        size_t dot = name.rfind('.');
        if (dot != std::string::npos && name.size() - dot <= 5) ext = name.substr(dot);
        Image img = LoadImageFromMemory(ext.c_str(), bytes.data(), (int)bytes.size());
        if (img.data) {
            tex = LoadTextureFromImage(img);
            UnloadImage(img);
        }
    }
    g_modImages[key] = tex;                 // null too, so failures cost once
    return tex.id > 0 ? &g_modImages[key] : nullptr;
}

Color colorFromRGBA(uint32_t rgba) {
    return Color{(unsigned char)((rgba >> 24) & 0xFF), (unsigned char)((rgba >> 16) & 0xFF),
                 (unsigned char)((rgba >> 8) & 0xFF), (unsigned char)(rgba & 0xFF)};
}

}  // namespace

// -------------------------------------------------- world accessors -------

int Game::modTurnNumber() const { return m_turnNumber; }

const std::vector<int>& Game::modCountryIds() const {
    // Rebuilt when the turn changes; a mod walking every country would
    // otherwise pay for a full map rebuild on each call.
    if (m_modCountryIdsTurn != m_turnNumber || m_modCountryIds.empty()) {
        m_modCountryIds.clear();
        for (const auto& kv : m_countries.getAll()) {
            if (kv.first <= 0 || kv.first >= REBEL_CID_MIN) continue;
            m_modCountryIds.push_back(kv.first);
        }
        std::sort(m_modCountryIds.begin(), m_modCountryIds.end());
        m_modCountryIdsTurn = m_turnNumber;
        m_modProvCounts.clear();
    }
    return m_modCountryIds;
}

bool Game::modCountryExists(int cid) const {
    return m_countries.getCountry(cid) != nullptr;
}

std::string Game::modCountryName(int cid) const {
    const Country* c = m_countries.getCountry(cid);
    return c ? c->name : std::string();
}

double Game::modCountryTreasury(int cid) const {
    const Country* c = m_countries.getCountry(cid);
    return c ? c->treasury : 0.0;
}

int Game::modCountryProvinceCount(int cid) const {
    if (m_modProvCounts.empty()) {
        for (size_t pid = 0; pid < m_provinceCountryLookup.size(); ++pid) {
            int owner = m_provinceCountryLookup[pid];
            if (owner > 0) m_modProvCounts[owner]++;
        }
    }
    auto it = m_modProvCounts.find(cid);
    return it == m_modProvCounts.end() ? 0 : it->second;
}

long long Game::modProvincePopulation(int pid) const {
    auto it = m_provincePopulations.find(pid);
    return it == m_provincePopulations.end() ? 0 : it->second;
}

// --- fog of war -------------------------------------------------------------
//
// The accessors in Game_Fog.cpp already answer "visible" when there is no fog,
// so these forward and only add the bounds checking the mod boundary owes: a
// wasm module can pass any integer it likes.

bool Game::modFogEnabled() const { return m_fogOfWar; }

bool Game::modFogCountrySees(int cid) const {
    // fogCountry() is true of any real country whether or not fog is on; the
    // question a mod is asking here is "does this country have a fog", so the
    // world's own setting has to be part of the answer.
    return m_fogOfWar && fogCountry(cid);
}

bool Game::modFogProvinceVisible(int cid, int pid) const {
    if (pid <= 0) return false;
    return provinceVisibleTo(cid, pid);
}

int Game::modFogProvinceSeenTurn(int cid, int pid) const {
    if (pid <= 0) return -1;
    if (provinceVisibleTo(cid, pid)) return m_turnNumber;   // seeing it now
    const odfog::ProvinceIntel* in = intel(cid, pid);
    if (!in || in->seenTurn == odfog::kNeverSeen) return -1;
    return (int)in->seenTurn;
}

int Game::modFogKnownOwner(int cid, int pid) const {
    if (pid <= 0) return 0;
    return knownOwner(cid, pid);
}

bool Game::modFogPointVisible(int cid, double x, double y) const {
    if (!(x == x) || !(y == y)) return false;               // NaN
    return fogPointVisibleTo(cid, (float)x, (float)y);
}

bool Game::modFogShipVisible(int cid, int ship) const {
    if (ship < 0 || (size_t)ship >= m_ships.size()) return false;
    return shipVisibleTo(cid, (size_t)ship);
}

long long Game::modFogIntelGarrison(int cid, int pid) const {
    const odfog::ProvinceIntel* in = (pid > 0) ? intel(cid, pid) : nullptr;
    return in ? (long long)in->garrison : 0;
}

long long Game::modFogIntelPopulation(int cid, int pid) const {
    const odfog::ProvinceIntel* in = (pid > 0) ? intel(cid, pid) : nullptr;
    return in ? (long long)in->population : 0;
}

int Game::modFogIntelIndustry(int cid, int pid) const {
    const odfog::ProvinceIntel* in = (pid > 0) ? intel(cid, pid) : nullptr;
    return in ? (int)in->industry : 0;
}

int Game::modFogIntelFort(int cid, int pid) const {
    const odfog::ProvinceIntel* in = (pid > 0) ? intel(cid, pid) : nullptr;
    return in ? (int)in->fort : 0;
}

int Game::modFogIntelPort(int cid, int pid) const {
    const odfog::ProvinceIntel* in = (pid > 0) ? intel(cid, pid) : nullptr;
    return in ? (int)in->port : 0;
}

int Game::modFogGrantCount(int cid) const { return fogGrantCount(cid); }

bool Game::modFogAddSight(int cid, double x, double y, double radius) {
    if (!m_fogOfWar) return false;        // nothing to grant sight through
    if (!(x == x) || !(y == y) || !(radius == radius)) return false;
    return fogAddSight(cid, (float)x, (float)y, (float)radius);
}

bool Game::modFogRevealProvince(int cid, int pid) {
    if (!m_fogOfWar) return false;
    return fogRevealProvince(cid, pid);
}

int Game::modFogClearGrants(int cid) { return fogClearGrants(cid); }

int Game::modProvinceOwner(int pid) const {
    if (pid < 0 || (size_t)pid >= m_provinceCountryLookup.size()) return 0;
    return m_provinceCountryLookup[pid];
}

// Monuments. One line each, because the answer lives in exactly one place and
// this is the door the mod layer is allowed through -- see Game_Monuments.cpp.
int  Game::modProvinceMonument(int pid) const      { return monumentKindAt(pid); }
int  Game::modProvinceMonumentLevel(int pid) const { return monumentLevelAt(pid); }
bool Game::modProvinceMonumentActive(int pid) const { return monumentActiveAt(pid); }

// ---------------------------------------------------------- ABI 1.4 -----
//
// Monuments, sector taxes, the goods economy, directed factories,
// nationalisation and two battle reads. The rule for every function below:
//
//   * A READ answers through the accessor the panel uses, and gives the ABI's
//     neutral value (0, or -1 where 0 is a real answer) for an id that is not
//     a country or province -- several accessors would otherwise answer an
//     unknown id with a default that looks like data (livingStandards says
//     1.0, autoSellPctFor says half the world setting, combatWidth says the
//     minimum frontage).
//   * A WRITE calls the rule the player's click calls, and refuses an id that
//     is not a real country BEFORE it gets there. That matters more than it
//     looks: setProvinceOutput reads -1 as "the local player", and an
//     unchecked 0xFFFFFFFF from a mod becomes exactly -1.

// The ABI's enums are the game's. sdk/abi.json "good" and "raw" carry these
// numbers to modders, so moving one here without moving it there is a silent
// renumbering of every mod that reads a stockpile.
static_assert(GOOD_CONSUMER == 0 && GOOD_MACHINERY == 1 && GOOD_FUEL == 2 &&
              GOOD_MUNITIONS == 3 && GOOD_COUNT == 4,
              "GoodId moved: update the \"good\" enum in sdk/abi.json too");
static_assert(RAW_OIL == 0 && RAW_METAL == 1 && RAW_RUBBER == 2 &&
              RAW_GEMSTONES == 3 && RAW_COUNT == 4,
              "RawId moved: update the \"raw\" enum in sdk/abi.json too");

namespace {
// A sector by the spelling the rest of the ABI uses -- province_resource takes
// "oil", the game's table (Game::SPEC_RESOURCES) says "Oil" -- so the case is
// folded to the table's and either is accepted. Whether the result IS one of
// the five is still the table's to say: every caller passes it through
// specResourceIndex, which refuses anything else.
std::string modSectorName(const std::string& res) {
    std::string s = res;
    for (char& ch : s) ch = (char)std::tolower((unsigned char)ch);
    if (!s.empty()) s[0] = (char)std::toupper((unsigned char)s[0]);
    return s;
}
}  // namespace

bool Game::modCanBuildMonument(int cid, int pid, int kind) const {
    if (!m_countries.getCountry(cid)) return false;
    std::string whyNot;
    return canBuildMonument(cid, pid, kind, whyNot);
}
int Game::modCountryMonumentSlotsUsed(int cid) const {
    return m_countries.getCountry(cid) ? monumentSlotsUsed(cid) : 0;
}
double Game::modCountryMonumentUpkeep(int cid) const {
    return m_countries.getCountry(cid) ? (double)monumentUpkeep(cid) : 0.0;
}
double Game::modCountryMonumentNextSlotCost(int cid) const {
    return m_countries.getCountry(cid) ? (double)monumentNextSlotCost(cid) : 0.0;
}
bool Game::modBuildMonument(int cid, int pid, int kind) {
    return m_countries.getCountry(cid) && buildMonument(cid, pid, kind);
}
bool Game::modUpgradeMonument(int cid, int pid) {
    return m_countries.getCountry(cid) && upgradeMonument(cid, pid);
}
bool Game::modDismantleMonument(int cid, int pid) {
    return m_countries.getCountry(cid) && dismantleMonument(cid, pid);
}
bool Game::modSetMonumentActive(int cid, int pid, bool on) {
    return m_countries.getCountry(cid) && setMonumentActive(cid, pid, on);
}
bool Game::modMoveMonument(int cid, int fromPid, int toPid) {
    return m_countries.getCountry(cid) && moveMonument(cid, fromPid, toPid);
}

double Game::modCountrySectorTax(int cid, const std::string& res) const {
    const int r = specResourceIndex(modSectorName(res));
    if (r < 0 || !m_countries.getCountry(cid)) return 0.0;
    return (double)specTaxRate(cid, r) * 100.0;   // the rule answers a fraction
}
double Game::modCountrySectorTaxTarget(int cid, const std::string& res) const {
    const int r = specResourceIndex(modSectorName(res));
    if (r < 0 || !m_countries.getCountry(cid)) return 0.0;
    return (double)specTaxTargetPct(cid, r);
}
double Game::modCountrySectorTaxRoom(int cid) const {
    return m_countries.getCountry(cid) ? (double)specTaxRoom(cid) : 0.0;
}
double Game::modCountrySectorSubsidyRoom(int cid) const {
    return m_countries.getCountry(cid) ? (double)specSubsidyRoom(cid) : 0.0;
}
bool Game::modSetCountrySectorTax(int cid, const std::string& res, double pct) {
    const int r = specResourceIndex(modSectorName(res));
    if (r < 0 || cid <= 0 || !m_countries.getCountry(cid)) return false;
    if (!std::isfinite(pct) || !std::isfinite((float)pct)) return false;
    setSpecTaxPct(cid, r, (float)pct);   // snaps and clamps; see Game_Economy.cpp
    return true;
}

bool Game::modGoodsEconomyOn() const { return m_goodsEconomy; }
double Game::modCountryGoodStock(int cid, int good) const {
    if (good < 0 || good >= GOOD_COUNT || !m_countries.getCountry(cid)) return 0.0;
    auto it = m_countryStockpiles.find(cid);
    return it == m_countryStockpiles.end() ? 0.0 : (double)it->second.goods[good];
}
double Game::modCountryRawStock(int cid, int raw) const {
    if (raw < 0 || raw >= RAW_COUNT || !m_countries.getCountry(cid)) return 0.0;
    auto it = m_countryStockpiles.find(cid);
    return it == m_countryStockpiles.end() ? 0.0 : (double)it->second.raw[raw];
}
// goodNeed rather than countryGoodsDemand: the latter answers consumer goods
// only, and goodNeed is the one figure goodShortfall subtracts the stock from,
// so demand - stock here is exactly what the shortfall read says.
double Game::modCountryGoodDemand(int cid, int good) const {
    if (!m_countries.getCountry(cid)) return 0.0;
    return (double)goodNeed(cid, good);
}
double Game::modCountryGoodShortfall(int cid, int good) const {
    if (!m_countries.getCountry(cid)) return 0.0;
    return (double)goodShortfall(cid, good);
}
double Game::modCountryLivingStandards(int cid) const {
    return m_countries.getCountry(cid) ? (double)livingStandards(cid) : 0.0;
}
int Game::modProvinceOutput(int pid) const {
    auto it = m_provinceIndustry.find(pid);
    if (it == m_provinceIndustry.end() || it->second.level <= 0) return -1;
    return it->second.output;
}
bool Game::modProvinceOutputDirected(int pid) const {
    auto it = m_provinceIndustry.find(pid);
    return it != m_provinceIndustry.end() && it->second.level > 0 && it->second.directed;
}
int Game::modCountryDirectableFactories(int cid) const {
    return m_countries.getCountry(cid) ? directableFactories(cid) : 0;
}
int Game::modCountryDirectedFactories(int cid) const {
    return m_countries.getCountry(cid) ? directedFactories(cid) : 0;
}
int Game::modCountryAutoSellPct(int cid) const {
    return m_countries.getCountry(cid) ? autoSellPctFor(cid) : 0;
}
bool Game::modSetProvinceOutput(int cid, int pid, int good) {
    // cid > 0 FIRST: setProvinceOutput reads a negative country as the local
    // player, which a mod must never get to be.
    if (cid <= 0 || !m_countries.getCountry(cid)) return false;
    return setProvinceOutput(pid, good, cid);
}

bool Game::modCountryNationalised(int cid, const std::string& res) const {
    const std::string name = modSectorName(res);
    if (specResourceIndex(name) < 0 || !nationalisationOn()) return false;
    auto it = m_nationalised.find(cid);
    if (it == m_nationalised.end()) return false;
    for (const odnat::Holding& h : it->second)
        if (h.resource == name) return h.held;
    return false;
}
int Game::modCountryNationalisationCap(int cid) const {
    return m_countries.getCountry(cid) ? nationalisationCap(cid) : 0;
}
bool Game::modSetCountryNationalised(int cid, const std::string& res, bool on) {
    const std::string name = modSectorName(res);
    if (specResourceIndex(name) < 0 || !nationalisationOn() || !m_countries.getCountry(cid))
        return false;
    if (modCountryNationalised(cid, name) == on) return true;   // already so
    return on ? nationalise(cid, name) : releaseNationalised(cid, name);
}

long long Game::modProvinceCombatWidth(int pid) const {
    return m_provinces.getProvinceById(pid) ? combatWidth(pid) : 0;
}
int Game::modProvinceBattleAttacker(int pid) const {
    const Battle* b = anyBattleAt(pid);
    return b ? b->attackerCid : 0;
}

// ---------------------------------------------------------------- Map -----
//
// Geometry only. Adjacency and centres are computed once at load, so every one
// of these is a lookup rather than a scan -- which matters because a mod may
// call them from a per-frame draw hook.

int Game::modMapWidth() const  { return m_provinces.getWidth(); }
int Game::modMapHeight() const { return m_provinces.getHeight(); }

const std::vector<int>& Game::modProvinceIds() const {
    // m_provinces is an unordered_map, so its iteration order is not stable
    // across runs. A mod indexing provinces needs an order that is, hence the
    // sorted cache. Provinces do not appear or vanish mid-game, so unlike the
    // country list this is built once.
    if (m_modProvinceIds.empty()) {
        for (const auto& kv : m_provinces.getAllProvinces())
            m_modProvinceIds.push_back(kv.first);
        std::sort(m_modProvinceIds.begin(), m_modProvinceIds.end());
    }
    return m_modProvinceIds;
}

bool Game::modProvinceExists(int pid) const {
    return m_provinces.getAllProvinces().count(pid) != 0;
}

std::string Game::modProvinceName(int pid) const {
    const auto& all = m_provinces.getAllProvinces();
    auto it = all.find(pid);
    return it == all.end() ? std::string() : it->second.name;
}

float Game::modProvinceCenterX(int pid) const {
    auto it = m_provinceCenters.find(pid);
    return it == m_provinceCenters.end() ? 0.0f : it->second.x;
}

float Game::modProvinceCenterY(int pid) const {
    auto it = m_provinceCenters.find(pid);
    return it == m_provinceCenters.end() ? 0.0f : it->second.y;
}

bool Game::modProvinceIsLand(int pid) const {
    // Sampled at the province centre. A province is land or sea as a whole in
    // this game, so one sample is the answer rather than an approximation of it.
    auto it = m_provinceCenters.find(pid);
    if (it == m_provinceCenters.end()) return false;
    return m_landSea.isLand((int)it->second.x, (int)it->second.y);
}

int Game::modProvinceNeighborCount(int pid) const {
    auto it = m_provinceNeighbors.find(pid);
    return it == m_provinceNeighbors.end() ? 0 : (int)it->second.size();
}

int Game::modProvinceNeighborAt(int pid, int index) const {
    auto it = m_provinceNeighbors.find(pid);
    if (it == m_provinceNeighbors.end()) return -1;
    if (index < 0 || (size_t)index >= it->second.size()) return -1;
    return it->second[index];
}

// --------------------------------------------------------- Diplomacy -----
//
// m_relations is keyed by isoA3 and the relation is stored on both sides, so
// each read resolves two ids to codes and looks at one direction.

const std::string* Game::modIsoFor(int cid) const {
    const Country* c = m_countries.getCountry(cid);
    return c ? &c->isoA3 : nullptr;
}

bool Game::modRelationFlag(int a, int b, int which) const {
    const std::string* ia = modIsoFor(a);
    const std::string* ib = modIsoFor(b);
    if (!ia || !ib || ia->empty() || ib->empty() || *ia == *ib) return false;
    auto row = m_relations.find(*ia);
    if (row == m_relations.end()) return false;
    auto cell = row->second.find(*ib);
    if (cell == row->second.end()) return false;
    switch (which) {
        case 0: return cell->second.war;
        case 1: return cell->second.alliance;
        case 2: return cell->second.nonAggression;
        case 3: return cell->second.guarantee;
    }
    return false;
}

bool Game::modAtWar(int a, int b) const          { return modRelationFlag(a, b, 0); }
bool Game::modAllied(int a, int b) const         { return modRelationFlag(a, b, 1); }
bool Game::modNonAggression(int a, int b) const  { return modRelationFlag(a, b, 2); }
bool Game::modGuaranteed(int a, int b) const     { return modRelationFlag(a, b, 3); }

bool Game::modProposeWar(int attacker, int defender) {
    // Not the sentinels. UNC (unclaimed), BLC (blocked) and SPC (spectator)
    // carry ISO codes, so modIsoFor resolves them -- but the diplomacy UI
    // filters them out everywhere, and a mod declaring "Unclaimed" at war with a
    // real country produces a state the game itself can never reach. Same guard
    // on every mutating diplomacy/claim route below.
    if (attacker >= SPC_CID || defender >= SPC_CID) return false;
    const std::string* ia = modIsoFor(attacker);
    const std::string* ib = modIsoFor(defender);
    if (!ia || !ib || ia->empty() || ib->empty()) return false;
    if (*ia == *ib) return false;                 // no civil war by this route
    if (modAtWar(attacker, defender)) return false;   // already at war

    // declareWar owns the consequences -- guarantee chains, kin penalties, the
    // lot. Reimplementing any of that here would let a mod produce a state the
    // game itself could never reach.
    declareWar(*ia, *ib, true);
    return true;
}

// ── ABI 1.4: the rest of diplomacy ──────────────────────────────────────
//
// A mod speaks for a country the way the diplomacy panel does: by QUEUEING a
// request, which the other side answers at the end of the turn. Nothing here
// makes a treaty exist; it asks for one, through queueDiplomaticAction and its
// one-offer-per-pair rule. The breaks are queued too, as the panel queues them.
bool Game::modProposeTreaty(int a, int b, const std::string& action) {
    if (a >= SPC_CID || b >= SPC_CID) return false;   // not the sentinels
    const std::string* ia = modIsoFor(a);
    const std::string* ib = modIsoFor(b);
    if (!ia || !ib || ia->empty() || ib->empty() || *ia == *ib) return false;
    bool CountryRelation::*flag = nullptr;
    bool making = false;
    if      (action == "request_alliance")  { flag = &CountryRelation::alliance;      making = true; }
    else if (action == "break_alliance")    { flag = &CountryRelation::alliance; }
    else if (action == "request_nap")       { flag = &CountryRelation::nonAggression; making = true; }
    else if (action == "break_nap")         { flag = &CountryRelation::nonAggression; }
    else if (action == "request_guarantee") { flag = &CountryRelation::guarantee;     making = true; }
    else if (action == "break_guarantee")   { flag = &CountryRelation::guarantee; }
    else return false;
    const bool has = hasRelation(*ia, *ib, flag);
    if (making && (has || hasRelation(*ia, *ib, &CountryRelation::war))) return false;
    if (!making && !has) return false;
    return queueDiplomaticAction(PendingDiplomaticAction{*ia, *ib, action, 1});
}

// Terms cross as JSON -- the same choice Content made -- because a deal is a
// record with lists in it, and a dozen positional arguments would be a call no
// modder gets right. Unknown keys are REFUSED: a misspelt "our_good" silently
// offering nothing is exactly the bug a strict reader exists to catch.
bool Game::modProposeDeal(int a, int b, bool trade, const std::string& termsJson) {
    if (a >= SPC_CID || b >= SPC_CID) return false;   // not the sentinels
    const Country* ca = m_countries.getCountry(a);
    const Country* cb = m_countries.getCountry(b);
    if (!ca || !cb || a == b) return false;
    const bool atWar = hasRelation(ca->isoA3, cb->isoA3, &CountryRelation::war);
    if (trade == atWar) return false;   // a ceasefire ends a war; a trade is made in peace
    nlohmann::json j;
    try { j = nlohmann::json::parse(termsJson.empty() ? std::string("{}") : termsJson); }
    catch (...) { return false; }
    if (!j.is_object()) return false;
    static const char* kKeys[] = {"our_money", "their_money", "our_provinces", "their_provinces",
                                  "our_drop_claims", "their_drop_claims", "our_goods", "their_goods"};
    for (auto it = j.begin(); it != j.end(); ++it) {
        bool known = false;
        for (const char* k : kKeys) if (it.key() == k) known = true;
        if (!known) return false;
    }
    CeasefireTerms t;
    auto money = [&](const char* k, int& out) {
        if (!j.contains(k)) return true;
        if (!j[k].is_number()) return false;
        const double v = j[k].get<double>();
        if (!(v >= 0.0) || v > 1e9) return false;
        out = (int)v;
        return true;
    };
    auto ids = [&](const char* k, std::vector<int>& out, int mustBeOwnedBy) {
        if (!j.contains(k)) return true;
        if (!j[k].is_array()) return false;
        for (const auto& v : j[k]) {
            if (!v.is_number_integer()) return false;
            const int pid = v.get<int>();
            const Province* p = m_provinces.getProvinceById(pid);
            if (!p) return false;
            if (mustBeOwnedBy > 0 && p->countryId != mustBeOwnedBy) return false;
            out.push_back(pid);
        }
        return true;
    };
    auto goods = [&](const char* k, float (&out)[4]) {
        if (!j.contains(k)) return true;
        if (!j[k].is_object()) return false;
        for (auto it = j[k].begin(); it != j[k].end(); ++it) {
            int g = -1;
            for (int i = 0; i < GOOD_COUNT; ++i) if (it.key() == goodKey(i)) g = i;
            if (g < 0 || !it.value().is_number()) return false;
            const double v = it.value().get<double>();
            if (!(v >= 0.0) || v > 1e9) return false;
            out[g] = (float)v;
        }
        return true;
    };
    if (!money("our_money", t.ourMoney) || !money("their_money", t.theirMoney) ||
        !ids("our_provinces", t.ourProvs, a) || !ids("their_provinces", t.theirProvs, b) ||
        !ids("our_drop_claims", t.ourDropClaims, 0) || !ids("their_drop_claims", t.theirDropClaims, 0) ||
        !goods("our_goods", t.ourGoods) || !goods("their_goods", t.theirGoods))
        return false;
    return submitDealOffer(a, b, trade, t);
}

bool Game::modCountryClaimsProvince(int cid, int pid) const {
    const std::string* iso = modIsoFor(cid);
    if (!iso) return false;
    auto it = m_claims.find(*iso);
    return it != m_claims.end() && std::find(it->second.begin(), it->second.end(), pid) != it->second.end();
}

bool Game::modSetCountryClaim(int cid, int pid, bool on) {
    if (cid >= SPC_CID) return false;                 // not the sentinels
    const std::string* iso = modIsoFor(cid);
    if (!iso || iso->empty() || !m_provinces.getProvinceById(pid)) return false;
    if (on) grantClaim(*iso, pid);
    else    revokeClaim(*iso, pid);
    return true;
}

bool Game::modOrderWithdraw(int cid, int pid) {
    if (!m_countries.getCountry(cid)) return false;
    return orderWithdraw(cid, pid);
}

// ------------------------------------------------- Military, ABI 1.7 ----
//
// The budget, hull wear and the air force. Reads answer 0 for anything that
// does not exist. Writes go through the function the player's own control
// calls -- setMilitaryFunding, queueUpgrade, queueAirOrder, queueAirMission
// -- so they are priced, research-gated and range-checked exactly as a click
// is, and a mod cannot build, buy or fly anything the player could not.

namespace {
bool validBranch(int b) { return b >= 0 && b < odmil::BRANCH_COUNT; }
}  // namespace

int Game::modCountryMilitaryBudget(int cid, int branch) const {
    if (!validBranch(branch) || !m_countries.getCountry(cid)) return 0;
    return (int)std::lround(militaryFunding(cid, branch) * 1000.0f);
}

double Game::modCountryMilitaryBill(int cid, int branch) const {
    if (!validBranch(branch) || !m_countries.getCountry(cid)) return 0.0;
    const CountryIncomeSnapshot cs = computeCountryIncome(cid);
    return branch == odmil::BRANCH_ARMY ? cs.armyRequired
         : branch == odmil::BRANCH_NAVY ? cs.navyRequired
                                        : cs.airRequired;
}

bool Game::modSetCountryMilitaryBudget(int cid, int branch, int permille) {
    if (!validBranch(branch) || cid >= SPC_CID || !m_countries.getCountry(cid)) return false;
    // Out of range is REFUSED, not clamped: the slider's range is a rule of
    // the game, and a mod asking for 300% should learn that it cannot have it
    // rather than silently get 150%. Off-step values snap, as the slider does.
    const float f = (float)permille / 1000.0f;
    if (!(f >= odmil::kFundingMin && f <= odmil::kFundingMax)) return false;
    setMilitaryFunding(cid, branch, f);
    return true;
}

int Game::modShipWear(int sid) const {
    return modShipExists(sid) ? m_ships[sid].turnsUnmaintained : 0;
}

int Game::modProvinceAirStructure(int pid) const {
    const odair::Structure* st = airStructureAt(pid);
    return st ? (int)st->kind : 0;
}

int Game::modProvinceAirLevel(int pid) const {
    const odair::Structure* st = airStructureAt(pid);
    return st ? st->level : 0;
}

int Game::modProvinceAirDamage(int pid) const {
    const odair::Structure* st = airStructureAt(pid);
    return st ? (int)std::lround(std::clamp(st->damage, 0.0f, 1.0f) * 1000.0f) : 0;
}

int Game::modProvinceAircraft(int pid) const {
    return m_provinces.getProvinceById(pid) ? aircraftBasedAt(pid) : 0;
}

long long Game::modCountryAircraft(int cid) const {
    long long n = 0;
    for (const auto& [pid, sq] : m_provinceAircraft)
        for (const odair::Squadron& s : sq)
            if (s.countryId == cid) n += s.count;
    return n;
}

bool Game::modBuildAirStructure(int cid, int pid, int kind) {
    if (cid >= SPC_CID || !m_countries.getCountry(cid)) return false;
    const char* type = kind == odair::AIRFIELD ? "airfield" : kind == odair::AA ? "aa" : nullptr;
    return type && queueUpgrade(pid, type, cid);
}

int Game::modOrderAircraft(int cid, int role, int pid, int qty) {
    if (cid >= SPC_CID || !m_countries.getCountry(cid)) return 0;
    if (role < 0 || role >= odair::R_COUNT || qty <= 0) return 0;
    // Refuse before designing: airDesignForRole SAVES a design, and a mod
    // probing roles at a field it cannot use should not leave one behind.
    const Province* p = m_provinces.getProvinceById(pid);
    const odair::Structure* st = airStructureAt(pid);
    if (!p || p->countryId != cid || !st || st->kind != odair::AIRFIELD) return 0;
    const int designId = airDesignForRole(cid, (odair::Role)role);
    if (designId == 0 || !queueAirOrder(cid, designId, qty, pid)) return 0;
    return m_nextAirOrderId - 1;
}

int Game::modOrderAirMission(int cid, int type, int basePid, int target) {
    if (cid >= SPC_CID || !m_countries.getCountry(cid)) return 0;
    if (type < 0 || type >= odair::M_TYPE_COUNT) return 0;
    odair::Mission m;
    m.countryId = cid;
    m.type = (odair::MissionType)type;
    m.basePid = basePid;
    if (m.type == odair::M_SHIP_STRIKE) {
        // A ship, by handle: the strike flies at where it is now and hits
        // whatever enemy hull is nearest that point when it arrives, as the
        // player's own ship strike does.
        if (!modShipExists(target)) return 0;
        m.shipLon = (float)m_ships[target].lon;
        m.shipLat = (float)m_ships[target].lat;
    } else {
        m.targetPid = target;
    }
    m.flights = defaultAirPackage(cid, basePid, m.type);
    if (m.flights.empty() || !queueAirMission(m)) return 0;
    return m_nextAirMissionId - 1;
}

// ----------------------------------------------------- GameState.Write ----
//
// The only capability that can change the world, so every entry point here
// validates first and refuses rather than half-applying. Values are clamped to
// a range the game's own economy stays inside; a mod handing us an infinity
// would otherwise poison every later calculation.

namespace {
// Treasuries are doubles but the economy is not meaningful past this, and
// letting NaN or infinity in would silently corrupt every downstream sum.
constexpr double kTreasuryLimit = 1e12;
// A province holding more than this is not a state the game's economy or
// rebellion maths stays sane in; refuse rather than store it.
constexpr long long kMaxProvincePopulation = 100000000000LL;   // 100 billion
bool finiteAndSane(double v) {
    return v == v && v > -kTreasuryLimit && v < kTreasuryLimit;
}
}  // namespace

bool Game::modSetCountryTreasury(int cid, double value) {
    if (!finiteAndSane(value)) return false;
    Country* c = m_countries.getCountry(cid);
    if (!c) return false;
    c->treasury = value;
    return true;
}

bool Game::modAddCountryTreasury(int cid, double delta) {
    if (!finiteAndSane(delta)) return false;
    Country* c = m_countries.getCountry(cid);
    if (!c) return false;
    double next = c->treasury + delta;
    if (!finiteAndSane(next)) return false;
    c->treasury = next;
    return true;
}

bool Game::modSetProvincePopulation(int pid, long long value) {
    // Population lives in TWO structures: m_provincePopulations (the map the
    // rest of the game reads) and m_provincePopArray (a dense mirror built at
    // load for the population texture and the hot loops in Game_Loading).
    // Writing one and not the other makes them disagree silently, and the
    // symptom surfaces turns later as a province whose population depends on
    // which code path asked. Both are updated here, together.
    if (value < 0) return false;
    if (value > kMaxProvincePopulation) return false;
    if (m_provincePopulations.find(pid) == m_provincePopulations.end())
        return false;                        // unknown province

    m_provincePopulations[pid] = value;
    if (pid >= 0 && (size_t)pid < m_provincePopArray.size())
        m_provincePopArray[pid] = value;
    return true;
}

bool Game::modSetProvinceOwner(int pid, int toCid) {
    const Province* pp = m_provinces.getProvinceById(pid);
    if (!pp) return false;
    if (!m_countries.getCountry(toCid)) return false;
    int fromCid = pp->countryId;
    if (fromCid == toCid) return false;          // nothing to do

    // The shared implementation, so a mod's transfer and a ceasefire's are the
    // same operation and cannot drift apart.
    transferProvinceOwnership(pid, fromCid, toCid);

    // Every existing caller also disbands the previous owner's troops left in
    // the province; a mod-driven transfer that skipped it would leave an army
    // sitting inside territory its country no longer owns.
    auto it = m_provinceArmies.find(pid);
    if (it != m_provinceArmies.end()) {
        it->second.erase(std::remove_if(it->second.begin(), it->second.end(),
            [fromCid](const ArmyUnit& u) { return u.countryId == fromCid; }),
            it->second.end());
    }
    return true;
}

int Game::modMorphProvince(int pid, const std::string& svgPath, int mode) {
    if (!m_provinces.getProvinceById(pid)) return 0;
    std::vector<uint32_t> px = rasterizeMapPath(svgPath);
    if (px.empty()) return 0;
    const MorphBorders mb = (mode == 1) ? MorphBorders::Keep : MorphBorders::Allow;
    // The same engine op the `morph` script verb calls -- it records the edit
    // for saves/MP and rebuilds the geometry.
    return (int)morphProvince(pid, px, mb);
}

int Game::modTerrainEdit(const std::string& svgPath, bool toLand) {
    std::vector<uint32_t> px = rasterizeMapPath(svgPath);
    if (px.empty()) return 0;
    terrainEdit(px, toLand);
    return (int)px.size();
}

// -------------------------------------------------------------- Neural ----
//
// OBSERVE ONLY, deliberately. The capability is documented as being able to
// corrupt a trained model, and data/ai/model.bin represents hours of training,
// so v1 exposes no path that can write to the model, the optimiser state, or
// the reward history. A mod can see what the AI sees; it cannot change it.
//
// If an override is ever added it should be a separate capability, not a
// widening of this one, so that granting "let this mod read the AI" never
// silently becomes "let this mod retrain it".

int Game::modNeuralFeatureCount() const {
    return AISystem::FEATURE_COUNT;
}

int Game::modNeuralFeatures(int cid, float* out, int cap) const {
    if (!m_ai) return 0;
    if (!modCountryExists(cid)) return 0;
    std::vector<float> f;
    m_ai->modObserveFeatures(cid, f);
    int n = (int)f.size();
    if (out && cap > 0) {
        int take = n < cap ? n : cap;
        for (int i = 0; i < take; i++) out[i] = f[(size_t)i];
    }
    return n;                       // full length, per two-call sizing
}

int Game::modNeuralRewardCount() const {
    return m_ai ? (int)AISystem::MOD_COUNT : 0;
}

double Game::modNeuralRewardMean(int index) const {
    if (!m_ai || index < 0 || index >= (int)AISystem::MOD_COUNT) return 0.0;
    return (double)m_ai->rewardMeans()[index];
}


// ─────────────────────────────────── mapeditor (ABI 1.1) ──────────────────
//
// GATED ON THE SCREEN, NOT ON THE CAPABILITY ALONE. A mod holding MapEditor
// still gets nothing unless the player is actually in the editor: the data it
// reaches is an editor PROJECT, and there is no such thing while a game is
// running. Every call below therefore starts at editor(), which is null
// anywhere but SCREEN_MAP_EDITOR.
//
// The write calls do not create provinces. A pid the project does not have
// fails rather than inventing one, because a province with data and no shape on
// the province bitmap exports an .odmap the game cannot load.

MapEditor* Game::modEditorOrNull() const {
    if (m_currentScreen != SCREEN_MAP_EDITOR || !m_mapEditor) return nullptr;
    // A project dialog is open: the project underneath is not in a state a mod
    // should be editing, and may be about to be replaced.
    if (m_mapEditor->isInProjectDialog()) return nullptr;
    return m_mapEditor;
}

bool Game::modEditorActive() const { return modEditorOrNull() != nullptr; }

int Game::modEditorProvinceCount() const {
    MapEditor* ed = modEditorOrNull();
    return ed ? (int)ed->modProvinceIds().size() : 0;
}
int Game::modEditorProvinceAt(int index) const {
    MapEditor* ed = modEditorOrNull();
    if (!ed) return -1;
    auto ids = ed->modProvinceIds();
    return (index >= 0 && (size_t)index < ids.size()) ? ids[(size_t)index] : -1;
}

// One accessor per field would be one guard per field. This is the guard.
const MapEditor::EditorProvinceData* Game::modEditorProv(int pid) const {
    MapEditor* ed = modEditorOrNull();
    return ed ? ed->modProvince(pid) : nullptr;
}
MapEditor::EditorProvinceData* Game::modEditorProvMut(int pid) {
    MapEditor* ed = modEditorOrNull();
    return ed ? ed->modProvinceMut(pid) : nullptr;
}

long long Game::modEditorProvincePopulation(int pid) const {
    const auto* d = modEditorProv(pid); return d ? d->population : 0;
}
int Game::modEditorProvinceIndustryLevel(int pid) const {
    const auto* d = modEditorProv(pid); return d ? d->industryLevel : 0;
}
int Game::modEditorProvinceFortification(int pid) const {
    const auto* d = modEditorProv(pid); return d ? d->fortification : 0;
}
int Game::modEditorProvincePortLevel(int pid) const {
    const auto* d = modEditorProv(pid); return d ? d->portLevel : 0;
}
double Game::modEditorProvinceCompassEcon(int pid) const {
    const auto* d = modEditorProv(pid); return d ? (double)d->compassEconomic : 0.0;
}
double Game::modEditorProvinceCompassSocial(int pid) const {
    const auto* d = modEditorProv(pid); return d ? (double)d->compassSocial : 0.0;
}

// The five the editor itself knows about. An unknown name reads 0 and writes
// nothing rather than being silently mapped onto oil.
namespace {
float* editorResourceField(MapEditor::EditorProvinceData& d, const std::string& w) {
    if (w == "oil")       return &d.oil;
    if (w == "gold")      return &d.gold;
    if (w == "rubber")    return &d.rubber;
    if (w == "gemstones") return &d.gemstones;
    if (w == "metal")     return &d.metal;
    return nullptr;
}
}  // namespace

double Game::modEditorProvinceResource(int pid, const std::string& which) const {
    const auto* d = modEditorProv(pid);
    if (!d) return 0.0;
    auto copy = *d;                       // the lookup wants a mutable ref
    const float* f = editorResourceField(copy, which);
    return f ? (double)*f : 0.0;
}
bool Game::modEditorSetProvinceResource(int pid, const std::string& which, double v) {
    auto* d = modEditorProvMut(pid);
    if (!d) return false;
    float* f = editorResourceField(*d, which);
    if (!f) return false;
    *f = (float)std::clamp(v, 0.0, 100.0);
    return true;
}

bool Game::modEditorSetProvincePopulation(int pid, long long v) {
    auto* d = modEditorProvMut(pid);
    if (!d) return false;
    d->population = std::clamp<long long>(v, 0, 2000000000LL);
    return true;
}
bool Game::modEditorSetProvinceIndustryLevel(int pid, int v) {
    auto* d = modEditorProvMut(pid);
    if (!d) return false;
    d->industryLevel = std::clamp(v, 0, 10);       // the editor's own range
    return true;
}
bool Game::modEditorSetProvinceFortification(int pid, int v) {
    auto* d = modEditorProvMut(pid);
    if (!d) return false;
    d->fortification = std::clamp(v, 0, 5);
    return true;
}
bool Game::modEditorSetProvincePortLevel(int pid, int v) {
    auto* d = modEditorProvMut(pid);
    if (!d) return false;
    d->portLevel = std::clamp(v, 0, 3);
    return true;
}
bool Game::modEditorSetProvinceCompass(int pid, double econ, double social) {
    auto* d = modEditorProvMut(pid);
    if (!d) return false;
    d->compassEconomic = (float)std::clamp(econ, -100.0, 100.0);
    d->compassSocial   = (float)std::clamp(social, -100.0, 100.0);
    return true;
}

std::string Game::modEditorMapName() const {
    MapEditor* ed = modEditorOrNull();
    return ed ? ed->getMapName() : std::string();
}
bool Game::modEditorSetMapName(const std::string& n) {
    MapEditor* ed = modEditorOrNull();
    if (!ed || n.empty() || n.size() > 96) return false;
    ed->setMapName(n);
    return true;
}
bool Game::modEditorSetAuthor(const std::string& a) {
    MapEditor* ed = modEditorOrNull();
    if (!ed || a.size() > 96) return false;
    ed->modSetAuthor(a);
    return true;
}
bool Game::modEditorSetLicense(const std::string& l) {
    MapEditor* ed = modEditorOrNull();
    if (!ed || l.size() > 96) return false;
    ed->modSetLicense(l);
    return true;
}

// ─────────────────────────────────────── net (ABI 1.1) ────────────────────

// WHAT THE MOD SYSTEM IS TOLD ABOUT THE NETWORK.
//
// ModHostContext::netRole was never assigned by anything. It sat at Standalone
// for the life of the process, which meant gearbox_is_multiplayer() and
// gearbox_is_server() -- both shipped in Gearbox 1.0, both documented, both the
// obvious way for a mod to ask -- always answered "single player, and you are
// the authority". A mod that did the correct thing and checked before mutating
// got the wrong answer every time.
//
// ModManager::setNetContext was equally dead, and that one is worse than a
// wrong answer: it feeds modSideGrantMask, so a mod declaring "side": "server"
// was never masked off on a client, and a client-side mod was never masked off
// on a dedicated host. The side field did nothing at all.
//
// Called every frame the mod system is live and again before any reload, since
// the role changes when a session opens or closes rather than on a schedule.
void Game::syncModNetContext() {
    const bool mp   = modNetIsMultiplayer();
    const bool auth = modNetIsAuthoritative();

    ModNetRole role = ModNetRole::Standalone;
    if (mp) {
        // HostPlayer rather than Server: this build has no dedicated server
        // mode, so an authoritative copy always has somebody playing on it.
        role = auth ? ModNetRole::HostPlayer : ModNetRole::Client;
    }
    g_modHost.netRole = role;
    ModManager::get().setNetContext(mp, auth);
}

bool Game::modNetIsMultiplayer() const { return m_netHost || m_netSession; }

// THE ONE A MULTIPLAYER MOD MOST NEEDS. A mod that mutates the world wherever
// it runs desynchronises the game the moment two clients disagree; the correct
// shape is "decide on the authority, broadcast the result". Until now a mod had
// no way to tell which side it was on -- is_host answers a different question,
// because a listen-server client is not the host but IS authoritative for
// nothing, and a single-player game has no host at all yet is authoritative for
// everything.
bool Game::modNetIsAuthoritative() const {
    if (!modNetIsMultiplayer()) return true;   // single player: always
    return m_netHost != nullptr;
}

int Game::modNetPeerAt(int index) const {
    if (index < 0) return -1;
    if (m_netHost) {
        const auto& r = m_netHost->lobby().members();
        return (size_t)index < r.size() ? (int)r[(size_t)index].peerId : -1;
    }
    if (m_netSession) {
        const auto& r = m_netSession->roster();
        return (size_t)index < r.size() ? (int)r[(size_t)index].peerId : -1;
    }
    return -1;
}

// The display name, which is the only peer identity a mod gets. Notably NOT the
// psid or the account issuer: a mod has no business correlating players across
// sessions, and handing it a stable identifier would let it.
std::string Game::modNetPeerName(int index) const {
    if (index < 0) return {};
    if (m_netHost) {
        const auto& r = m_netHost->lobby().members();
        return (size_t)index < r.size() ? r[(size_t)index].name : std::string();
    }
    if (m_netSession) {
        const auto& r = m_netSession->roster();
        return (size_t)index < r.size() ? r[(size_t)index].name : std::string();
    }
    return {};
}

// Matches the cap net_send enforces. Published so a mod can chunk its own
// payloads rather than discovering the limit by having a message dropped.
int Game::modNetMaxMessageBytes() const { return 8192; }

// ──────────────────────────────────── neural (ABI 1.1) ────────────────────
//
// The decision space, by name. A mod reading neural_features gets 143 floats
// with no idea what any of them mean; what it can usefully reason about is
// WHAT THE AI CAN DO, and that is what this exposes. Enough to build an
// advisor, a decision log or an alternative AI that speaks the same vocabulary.
//
// The feature vector itself is deliberately left unnamed. The 143 slots are an
// implementation detail of buildFeatures that has changed several times and
// will change again; naming them here would publish a layout the game does not
// promise to keep, and a mod written against those names would break silently
// rather than loudly.

namespace {
const char* const kAiModuleNames[] = {"economy", "politics", "war", "navy"};

// These mirror the comments above ECON_ACTIONS and friends in AISystem.h. If an
// action is added there, add it here -- the count assertion below fails the
// build if the two lists drift apart.
const char* const kEconActionNames[] = {
    "save", "industry", "fortification", "port", "specialize",
    "build_destroyer", "build_carrier", "research_fund_up", "research_fund_down",
    "research_focus_buildings", "research_focus_army", "research_focus_navy"};
const char* const kPolActionNames[] = {
    "hold", "enact_policy", "pacify_up", "pacify_down", "cancel_policy",
    "propose_alliance", "propose_nap", "propose_guarantee",
    "enact_calming_policy", "conciliate_minority", "repress_minority",
    "propose_trade", "population_help", "population_move", "population_intern",
    "population_kill"};
const char* const kWarActionNames[] = {
    "hold", "recruit", "reinforce", "attack", "declare_war", "artillery",
    "offer_ceasefire", "stage_troops"};
const char* const kNavyActionNames[] = {
    "hold", "move_fleet", "bombard", "embark", "disembark", "scrap", "engage"};

static_assert(sizeof(kEconActionNames) / sizeof(char*) == AISystem::ECON_ACTIONS,
              "econ action names drifted from ECON_ACTIONS");
static_assert(sizeof(kPolActionNames) / sizeof(char*) == AISystem::POL_ACTIONS,
              "politics action names drifted from POL_ACTIONS");
static_assert(sizeof(kWarActionNames) / sizeof(char*) == AISystem::WAR_ACTIONS,
              "war action names drifted from WAR_ACTIONS");
static_assert(sizeof(kNavyActionNames) / sizeof(char*) == AISystem::NAVY_ACTIONS,
              "navy action names drifted from NAVY_ACTIONS");
}  // namespace

int Game::modNeuralModuleCount() const { return m_ai ? (int)AISystem::MOD_COUNT : 0; }

std::string Game::modNeuralModuleName(int m) const {
    if (!m_ai || m < 0 || m >= (int)AISystem::MOD_COUNT) return {};
    return kAiModuleNames[m];
}

int Game::modNeuralActionCount(int m) const {
    if (!m_ai) return 0;
    switch (m) {
        case AISystem::MOD_ECONOMY:  return AISystem::ECON_ACTIONS;
        case AISystem::MOD_POLITICS: return AISystem::POL_ACTIONS;
        case AISystem::MOD_WAR:      return AISystem::WAR_ACTIONS;
        case AISystem::MOD_NAVY:     return AISystem::NAVY_ACTIONS;
        default: return 0;
    }
}

std::string Game::modNeuralActionName(int m, int a) const {
    if (a < 0 || a >= modNeuralActionCount(m)) return {};
    switch (m) {
        case AISystem::MOD_ECONOMY:  return kEconActionNames[a];
        case AISystem::MOD_POLITICS: return kPolActionNames[a];
        case AISystem::MOD_WAR:      return kWarActionNames[a];
        case AISystem::MOD_NAVY:     return kNavyActionNames[a];
        default: return {};
    }
}

bool Game::modNeuralCountryIsAI(int cid) const {
    return modCountryExists(cid) && cid != m_playerCountryId;
}

long long Game::modNeuralUpdateCount() const {
    return m_ai ? (long long)m_ai->totalUpdates() : 0;
}

bool Game::modNeuralModelLoaded() const { return m_ai != nullptr; }

// ── The AI's identity, and what it has decided to be doing ──
//
// A mod reading the feature vector needs the ARCH to know whether its
// assumptions about that vector's layout still hold; a mod comparing anything
// across builds needs RULES, which moves whenever behaviour a benchmark can see
// changes. Both come from src/ai/AIVersion.h rather than from a literal here.
std::string Game::modAiVersion() const { return ai::versionString(); }
int Game::modAiArch() const { return ai::ARCH; }

// The stance is the AI's own summary of what it is trying to do with a country,
// held for several turns rather than chosen fresh each one. -1 for a country it
// does not play or has not given one to; the wire turns that into
// GEARBOX_INVALID.
int Game::modCountryStance(int cid) const {
    if (!m_ai || cid <= 0) return -1;
    return m_ai->modStanceOf(cid);
}

std::string Game::modStanceName(int index) const {
    // Never translated: these are identifiers a mod matches on, and the four of
    // them are the rows of STANCE_BIAS in the same order.
    static const char* const kStances[] = {"expand", "consolidate", "defend", "develop"};
    if (index < 0 || index >= (int)(sizeof(kStances) / sizeof(kStances[0]))) return {};
    return kStances[index];
}

int Game::modStanceCount() const { return AISystem::STANCE_COUNT; }

// ------------------------------------------------------- mod speakers ------

namespace {

// Mod audio runs through ONE stream that this file mixes into, rather than a
// raylib Sound per effect.
//
// WHY. raylib's per-stream hooks -- SetAudioStreamCallback and
// AttachAudioStreamProcessor -- both take a bare `void(*)(void*, unsigned)`
// with NO user-data pointer, so a callback cannot tell which sound it belongs
// to. One stream per sound therefore cannot have per-sound processing at all.
// One shared stream can: there is exactly one callback, it is unambiguous,
// and the mixing happens here where a filter is ordinary arithmetic.
//
// It is also the shape the rest of the audio work needs -- a music bus
// separate from effects, ducking the game's own soundtrack, and a loudness
// limiter across everything a mod plays -- none of which can exist when each
// sound is an opaque raylib Sound.
//
// THREADING. mix() runs on the audio thread. It takes the lock with try_lock
// and writes silence if it cannot get it: a missed period is an inaudible
// gap, where blocking would be a stall in the audio device. It allocates
// nothing and calls nothing that might.

constexpr int      kBusRate     = 44100;
constexpr int      kBusChannels = 2;
constexpr size_t   kMaxVoices   = 64;

// A sound a mod started. The mod id rides along so one mod cannot stop, mute
// or query another's -- the handle alone would be forgeable by counting.
struct ModVoice {
    std::string        owner;
    std::vector<float> samples;         // interleaved stereo at kBusRate
    size_t             cursor   = 0;    // next sample index to mix
    float              volume   = 1.0f; // what the mod asked for, 0..1
    bool               active   = false;
};

std::mutex                              g_voiceLock;
std::unordered_map<uint32_t, ModVoice>  g_voices;
uint32_t                                g_nextModSound = 1;

AudioStream g_bus{};
bool        g_busReady = false;

// Read on the audio thread, written once a frame by pumpModAudio. Plain
// atomics rather than a call into Audio: the singleton's accessors are not
// written for another thread, and a slider read mid-drag is not worth a lock
// held across the mixer.
std::atomic<float> g_sfxGain{1.0f};
std::atomic<float> g_masterGain{1.0f};

// What the mixer last produced, for OD_MOD_AUDIO_DEBUG=1. Written on the
// audio thread as plain atomics and PRINTED on the main thread: a printf in
// the mixer would be a diagnostic that causes the dropouts it is there to
// find. Peak is scaled by 1000 because there is no atomic<float> fetch_max.
std::atomic<unsigned> g_dbgPeakMilli{0};
std::atomic<unsigned> g_dbgVoices{0};
std::atomic<unsigned> g_dbgPeriods{0};

// The audio thread asks for `frames` stereo frames. Sum every voice, advance
// it, and mark the finished ones -- reaping happens on the main thread, since
// freeing a vector here would allocate.
void mixModBus(void* buffer, unsigned int frames) {
    float* out = static_cast<float*>(buffer);
    const size_t wanted = static_cast<size_t>(frames) * kBusChannels;

    std::unique_lock<std::mutex> lock(g_voiceLock, std::try_to_lock);
    if (!lock.owns_lock()) {
        for (size_t i = 0; i < wanted; ++i) out[i] = 0.0f;
        return;
    }

    for (size_t i = 0; i < wanted; ++i) out[i] = 0.0f;

    const float bus = g_sfxGain.load(std::memory_order_relaxed) *
                      g_masterGain.load(std::memory_order_relaxed);

    for (auto& kv : g_voices) {
        ModVoice& v = kv.second;
        if (!v.active) continue;
        const float gain = v.volume * bus;
        size_t n = wanted;
        if (v.cursor + n > v.samples.size()) n = v.samples.size() - v.cursor;
        for (size_t i = 0; i < n; ++i) out[i] += v.samples[v.cursor + i] * gain;
        v.cursor += n;
        if (v.cursor >= v.samples.size()) v.active = false;
    }

    unsigned peakMilli = 0, sounding = 0;
    for (auto& kv : g_voices) if (kv.second.active) ++sounding;
    for (size_t i = 0; i < wanted; ++i) {
        const float a = out[i] < 0.0f ? -out[i] : out[i];
        const unsigned m = (unsigned)(a * 1000.0f);
        if (m > peakMilli) peakMilli = m;
    }
    if (peakMilli > g_dbgPeakMilli.load(std::memory_order_relaxed))
        g_dbgPeakMilli.store(peakMilli, std::memory_order_relaxed);
    g_dbgVoices.store(sounding, std::memory_order_relaxed);
    g_dbgPeriods.fetch_add(1, std::memory_order_relaxed);

    // Nothing here is the limiter yet. When it lands it clamps the summed bus
    // in this spot, after every voice -- see docs/design/gearbox-audio.md.
    for (size_t i = 0; i < wanted; ++i) {
        if (out[i] > 1.0f) out[i] = 1.0f;
        else if (out[i] < -1.0f) out[i] = -1.0f;
    }
}

/** The bus is made on first use, so a game with no audio mod never has one. */
bool ensureModBus() {
    if (g_busReady) return true;
    if (Audio::s_disabled || !IsAudioDeviceReady()) return false;
    g_bus = LoadAudioStream(kBusRate, 32, kBusChannels);
    if (!IsAudioStreamValid(g_bus)) return false;
    SetAudioStreamCallback(g_bus, mixModBus);
    PlayAudioStream(g_bus);
    g_busReady = true;
    return true;
}

/** Reap finished voices, so a mod that fires and forgets does not leak. */
void modSoundsCollect() {
    std::lock_guard<std::mutex> lock(g_voiceLock);
    for (auto it = g_voices.begin(); it != g_voices.end();) {
        if (it->second.active) ++it; else it = g_voices.erase(it);
    }
}

}  // namespace

/// Frames resolved through the whole-screen pass, for OD_MOD_FX_DEBUG. A
/// counter rather than a flag: the debug line prints between frames, when the
/// flag is always false, which made it useless for the one question it was
/// added to answer.
static unsigned g_fxFrames = 0;

void Game::setModScreenEffects(bool on) {
    m_config.modScreenEffects = on;
    m_modEffects.setEnabled(on);
    m_config.save(m_configPath);
}

void Game::advanceModEffects() {
    // The setting is pushed here rather than only where it is toggled, because
    // it also arrives from the config file at startup and from a reset, and a
    // guarantee that depends on every one of those paths remembering to call
    // the setter is a guarantee that holds until somebody adds a fourth.
    // ── AND OFF WHEREVER A FRAME IS EVIDENCE ──
    //
    // The screenshot tour produces the pictures in the README and on the store
    // page, and an OJH capture produces frame times somebody compares between
    // builds. A mod that could tint either one could silently alter what a bug
    // report shows or what a benchmark measures. Both refuse effects outright,
    // and neither asks the mod's permission.
    // OD_SHOT_FX=1 keeps effects ON during the screenshot tour. The tour
    // normally refuses them -- a mod must not be able to alter a picture
    // somebody files a bug with -- but that also makes the tour the only way
    // to photograph the feature itself without a human at the keyboard, so
    // the refusal has one explicit way round it that nothing but a developer
    // can set.
    static const bool fxInShot = std::getenv("OD_SHOT_FX") != nullptr;
    m_modEffects.setEnabled(m_config.modScreenEffects);
    // ── FRAMES THAT ARE EVIDENCE ──
    //
    // Suppressed rather than disabled: suppression holds the output at neutral
    // IMMEDIATELY and leaves what the mod asked for intact, so a tour or a
    // benchmark cannot be tinted and the mod's request survives it. Disabling
    // would slew, and the first frames of a capture would still carry the
    // effect on its way out.
    //
    // (The Mod Menu used to suppress too. It is protected by draw order now --
    // see drawModsMenu -- because suppression made enabling a mod look like
    // nothing had happened, which is indistinguishable from a broken mod.)
    m_modEffects.setSuppressed((m_shotTour && !fxInShot) || m_ojhFps);
    // OD_MOD_FX_DEBUG=1 answers the only question worth asking when a screen
    // effect does nothing: WHICH link is broken. Before the early return, as
    // with the audio pump, or "no mod ever asked" and "the layer was never
    // advanced" print the same nothing.
    static const bool fxDebug = std::getenv("OD_MOD_FX_DEBUG") != nullptr;
    if (fxDebug) {
        static int n = 0;
        if (++n % 60 == 0) {
            // Every target, because "nothing is happening" is a different
            // fault on each one and the map's state says nothing about the
            // screen's.
            std::printf("[mod fx] screen=%d whole-screen frames=%u enabled=%d\n",
                        (int)m_currentScreen, g_fxFrames,
                        m_modEffects.enabled() ? 1 : 0);
            static const char* kNames[] = {"map", "panel", "screen"};
            for (uint32_t i = 0; i < (uint32_t)odeffect::Target::Count_; ++i) {
                const auto t = (odeffect::Target)i;
                std::printf("         %-6s owner=%-32s hue=%4u sat=%4u wob=%4u active=%d\n",
                            kNames[i],
                            m_modEffects.owner(t).empty() ? "-" : m_modEffects.owner(t).c_str(),
                            m_modEffects.huePermille(t),
                            m_modEffects.rendered(t, odeffect::Effect::Saturation),
                            m_modEffects.rendered(t, odeffect::Effect::Wobble),
                            m_modEffects.active(t) ? 1 : 0);
            }
            std::fflush(stdout);
        }
    }
    // One comparison in the overwhelming case: no effect mod is loaded.
    if (m_modEffects.empty()) return;
    m_modEffects.advance(GetFrameTime());
}

// ── THE WHOLE SCREEN, WHEN A MOD HOLDS THAT TARGET ──
//
// The frame is drawn into a texture and then drawn back through the one effect
// shader. Not a seam carved out of drawInner(): that function interleaves world
// drawing with panels and click handlers over two thousand lines and has no
// boundary to cut at. Capturing the WHOLE frame needs no boundary -- and it is
// what was asked for, because the interface is meant to move too.
//
// What stays out of it: everything endFrame() draws afterwards. Toasts, the
// feedback form, the mail notice, the pad cursor -- and the Mod Menu, which
// additionally suppresses every effect while it is open. The frame can be
// pushed around; the way to stop it being pushed around cannot.
void Game::beginFrameCapture() {
    if (m_fxCapturing) return;
    if (m_aiTraining || m_headless) return;
    if (!m_modEffects.active(odeffect::Target::Screen)) return;

    const int w = GetRenderWidth(), h = GetRenderHeight();
    if (w <= 0 || h <= 0) return;
    if (m_fxTarget.id == 0 || m_fxTarget.texture.width != w ||
        m_fxTarget.texture.height != h) {
        if (m_fxTarget.id != 0) UnloadRenderTexture(m_fxTarget);
        m_fxTarget = LoadRenderTexture(w, h);
        if (m_fxTarget.id == 0) return;      // the GPU refused it; draw normally
        // Bilinear, because the wobble samples between texels.
        SetTextureFilter(m_fxTarget.texture, TEXTURE_FILTER_BILINEAR);
    }

    // raylib's own macro, NOT odBeginTextureModeScaled: this is not a texture
    // the UI draws into, it is the frame itself redirected. odUi's inTexture
    // flag would stop scissor rectangles being scaled, and every clipped panel
    // in the game would clip in the wrong place.
    (BeginTextureMode)(m_fxTarget);
    ClearBackground(BLACK);
    // A render target's projection is its own pixel size, while the frame is
    // laid out in logical points. Without this the whole screen would draw
    // into the top-left quarter on any display with a scale factor.
    const float sx = (float)w / (float)std::max(1, GetScreenWidth());
    const float sy = (float)h / (float)std::max(1, GetScreenHeight());
    if (sx != 1.0f || sy != 1.0f) {
        rlMatrixMode(RL_PROJECTION);
        rlScalef(sx, sy, 1.0f);
        rlMatrixMode(RL_MODELVIEW);
    }
    odApplyScaleToProjection();   // and the player's UI scale, as on the backbuffer
    m_fxCapturing = true;
}

void Game::endFrameCapture() {
    if (!m_fxCapturing) return;
    m_fxCapturing = false;
    ++g_fxFrames;
    (EndTextureMode)();           // restores the unscaled screen projection

    // In framebuffer pixels, 1:1, because that is what the projection above is
    // now in. Negative source height: a render target is stored bottom-up.
    const float w = (float)m_fxTarget.texture.width;
    const float h = (float)m_fxTarget.texture.height;
    const bool fx = odeffect::beginPass(m_modEffects, odeffect::Target::Screen,
                                        {0.0f, 0.0f, w, h});
    DrawTexturePro(m_fxTarget.texture, {0.0f, 0.0f, w, -h}, {0.0f, 0.0f, w, h},
                   {0.0f, 0.0f}, 0.0f, WHITE);
    if (fx) odeffect::endPass();
    // Put the player's UI scale back for whatever endFrame draws on top.
    if (odUi::inFrame()) odApplyScaleToProjection();
}

void Game::pumpModAudio() {
    // The debug report comes FIRST, before the early return, or the one
    // question it exists to answer -- "is anything reaching the bus?" --
    // cannot be distinguished from "no bus was ever made".
    static const bool debug = std::getenv("OD_MOD_AUDIO_DEBUG") != nullptr;
    if (debug) {
        static int dbgFrames = 0;
        if (++dbgFrames % 60 == 0) {
            const unsigned periods = g_dbgPeriods.exchange(0, std::memory_order_relaxed);
            const unsigned peak    = g_dbgPeakMilli.exchange(0, std::memory_order_relaxed);
            size_t voices = 0;
            {
                std::lock_guard<std::mutex> lock(g_voiceLock);
                voices = g_voices.size();
            }
            std::printf("[mod audio] bus=%s voices=%zu periods=%u peak=%.3f "
                        "active-mods=%d\n",
                        g_busReady ? "yes" : "no", voices, periods, peak / 1000.0f,
                        ModManager::get().anyActive() ? 1 : 0);
            std::fflush(stdout);
        }
    }

    if (!g_busReady) return;
    Audio& a = Audio::get();
    g_sfxGain.store(a.sfxVolume(), std::memory_order_relaxed);
    g_masterGain.store(a.masterVolume(), std::memory_order_relaxed);
    modSoundsCollect();

}

void Game::unloadModSounds(const std::string& modId) {
    std::lock_guard<std::mutex> lock(g_voiceLock);
    for (auto it = g_voices.begin(); it != g_voices.end();) {
        if (!modId.empty() && it->second.owner != modId) { ++it; continue; }
        it = g_voices.erase(it);
    }
}

void Game::installModBridges() {
    ModAudioBridge audio;

    audio.play = [](const std::string& owner, const std::string& ext,
                    const std::vector<uint8_t>& bytes, float volume) -> uint32_t {
        // Silence is a valid outcome everywhere in this game: no device, or a
        // file raylib cannot decode, leaves the mod running and quiet.
        if (Audio::s_disabled || !IsAudioDeviceReady()) return 0;

        // Bound the bytes handed to the audio decoder (dr_wav / stb_vorbis / ...),
        // which runs OUTSIDE the wasm sandbox on mod-supplied input. 32 MiB is far
        // more than any UI sound needs and keeps a crafted or bomb file from
        // driving a huge allocation in the host. See SECURITY.md on the decoder
        // boundary.
        if (bytes.empty() || bytes.size() > 32u * 1024 * 1024) return 0;
        if (!ensureModBus()) return 0;

        Wave wave = LoadWaveFromMemory(ext.c_str(), bytes.data(), (int)bytes.size());
        if (!wave.data) return 0;

        // Everything on the bus is one format, so the mixer is a sum and not a
        // resampler. Done here on the main thread, once per sound, rather than
        // per period on the audio thread.
        WaveFormat(&wave, kBusRate, 32, kBusChannels);
        if (!wave.data || wave.frameCount == 0) { UnloadWave(wave); return 0; }

        ModVoice voice;
        voice.owner  = owner;
        voice.volume = volume < 0.0f ? 0.0f : (volume > 1.0f ? 1.0f : volume);
        voice.active = true;
        const size_t count = (size_t)wave.frameCount * kBusChannels;
        voice.samples.assign(static_cast<const float*>(wave.data),
                             static_cast<const float*>(wave.data) + count);
        UnloadWave(wave);

        std::lock_guard<std::mutex> lock(g_voiceLock);
        // A mod that never stops its sounds must not grow the table forever.
        for (auto it = g_voices.begin(); it != g_voices.end();) {
            if (it->second.active) ++it; else it = g_voices.erase(it);
        }
        if (g_voices.size() >= kMaxVoices) return 0;

        const uint32_t handle = g_nextModSound++;
        g_voices.emplace(handle, std::move(voice));
        return handle;
    };

    audio.stop = [](const std::string& owner, uint32_t handle) {
        std::lock_guard<std::mutex> lock(g_voiceLock);
        auto it = g_voices.find(handle);
        if (it == g_voices.end() || it->second.owner != owner) return;
        g_voices.erase(it);
    };

    audio.setVolume = [](const std::string& owner, uint32_t handle, float volume) {
        std::lock_guard<std::mutex> lock(g_voiceLock);
        auto it = g_voices.find(handle);
        if (it == g_voices.end() || it->second.owner != owner) return;
        // The player's sliders are applied in the mixer, not here: they move
        // while a sound is playing and baking them in would freeze them.
        it->second.volume = volume < 0.0f ? 0.0f : (volume > 1.0f ? 1.0f : volume);
    };

    audio.isPlaying = [](const std::string& owner, uint32_t handle) -> bool {
        std::lock_guard<std::mutex> lock(g_voiceLock);
        auto it = g_voices.find(handle);
        if (it == g_voices.end() || it->second.owner != owner) return false;
        return it->second.active;
    };

    audio.stopAll = [this](const std::string& owner) { unloadModSounds(owner); };

    modSetAudioBridge(audio);

    ModNetBridge net;

    net.send = [this](const std::string& modId, int32_t peer,
                      const std::vector<uint8_t>& payload) -> bool {
        if (m_netHost)    { m_netHost->sendModMessage(modId, peer, payload);    return true; }
        if (m_netSession) { m_netSession->sendModMessage(modId, peer, payload); return true; }
        return false;     // singleplayer: there is nobody to send to
    };

    net.recv = [this](const std::string& modId, std::vector<uint8_t>& out,
                      int32_t& from) -> bool {
        // Only this mod's messages, and in order. A mod cannot read another's,
        // which is why the queue is scanned rather than simply popped.
        for (auto it = m_mpModInbox.begin(); it != m_mpModInbox.end(); ++it) {
            if (it->modId != modId) continue;
            out.assign(it->payload.begin(), it->payload.end());
            from = (int32_t)it->peerId;
            m_mpModInbox.erase(it);
            return true;
        }
        return false;
    };

    net.peerCount = [this]() -> uint32_t {
        if (m_netHost)    return (uint32_t)m_netHost->lobby().roster().size();
        if (m_netSession) return (uint32_t)m_netSession->roster().size();
        return 0;
    };

    net.selfPeer = [this]() -> uint32_t {
        if (m_netHost)    return m_netHost->lobby().hostPeerId();
        if (m_netSession) return m_netSession->welcome().peerId;
        return 0;
    };

    net.isHost = [this]() { return m_netHost != nullptr; };
    net.isMultiplayer = [this]() { return modNetIsMultiplayer(); };

    // Core.Protected's view of the installed list. Through a bridge because
    // ModHost is the wasm boundary and does not link ModManager.
    ModListBridge list;
    list.count = []() { return (uint32_t)ModManager::get().mods().size(); };
    list.id = [](uint32_t i) -> std::string {
        const auto& all = ModManager::get().mods();
        return i < all.size() ? all[i].id : std::string();
    };
    list.name = [](uint32_t i) -> std::string {
        const auto& all = ModManager::get().mods();
        if (i >= all.size()) return {};
        // The display name, or the filename for a mod whose manifest would
        // not parse -- a mod with an unreadable manifest is still installed
        // and still worth reporting to a compatibility checker.
        return all[i].manifestValid ? all[i].manifest.name : all[i].fileName;
    };
    modSetListBridge(list);

    // Country: fields a mod adds to every country. The store is the game's;
    // the mod's id is filled in by ModHost, never by the mod.
    ModCountryBridge ctry;
    ctry.fieldAdd = [this](const std::string& mod, const std::string& n,
                           uint32_t mode, uint32_t type) {
        return m_countryFields.add(mod, n,
            mode == 1 ? odcountry::Mode::Persist : odcountry::Mode::Hollow,
            type == 1 ? odcountry::Type::Text : odcountry::Type::Number);
    };
    ctry.fieldRemove = [this](const std::string& mod, const std::string& n) {
        return m_countryFields.remove(mod, n);
    };
    ctry.fieldHas = [this](const std::string& mod, const std::string& n) {
        return m_countryFields.has(mod, n);
    };
    ctry.fieldCount = [this](const std::string& mod) {
        return (uint32_t)m_countryFields.fieldsOf(mod).size();
    };
    ctry.fieldName = [this](const std::string& mod, uint32_t i) -> std::string {
        const auto f = m_countryFields.fieldsOf(mod);
        return i < f.size() ? f[i].name : std::string();
    };
    ctry.setNumber = [this](const std::string& mod, const std::string& n,
                            uint32_t cid, double v) {
        // The country has to exist. Without this a mod could grow the store
        // one entry per garbage id, which is a memory leak a mod controls.
        if (!modCountryExists((int)cid)) return false;
        return m_countryFields.setNumber(mod, n, (int)cid, v);
    };
    ctry.getNumber = [this](const std::string& mod, const std::string& n, uint32_t cid) {
        return m_countryFields.number(mod, n, (int)cid);
    };
    ctry.setText = [this](const std::string& mod, const std::string& n,
                          uint32_t cid, const std::string& v) {
        if (!modCountryExists((int)cid)) return false;
        return m_countryFields.setText(mod, n, (int)cid, v);
    };
    ctry.getText = [this](const std::string& mod, const std::string& n, uint32_t cid) {
        return m_countryFields.text(mod, n, (int)cid);
    };
    modSetCountryBridge(ctry);

    // Scripts: commands a mod claims in the map script language.
    ModScriptBridge scr;
    scr.commandAdd = [this](const std::string& mod, const std::string& n) {
        return m_scriptCommands.add(mod, n);
    };
    scr.commandRemove = [this](const std::string& mod, const std::string& n) {
        return m_scriptCommands.remove(mod, n);
    };
    scr.commandCount = [this](const std::string& mod) {
        return (uint32_t)m_scriptCommands.commandsOf(mod).size();
    };
    scr.commandName = [this](const std::string& mod, uint32_t i) -> std::string {
        const auto c = m_scriptCommands.commandsOf(mod);
        return i < c.size() ? c[i] : std::string();
    };
    modSetScriptBridge(scr);

    // Render: tint and label. Bounded in the store, not here -- the ceiling is
    // a property of what the frame can afford, not of this wiring.
    ModRenderBridge rnd;
    rnd.tint = [this](const std::string& mod, uint32_t pid, uint32_t rgba) {
        // The province has to exist, or a mod could grow the layer one entry
        // per garbage id and the draw pass would walk them every frame.
        if (!modProvinceExists((int)pid)) return false;
        return m_modRenderLayer.setTint(mod, (int)pid, rgba);
    };
    rnd.label = [this](const std::string& mod, uint32_t pid,
                       const std::string& text, uint32_t rgba) {
        if (!modProvinceExists((int)pid)) return false;
        return m_modRenderLayer.setLabel(mod, (int)pid, text, rgba);
    };
    rnd.clear = [this](const std::string& mod) { m_modRenderLayer.clearMod(mod); };
    rnd.tintCount = [this](const std::string& mod) {
        return (uint32_t)m_modRenderLayer.tintCount(mod);
    };
    rnd.labelCount = [this](const std::string& mod) {
        return (uint32_t)m_modRenderLayer.labelCount(mod);
    };
    modSetRenderBridge(rnd);

    // Shaders: a target, an effect, and a clamped number. Everything that makes
    // this safe -- the clamp, the one-owner-per-target rule and the slew limit
    // that is the photosensitivity guarantee -- is in the layer, with the
    // reasoning. This is wiring.
    ModShaderBridge shd;
    shd.setEffect = [this](const std::string& mod, uint32_t target, uint32_t effect,
                           uint32_t permille) {
        return m_modEffects.setEffect(mod, (odeffect::Target)target,
                                      (odeffect::Effect)effect, permille);
    };
    shd.clearTarget = [this](const std::string& mod, uint32_t target) {
        m_modEffects.clearTarget(mod, (odeffect::Target)target);
    };
    shd.clearAll = [this](const std::string& mod) { m_modEffects.clearMod(mod); };
    modSetShaderBridge(shd);

    // Content: entries a mod adds to the catalogues.
    ModContentBridge con;
    con.add = [this](uint32_t kind, const std::string& mod, const std::string& id,
                     const std::string& json, uint32_t mode) {
        if (kind >= (uint32_t)odcontent::Kind::Count_) return false;
        // aiVisible is read HERE, from the definition, rather than being a
        // separate argument: it belongs with the content it describes, so a
        // mod cannot ship a definition whose visibility depends on which call
        // added it.
        bool aiVisible = false;
        try {
            const nlohmann::json j = nlohmann::json::parse(json);
            aiVisible = j.value("aiVisible", false);
        } catch (const std::exception&) {
            // Unparseable JSON is refused here rather than stored and failed
            // later: a definition that cannot be read is not content.
            return false;
        }
        const bool ok = m_modContent.add((odcontent::Kind)kind, mod, id, json,
                                         mode == 1 ? odcontent::Mode::Persist
                                                   : odcontent::Mode::Hollow,
                                         aiVisible);
        // Doctrines take effect immediately; a mod adding one mid-game should
        // not have to wait for a reload to see it.
        if (ok && (odcontent::Kind)kind == odcontent::Kind::Doctrine)
            applyModDoctrines();
        return ok;
    };
    con.remove = [this](uint32_t kind, const std::string& mod, const std::string& id) {
        if (kind >= (uint32_t)odcontent::Kind::Count_) return false;
        const bool ok = m_modContent.remove((odcontent::Kind)kind, mod, id);
        if (ok && (odcontent::Kind)kind == odcontent::Kind::Doctrine) {
            m_allPolicies.erase(
                std::remove_if(m_allPolicies.begin(), m_allPolicies.end(),
                               [&](const Policy& p) { return p.id == id; }),
                m_allPolicies.end());
        }
        return ok;
    };
    con.count = [this](uint32_t kind, const std::string& mod) {
        if (kind >= (uint32_t)odcontent::Kind::Count_) return (uint32_t)0;
        return (uint32_t)m_modContent.countOf((odcontent::Kind)kind, mod);
    };
    con.idAt = [this](uint32_t kind, const std::string& mod, uint32_t i) -> std::string {
        if (kind >= (uint32_t)odcontent::Kind::Count_) return {};
        const auto all = m_modContent.ofMod(mod);
        std::vector<std::string> ids;
        for (const auto& e : all)
            if (e.kind == (odcontent::Kind)kind) ids.push_back(e.id);
        return i < ids.size() ? ids[i] : std::string();
    };
    con.ownerOf = [this](uint32_t kind, const std::string& id) -> std::string {
        if (kind >= (uint32_t)odcontent::Kind::Count_) return {};
        return m_modContent.ownerOf((odcontent::Kind)kind, id);
    };
    modSetContentBridge(con);

    modSetNetBridge(net);

    // ── UI ── the three things the mod host cannot do without raylib ──────────
    ModUiBridge ui;

    // MeasureText and DrawText are the same odText pair (i18n/Text.h), so a
    // mod centring a string gets the width the game will actually draw.
    ui.measureText = [](const std::string& t, int size) -> uint32_t {
        return (uint32_t)MeasureText(t.c_str(), size);
    };

    // 0x00RRGGBB. Reports the PLAYER's colour, not another mod's override, so a
    // mod building a palette around it harmonises with what the player chose
    // rather than with whatever mod happened to load first.
    ui.themeAccent = [this]() -> uint32_t {
        return (uint32_t)(m_config.accentColor & 0x00FFFFFF);
    };

    // Into accentOverride, which Config::save() does not write. See the note
    // there: the accent is read at over a hundred sites, so this restyles the
    // whole interface, and it must not be able to outlive the mod that set it.
    ui.setThemeAccent = [this](uint32_t rgb) {
        m_config.accentOverride = (int)(rgb & 0x00FFFFFF);
    };

    modSetUiBridge(ui);
}

// ------------------------------------------------------------- setup ------

void Game::initModSystem() {
    if (!g_access) g_access = new GameModAccess(this);
    g_modGame = g_access;
    g_modHost.game = this;
    g_modHost.headless = m_aiTraining;
    g_modHost.screenW = (uint32_t)m_screenW;
    g_modHost.screenH = (uint32_t)m_screenH;

    syncModNetContext();

    // Headless training never opens the mod menu, which is the only load path,
    // so it never scans for mods either.
    if (m_aiTraining) return;
    installModBridges();
    ModManager::get().init(m_dataDir + "mods", m_dataDir + "mods.json");
}

void Game::clearModThumbnails() {
    for (auto& kv : m_modThumbs)
        if (kv.second.id) UnloadTexture(kv.second);
    m_modThumbs.clear();
}

// ------------------------------------------------------- mod panels -------

void Game::drawModPanels() {
    if (m_aiTraining) return;
    ModUI& ui = ModUI::get();
    if (ui.panels().empty()) return;

    g_modHost.screenW = (uint32_t)m_screenW;
    g_modHost.screenH = (uint32_t)m_screenH;

    // Panels live in a column down the right edge. The host owns the geometry;
    // the mod only ever sees its own width and height.
    const float panelW = 300.0f;
    float x = (float)m_screenW - panelW - 16.0f;
    float y = 110.0f;

    Vector2 mouse = getMouse();
    bool clicked = IsMouseButtonPressed(MOUSE_LEFT_BUTTON);

    ui.clearCommands();
    for (auto& p : ui.panels()) {
        if (!p.visible) continue;
        float h = (float)std::max<uint32_t>(60u, p.minH);
        if (y + h > (float)m_screenH - 16.0f) { p.visible = false; continue; }
        p.x = x; p.y = y; p.w = panelW; p.h = h;

        p.mouseInside = mouse.x >= x && mouse.x < x + panelW &&
                        mouse.y >= y && mouse.y < y + h;
        p.mouseX = mouse.x - x;
        p.mouseY = mouse.y - y;
        p.clickPending = p.mouseInside && clicked;

        y += h + 10.0f;
    }

    syncModNetContext();

    // A mod's accent override lasts exactly as long as a mod is running. Nothing
    // else takes it back: the mod that set it may have been disabled, replaced
    // or failed to load since, and none of those paths knows about Config.
    // Checked here because this runs every frame the mod system is live.
    if (m_config.accentOverride >= 0 && !ModManager::get().anyActive())
        m_config.accentOverride = -1;

    // Mods emit their draw commands here.
    ModManager::get().drawPanels();

    Color accent = hexToColor(m_config.accent());
    for (auto& p : ui.panels()) {
        if (!p.visible) continue;
        Rectangle r{p.x, p.y, p.w, p.h};
        // ── A MOD'S EFFECT ON ITS OWN PANEL ──
        //
        // The safest of the targets, and worth having for its own sake: a panel
        // is already scissor-clipped to its rectangle below, so an effect bound
        // here cannot reach a pixel outside it whatever it computes.
        //
        // The frame and the mod's own drawing are inside the pass; the TITLE is
        // not. A mod may make its panel look like a damaged readout and still
        // cannot make its own name unreadable, which is what a player uses to
        // work out which mod to switch off.
        const bool fx = odeffect::beginPass(m_modEffects, odeffect::Target::Panel, r);
        DrawRectangleRounded(r, 0.06f, 8, Color{15, 15, 25, 230});
        DrawRectangleRoundedLines(r, 0.06f, 8, Color{60, 60, 90, 200});

        // Everything the mod drew is clipped to its own rectangle. Coordinates
        // are translated here, so a negative or huge coordinate from a mod
        // cannot land outside this box.
        int cy = (int)p.y + 26;
        BeginScissorMode((int)p.x + 2, cy, (int)p.w - 4, (int)(p.h - 28));
        for (const auto& c : p.cmds) {
            float cx = p.x + (float)c.x;
            float cyy = (float)cy + (float)c.y;
            if (c.kind == ModDrawCmd::Rect) {
                DrawRectangle((int)cx, (int)cyy, c.w, c.h, colorFromRGBA(c.rgba));
            } else if (c.kind == ModDrawCmd::Text) {
                DrawText(c.text.c_str(), (int)cx, (int)cyy, c.fontSize,
                               colorFromRGBA(c.rgba));
            } else if (c.kind == ModDrawCmd::Line) {
                DrawLineEx({cx, cyy}, {p.x + (float)c.x2, (float)cy + (float)c.y2},
                           c.thickness, colorFromRGBA(c.rgba));
            } else if (c.kind == ModDrawCmd::Circle) {
                DrawCircle((int)cx, (int)cyy, c.radius, colorFromRGBA(c.rgba));
            } else if (c.kind == ModDrawCmd::Image) {
                const Texture2D* t = modImage(p.ownerId, c.text);
                if (t) {
                    Rectangle src{0, 0, (float)t->width, (float)t->height};
                    Rectangle dst{cx, cyy,
                                  c.w > 0 ? (float)c.w : (float)t->width,
                                  c.h > 0 ? (float)c.h : (float)t->height};
                    DrawTexturePro(*t, src, dst, {0, 0}, 0.0f, colorFromRGBA(c.rgba));
                }
            } else {
                Rectangle b{cx, cyy, (float)c.w, (float)c.h};
                DrawRectangleRounded(b, 0.2f, 6,
                                     c.hovered ? Color{70, 80, 110, 255}
                                               : Color{40, 45, 65, 255});
                DrawRectangleRoundedLines(b, 0.2f, 6, Color{90, 95, 125, 255});
                int tw = MeasureText(c.text.c_str(), 13);
                DrawText(c.text.c_str(), (int)(cx + (c.w - tw) / 2), (int)(cyy + (c.h - 13) / 2), 13, WHITE);
            }
        }
        EndScissorMode();
        if (fx) odeffect::endPass();
        // Last and outside the pass, so a mod cannot make its own name
        // illegible -- see the note above.
        DrawText(p.title.c_str(), (int)p.x + 10, (int)p.y + 6, 14, accent);
    }
}

// --------------------------------------------------------- mod menu ------

// Where mods are found. ONE constant, because the draw and the click both need
// it and two literals are two things to keep in step.
//
// It opens a PAGE, and that is the whole design rather than a limitation: the
// game never downloads or installs a mod (see ModUpdates.h, "LOOKS, NEVER
// TOUCHES"), so the directory is somewhere to look, and a player fetches the
// file and adds it the same way they add any other. What was missing until now
// was not a download button -- it was any way at all to learn the directory
// exists without being told out of band.
static const char* kModDirectoryUrl = "https://opendoctrines.pages.dev/mods";

void Game::drawModsMenu() {
    // The theme's "mods" screen if it has one (Classic: the game's own drawing,
    // below, over the whole window); else exactly that, directly.
    if (drawThemedScreen("mods")) return;
    drawMenuBackground(true);
    drawModsMenuBody();
}

void Game::drawModsMenuBody() {
    // ── THE MOD MENU IS PROTECTED BY DRAW ORDER, NOT BY A SWITCH ──
    //
    // Resolving the frame capture HERE means the scrolling background behind
    // this screen carries whatever effect is live -- so a player who has just
    // enabled a screen mod can see that it works without leaving the menu --
    // while every control below this line is drawn straight to the screen and
    // cannot be touched by it.
    //
    // This replaces suppressing effects outright while the menu is open. That
    // worked, but it meant enabling a mod appeared to do nothing until you had
    // left the screen, which reads exactly like a broken mod. The guarantee is
    // the same one either way and this is the original form of it: the
    // interface composites on top, after the effect.
    endFrameCapture();
    Color accent = hexToColor(m_config.accent());
    ModManager& mm = ModManager::get();
    auto& mods = mm.mods();
    Vector2 mouse = getMouse();

    const char* title = "Mods";
    DrawText(title, m_screenW / 2 - MeasureText(title, 48) / 2, 40, 48, accent);

    // Runtime line: says plainly when this build cannot run mods at all.
    {
        // The backend's NAME is a product name ("WAMR", "browser
        // WebAssembly") and stays as it is; the word in front of it is a word.
        std::string line = TextFormat(T("Runtime: %s"),
                                      ModRuntime::get().backendName());
        Color c = ModRuntime::get().available() ? Color{150, 150, 165, 255}
                                                : Color{220, 120, 100, 255};
        if (!ModRuntime::get().available())
            line += "  —  mods cannot run in this build";
        DrawText(line.c_str(), m_screenW / 2 - MeasureText(line.c_str(), 16) / 2, 96, 16, c);
    }

    const int startY = 130;
    const int itemH = 92;
    const int bottomBar = 70;
    int maxVisible = std::max(1, (m_screenH - startY - bottomBar) / itemH);
    int maxScroll = std::max(0, (int)mods.size() - maxVisible);
    m_modScroll = std::clamp(m_modScroll, 0, maxScroll);

    if (mods.empty()) {
        const char* none = "No mods installed";
        DrawText(none, m_screenW / 2 - MeasureText(none, 22) / 2, startY + 40, 22,
                 Color{140, 140, 150, 255});
        const char* hint = "Drag a .odmod file onto this window, or use Add from computer";
        DrawText(hint, m_screenW / 2 - MeasureText(hint, 15) / 2, startY + 76, 15,
                 Color{110, 110, 120, 255});
        // The emptiest screen is where somebody most needs to know there is
        // somewhere to look, so the pointer goes here as well as in the bar.
        const char* where = T("Find mods online opens the mod directory in your browser");
        DrawText(where, m_screenW / 2 - MeasureText(where, 15) / 2, startY + 100, 15,
                 Color{110, 110, 120, 255});
    }

    for (int i = 0; i < (int)mods.size(); ++i) {
        int y = startY + (i - m_modScroll) * itemH;
        if (y + itemH < 0 || y > m_screenH - bottomBar) continue;
        ModEntry& e = mods[i];

        bool selected = (i == m_modIndex);
        Rectangle row{40.0f, (float)y, (float)m_screenW - 80.0f, (float)itemH - 8};
        bool hovered = CheckCollisionPointRec(mouse, row);

        Color bg{255, 255, 255, 8};
        if (e.state == ModState::PendingReload) bg = ColorAlpha(accent, 0.16f);
        else if (e.state == ModState::Failed)   bg = Color{120, 40, 40, 60};
        else if (selected)                      bg = Color{60, 70, 100, 60};
        else if (hovered)                       bg = Color{255, 255, 255, 18};
        if (odTheme::chromeLedger()) {
            // Ruled rows: the gap closed, the borders overlapping into one line.
            const Rectangle ruled{row.x, row.y, row.width, (float)itemH + 1};
            if (bg.a > 10) DrawRectangleRec(ruled, bg);
            DrawRectangleLinesEx(ruled, 1, (selected || e.state == ModState::PendingReload) ? accent
                                           : hovered ? Color{200, 210, 224, 255} : Color{46, 53, 66, 255});
        } else {
        DrawRectangleRounded(row, 0.08f, 8, bg);
        if (e.state == ModState::PendingReload)
            DrawRectangleRoundedLines(row, 0.08f, 8, accent);
        }

        // Thumbnail, decoded lazily and cached until the list is rescanned.
        float tx = row.x + 10, ty = row.y + 10;
        float thumb = (float)itemH - 28;
        if (!e.thumbnailPng.empty()) {
            auto it = m_modThumbs.find(e.id);
            if (it == m_modThumbs.end()) {
                Image img = LoadImageFromMemory(".png", e.thumbnailPng.data(),
                                                (int)e.thumbnailPng.size());
                Texture2D tex{};
                if (img.data) { tex = LoadTextureFromImage(img); UnloadImage(img); }
                it = m_modThumbs.emplace(e.id, tex).first;
            }
            if (it->second.id)
                DrawTexturePro(it->second,
                               Rectangle{0, 0, (float)it->second.width, (float)it->second.height},
                               Rectangle{tx, ty, thumb, thumb}, Vector2{0, 0}, 0.0f, WHITE);
            else
                DrawRectangleRounded({tx, ty, thumb, thumb}, 0.1f, 6, Color{40, 40, 55, 255});
        } else {
            DrawRectangleRounded({tx, ty, thumb, thumb}, 0.1f, 6, Color{40, 40, 55, 255});
        }

        float textX = tx + thumb + 14;
        std::string name = e.manifestValid ? e.manifest.name : e.fileName;
        DrawText(name.c_str(), (int)textX, (int)row.y + 10, 22,
                       e.state == ModState::Failed ? Color{230, 150, 140, 255} : WHITE);

        std::string sub;
        if (e.manifestValid) {
            sub = "v" + e.manifest.version;
            if (!e.manifest.authors.empty()) sub += "  ·  " + e.manifest.authors[0];
            sub += "  ·  " + modModuleMaskToString(e.grants);
        } else {
            sub = e.fileName;
        }
        DrawText(sub.c_str(), (int)textX, (int)row.y + 38, 13, Color{155, 155, 168, 255});

        std::string status = modStateName(e.state);
        if (e.state == ModState::PendingReload)
            status = "Needs reload to take effect";
        if (!e.diagnostic.empty()) status += " — " + e.diagnostic;
        else if (!e.warnings.empty()) status += " — " + e.warnings[0];
        Color sc = Color{130, 200, 140, 255};
        if (e.state == ModState::PendingReload) sc = accent;
        else if (e.state == ModState::Failed)   sc = Color{225, 110, 100, 255};
        else if (e.state == ModState::Disabled) sc = Color{130, 130, 140, 255};
        if (status.size() > 96) status.resize(96);
        DrawText(status.c_str(), (int)textX, (int)row.y + 58, 13, sc);

        // Badges, left to right after the status line. A conflict the host
        // OBSERVED is shown even while the mod runs: it is not grounds to
        // disable a mod mid-game, but the player should still be told which two
        // mods are fighting and over what.
        int badgeX = (int)textX + MeasureText(status.c_str(), 13) + 12;
        auto badge = [&](const char* label, Color fg, Color bg) {
            int w = MeasureText(label, 12) + 14;
            Rectangle b{(float)badgeX, (float)row.y + 55, (float)w, 19.0f};
            DrawRectangleRounded(b, 0.4f, 6, bg);
            DrawText(label, badgeX + 7, (int)row.y + 58, 12, fg);
            badgeX += w + 6;
            return b;
        };

        if (e.manifestValid && ModConflicts::get().anyFor(e.id))
            badge("conflict", Color{255, 200, 130, 255}, Color{90, 60, 25, 220});

        // "Can be updated" only ever appears when the player opted in AND the
        // author's page reported a genuinely higher version.
        if (e.manifestValid) {
            if (const auto* up = ModUpdates::get().infoFor(e.id)) {
                if (up->newer) {
                    Rectangle b = badge("Can be updated",
                                        Color{140, 220, 255, 255},
                                        Color{25, 60, 90, 230});
                    if (CheckCollisionPointRec(mouse, b)) {
                        DrawRectangleRoundedLines(b, 0.4f, 6, Color{140, 220, 255, 200});
                        // The click is handled in updateModsMenu; drawing only
                        // marks it. Opening a browser is as far as this goes --
                        // the game never downloads or installs a mod.
                    }
                }
            }
        }

        // Right-anchored controls, laid out right to left.
        const int btn = 30;
        int bx = (int)(row.x + row.width) - 12 - btn;
        int by = (int)row.y + (itemH - 8 - btn) / 2;
        auto drawBtn = [&](const char* glyph, Color tint) {
            Rectangle b{(float)bx, (float)by, (float)btn, (float)btn};
            bool bh = CheckCollisionPointRec(mouse, b);
            DrawRectangleRounded(b, 0.25f, 6, bh ? Color{70, 75, 100, 255}
                                                 : Color{35, 38, 55, 220});
            int gw = MeasureText(glyph, 15);
            DrawText(glyph, bx + (btn - gw) / 2, by + (btn - 15) / 2, 15, tint);
            bx -= btn + 8;
        };
        drawBtn("X", Color{225, 120, 110, 255});      // delete
        drawBtn("R", Color{200, 200, 210, 255});      // reload this mod
        drawBtn("A", Color{200, 200, 210, 255});      // advanced
        // Enable toggle
        {
            Rectangle b{(float)bx - 34, (float)by, 64.0f, (float)btn};
            bool bh = CheckCollisionPointRec(mouse, b);
            bool on = e.enabled;
            DrawRectangleRounded(b, 0.35f, 8,
                                 on ? ColorAlpha(accent, bh ? 0.9f : 0.7f)
                                    : (bh ? Color{70, 75, 100, 255} : Color{35, 38, 55, 220}));
            const char* t = on ? "ON" : "OFF";
            int tw = MeasureText(t, 14);
            DrawText(t, (int)b.x + (int)(b.width - tw) / 2, (int)b.y + 8, 14,
                     on ? Color{20, 20, 25, 255} : Color{190, 190, 200, 255});
        }
    }

    // Bottom bar
    int by = m_screenH - 52;
    auto bar = [&](const char* label, int x, int w, Color tint) {
        Rectangle b{(float)x, (float)by, (float)w, 36.0f};
        bool bh = CheckCollisionPointRec(mouse, b);
        DrawRectangleRounded(b, 0.25f, 8, bh ? Color{70, 75, 100, 255} : Color{30, 33, 48, 220});
        DrawRectangleRoundedLines(b, 0.25f, 8, Color{70, 70, 100, 180});
        // One place, like every other label helper: the three bars below pass
        // a literal and it is looked up here.
        const char* shown = T(label);
        int tw = MeasureText(shown, 16);
        DrawText(shown, x + (w - tw) / 2, by + 10, 16, tint);
    };
    bar("Add from computer", 40, 200, WHITE);
    bar("Reload modloader", 250, 190, WHITE);
    bar("Find mods online", 450, 180, WHITE);
    bar("Back", m_screenW - 140, 100, WHITE);

    if (m_modFeedbackTimer > 0.0f) {
        int tw = MeasureText(m_modFeedback.c_str(), 16);
        DrawText(m_modFeedback.c_str(), m_screenW / 2 - tw / 2, by - 28, 16,
                 ColorAlpha(accent, std::min(1.0f, m_modFeedbackTimer)));
    }

    if (m_modAdvancedFor >= 0) drawModAdvanced();
    if (m_modDeleteFor >= 0)   drawModDeleteConfirm();
    if (m_modAiWarnFor >= 0)   drawModAiWarning();
    if (m_modReloading)        drawModReloadingOverlay();
}

// Permissions rows, laid out once for both the draw and the hit test.
//
// COLUMNS, NOT A TALLER BOX, and the box is measured rather than written down.
// One column at 34px was fine for the ten this panel used to hardcode; Gearbox
// 1.1 took the list to twenty-two and it went to two columns in a 520x600 box.
// Both of those numbers were then LITERALS, in two places each -- the draw and
// the hit test -- and the list kept growing underneath them. By thirty
// capabilities the last rows were drawing through the reload note, and the
// thirty-first (Shaders) landed under the Close button: visible, and
// impossible to click. A capability a player cannot grant is not a capability.
//
// So nothing here is a constant that has to be revisited. The column count
// grows when the rows would be too tall, the box is as wide as its columns and
// as tall as its contents, and the draw and the hit test ask the same struct.
// The list can double again without anyone touching this.
struct PermLayout {
    int x, y, w;
    static constexpr int kRowH = 30;
    // 80 before Core.Protected's warning needed two lines above the rows.
    static constexpr int kTop = 104;
    static constexpr int kColW = 240;        // a label and its toggle, comfortably
    static constexpr int kMaxRowsH = 420;    // past this, add a column instead
    static constexpr int kConflictsH = 134;  // heading plus the three rows it caps at
    static constexpr int kFooterH = 80;      // the reload note and Close

    static int count() { return (int)modAllModuleBits().size(); }
    static int cols() {
        int c = 2;
        while (c < 4 && ((count() + c - 1) / c) * kRowH > kMaxRowsH) ++c;
        return c;
    }
    static int rows() { return (count() + cols() - 1) / cols(); }
    /// The whole popup, so the draw and the hit test cannot disagree about it.
    static int boxW() { return 40 + cols() * kColW; }
    static int boxH() { return kTop + rows() * kRowH + kConflictsH + kFooterH; }

    int colW() const { return (w - 40) / cols(); }
    Rectangle toggle(int i) const {
        const int col = i / rows(), row = i % rows();
        const int cx = x + 20 + col * colW();
        return {(float)(cx + colW() - 78), (float)(y + kTop + row * kRowH), 60.0f, 24.0f};
    }
    int labelX(int i) const { return x + 24 + (i / rows()) * colW(); }
    int height() const { return kTop + rows() * kRowH; }
};

void Game::drawModAdvanced() {
    auto& mods = ModManager::get().mods();
    if (m_modAdvancedFor >= (int)mods.size()) { m_modAdvancedFor = -1; return; }
    ModEntry& e = mods[m_modAdvancedFor];
    Color accent = hexToColor(m_config.accent());
    Vector2 mouse = getMouse();

    DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, 170});
    // MEASURED, not written down -- see PermLayout. The hit test asks the same
    // two functions, so there is no pair of literals to keep in step.
    const int w = PermLayout::boxW(), h = PermLayout::boxH();
    int x = m_screenW / 2 - w / 2, y = m_screenH / 2 - h / 2;
    if (y < 10) y = 10;   // a short window crops the bottom, never the title
    DrawRectangleRounded({(float)x, (float)y, (float)w, (float)h}, 0.05f, 10,
                         Color{20, 20, 32, 245});
    DrawRectangleRoundedLines({(float)x, (float)y, (float)w, (float)h}, 0.05f, 10,
                              Color{70, 70, 100, 220});

    std::string t = "Permissions — " + (e.manifestValid ? e.manifest.name : e.fileName);
    DrawText(t.c_str(), x + 24, y + 20, 22, accent);
    DrawText(T("Only what the mod requested can be granted."), x + 24, y + 50, 13,
             Color{150, 150, 160, 255});

    // ── THE ONE CAPABILITY THAT IS ABOUT THE MACHINE ──
    //
    // Said out loud, above the list, rather than left as one more row the eye
    // slides over. Everything else a mod can ask for is about the GAME; this
    // one reports how much memory the program is using, how large it is on
    // disk, and what else is installed. A player deciding whether to grant it
    // should be told that before they look at twenty-three toggles.
    if ((e.manifest.modules & MODULE_CORE_PROTECTED) != 0) {
        DrawText(T("This mod asks to see the program itself — its memory use, its"),
                 x + 24, y + 66, 13, Color{235, 185, 95, 255});
        DrawText(T("size on disk, and which other mods you have installed."),
                 x + 24, y + 80, 13, Color{235, 185, 95, 255});
    }

    // Every capability the build knows about, so one added to kModules cannot
    // end up granted-but-unrevocable because an array here was not updated.
    const PermLayout pl{x, y, w};
    const auto& bits = modAllModuleBits();
    for (int i = 0; i < (int)bits.size(); i++) {
        const uint64_t bit = bits[(size_t)i];
        bool requested = (e.manifest.modules & bit) != 0;
        bool granted = (e.grants & bit) != 0 || bit == MODULE_CORE;
        std::string label = modModuleMaskToString(bit);

        Rectangle b = pl.toggle(i);
        Color labelCol = requested ? WHITE : Color{95, 95, 105, 255};
        DrawText(label.c_str(), pl.labelX(i), (int)b.y + 5, 14, labelCol);

        bool locked = !requested || bit == MODULE_CORE;
        bool bh = !locked && CheckCollisionPointRec(mouse, b);
        const char* st = locked ? (requested ? "ALWAYS" : "—") : (granted ? "ON" : "OFF");
        Color bc = locked ? Color{40, 42, 55, 200}
                          : (granted ? ColorAlpha(accent, bh ? 0.9f : 0.7f)
                                     : (bh ? Color{70, 75, 100, 255} : Color{35, 38, 55, 220}));
        DrawRectangleRounded(b, 0.35f, 8, bc);
        int tw = MeasureText(st, 12);
        DrawText(st, (int)b.x + (int)(b.width - tw) / 2, (int)b.y + 6, 12,
                 (granted && !locked) ? Color{20, 20, 25, 255} : Color{180, 180, 190, 255});
    }
    int ry = y + pl.height();

    // --- conflicts ------------------------------------------------------------
    // Listed per PAIR, because that is what a conflict is and what an override
    // applies to. Declared conflicts (the author knew) and observed ones (the
    // host watched two mods fight over the same value) are shown together --
    // the user cares that these two disagree, not how we found out.
    ry += 6;
    DrawLine(x + 24, ry, x + w - 24, ry, Color{60, 60, 80, 200});
    ry += 12;
    DrawText("Conflicts", x + 28, ry, 16, accent);
    ry += 26;

    int shown = 0;
    if (e.manifestValid) {
        auto& mmRef = ModManager::get();
        for (auto& other : mmRef.mods()) {
            if (!other.manifestValid || other.id == e.id) continue;

            bool declared = false;
            for (const auto& c : e.manifest.conflicts)
                if (c.id == other.id) declared = true;
            for (const auto& c : other.manifest.conflicts)
                if (c.id == e.id) declared = true;

            bool observed = false;
            for (const auto& cl : ModConflicts::get().clashes())
                if ((cl.modA == e.id && cl.modB == other.id) ||
                    (cl.modB == e.id && cl.modA == other.id)) observed = true;

            if (!declared && !observed) continue;
            if (shown >= 3) break;              // the panel is not a log viewer

            bool bridgedPair = mmRef.bridged(e.id, other.id);
            bool overridden = e.overridesConflictWith(other.id) ||
                              other.overridesConflictWith(e.id);

            std::string label = other.manifest.name;
            if (label.size() > 26) label.resize(26);
            label += declared ? "  (declared)" : "  (observed)";
            DrawText(label.c_str(), x + 28, ry + 5, 14,
                           bridgedPair || overridden ? Color{150, 150, 160, 255}
                                                     : Color{255, 200, 130, 255});

            Rectangle b{(float)(x + w - 150), (float)ry, 112.0f, 24.0f};
            const char* st = bridgedPair ? "BRIDGED"
                                         : (overridden ? "ALLOWED" : "BLOCKED");
            bool bh = !bridgedPair && CheckCollisionPointRec(mouse, b);
            DrawRectangleRounded(b, 0.35f, 8,
                bridgedPair ? Color{40, 42, 55, 200}
                            : (overridden ? ColorAlpha(accent, bh ? 0.9f : 0.7f)
                                          : (bh ? Color{70, 75, 100, 255}
                                                : Color{35, 38, 55, 220})));
            int tw2 = MeasureText(st, 12);
            DrawText(st, (int)b.x + (int)(b.width - tw2) / 2, (int)b.y + 6, 12,
                     (overridden && !bridgedPair) ? Color{20, 20, 25, 255}
                                                  : Color{180, 180, 190, 255});
            ry += 30;
            shown++;
        }
    }
    if (shown == 0) {
        DrawText(T("None with the mods you have enabled."), x + 28, ry, 13,
                 Color{130, 130, 140, 255});
    }

    const char* note = "Changing permissions requires a reload.";
    DrawText(note, x + 24, y + h - 66, 13, Color{150, 150, 160, 255});

    Rectangle close{(float)(x + w - 120), (float)(y + h - 46), 96.0f, 32.0f};
    bool ch = CheckCollisionPointRec(mouse, close);
    DrawRectangleRounded(close, 0.25f, 8, ch ? Color{70, 75, 100, 255} : Color{35, 38, 55, 220});
    DrawText(T("Close"), (int)close.x + 24, (int)close.y + 8, 16, WHITE);
}

void Game::drawModDeleteConfirm() {
    auto& mods = ModManager::get().mods();
    if (m_modDeleteFor >= (int)mods.size()) { m_modDeleteFor = -1; return; }
    ModEntry& e = mods[m_modDeleteFor];
    Vector2 mouse = getMouse();

    DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, 170});
    int w = 460, h = 180;
    int x = m_screenW / 2 - w / 2, y = m_screenH / 2 - h / 2;
    DrawRectangleRounded({(float)x, (float)y, (float)w, (float)h}, 0.06f, 10,
                         Color{20, 20, 32, 245});
    DrawRectangleRoundedLines({(float)x, (float)y, (float)w, (float)h}, 0.06f, 10,
                              Color{70, 70, 100, 220});
    DrawText(T("Delete this mod?"), x + 24, y + 22, 22, WHITE);
    DrawText((e.manifestValid ? e.manifest.name : e.fileName).c_str(), x + 24, y + 58, 15,
                   Color{190, 190, 200, 255});
    DrawText(T("The .odmod file is removed from disk."), x + 24, y + 82, 13,
             Color{150, 150, 160, 255});

    Rectangle del{(float)(x + w - 220), (float)(y + h - 52), 96.0f, 34.0f};
    Rectangle can{(float)(x + w - 114), (float)(y + h - 52), 96.0f, 34.0f};
    DrawRectangleRounded(del, 0.25f, 8,
                         CheckCollisionPointRec(mouse, del) ? Color{200, 60, 60, 255}
                                                            : Color{150, 45, 45, 230});
    DrawRectangleRounded(can, 0.25f, 8,
                         CheckCollisionPointRec(mouse, can) ? Color{70, 75, 100, 255}
                                                            : Color{35, 38, 55, 220});
    DrawText(T("Delete"), (int)del.x + 20, (int)del.y + 9, 16, WHITE);
    DrawText(T("Cancel"), (int)can.x + 20, (int)can.y + 9, 16, WHITE);
}

void Game::drawModAiWarning() {
    Vector2 mouse = getMouse();
    DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, 180});
    int w = 560, h = 230;
    int x = m_screenW / 2 - w / 2, y = m_screenH / 2 - h / 2;
    DrawRectangleRounded({(float)x, (float)y, (float)w, (float)h}, 0.06f, 10,
                         Color{26, 20, 20, 248});
    DrawRectangleRoundedLines({(float)x, (float)y, (float)w, (float)h}, 0.06f, 10,
                              Color{170, 90, 80, 220});

    DrawText(T("AI Learning is on"), x + 24, y + 22, 24, Color{240, 170, 150, 255});
    DrawText(T("Mods can change what the AI sees and how turns resolve."), x + 24, y + 62, 15,
             Color{205, 205, 215, 255});
    odText::drawWrapped(
        T("Training with a mod loaded silently corrupts the model in data/ai/model.bin — and the damage is invisible until it is done."),
        x + 24, y + 84, w - 48, 15, Color{205, 205, 215, 255});

    Rectangle off{(float)(x + 24), (float)(y + h - 58), 250.0f, 36.0f};
    Rectangle can{(float)(x + w - 130), (float)(y + h - 58), 106.0f, 36.0f};
    DrawRectangleRounded(off, 0.25f, 8,
                         CheckCollisionPointRec(mouse, off) ? Color{70, 90, 70, 255}
                                                            : Color{40, 60, 45, 230});
    DrawRectangleRounded(can, 0.25f, 8,
                         CheckCollisionPointRec(mouse, can) ? Color{70, 75, 100, 255}
                                                            : Color{35, 38, 55, 220});
    // Completed from "Turn off AI Learning and enable", which stopped mid
    // sentence: it is a button, the player reads it before pressing it, and
    // there is no second line for it to run onto.
    DrawText(T("Turn off AI Learning and enable mods"), (int)off.x + 14, (int)off.y + 10, 15, WHITE);
    DrawText(T("Cancel"), (int)can.x + 24, (int)can.y + 10, 16, WHITE);
}

void Game::drawModReloadingOverlay() {
    DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, 200});
    const char* t = "Reloading mods...";
    DrawText(t, m_screenW / 2 - MeasureText(t, 28) / 2, m_screenH / 2 - 14, 28,
             hexToColor(m_config.accent()));
}

// ------------------------------------------------------- mod menu input ---

void Game::updateModsMenu() {
    // Where the theme drew this screen's body: clicks are relative to it.
    MenuInputScope inBody(this, "mods", "mods_body");
    if (!inBody.live) {
        // A theme that hid the body must not strand the player on the screen.
        if (IsKeyPressed(KEY_ESCAPE)) runMenuAction("back");
        return;
    }
    // The directory refreshes itself while it is open, and owns the input
    // while it is up -- the list behind it must not also answer a click.
    pumpModDir();
    if (m_modDirPage) {
        if (IsKeyPressed(KEY_ESCAPE)) m_modDirPage = false;
        return;
    }
    // One round of update checks per visit to this menu, and only ever with the
    // player's opt-in. checkAll() is a no-op when the setting is off and when a
    // round is already in flight, so this cannot turn into per-frame traffic.
    if (!m_modUpdatesAsked) {
        m_modUpdatesAsked = true;
        ModUpdates::get().checkAll(ModManager::get(), m_config.modUpdateChecks);
    }

    ModManager& mm = ModManager::get();
    // A world being loaded is what makes activation deferred: joining a game
    // already in progress would make turn order depend on when the user
    // happened to click.
    // getWidth(), not getImage().data: a world loaded with Risky RAM has no
    // image, but the compact raster still sets the dimensions, so this stays a
    // correct "a world is loaded" test either way.
    mm.setInGame(m_renderer != nullptr && m_provinces.getWidth() > 0);

    // mod_load runs from this screen, and it is the first thing a mod calls
    // gearbox_env from, so the reported screen size has to be current here --
    // initModSystem runs before the window size is known.
    g_modHost.screenW = (uint32_t)m_screenW;
    g_modHost.screenH = (uint32_t)m_screenH;

    auto& mods = mm.mods();
    Vector2 mouse = getMouse();
    bool click = IsMouseButtonPressed(MOUSE_LEFT_BUTTON);

    if (m_modFeedbackTimer > 0.0f) m_modFeedbackTimer -= GetFrameTime();

    // A reload draws one frame of its overlay before doing the work, so the
    // user sees the loading screen rather than a frozen frame.
    if (m_modReloading) {
        if (m_modReloadFrames++ > 0) {
            syncModNetContext();   // setNetContext must precede reloadAll
            mm.reloadAll();
            clearModThumbnails();
            m_modReloading = false;
            m_modFeedback = T("Modloader reloaded");
            m_modFeedbackTimer = 2.0f;
        }
        return;
    }

    // Drag-and-drop is the portable import path, and the only one on web.
    if (IsFileDropped()) {
        FilePathList dropped = LoadDroppedFiles();
        for (unsigned i = 0; i < dropped.count; ++i) {
            std::string p = dropped.paths[i];
            if (p.size() < 7 || p.compare(p.size() - 6, 6, ".odmod") != 0) continue;
            std::string err;
            if (mm.importFile(p, err)) {
                clearModThumbnails();
                m_modFeedback = "Added " + odBaseName(p);   // dropped paths are native
            } else {
                m_modFeedback = "Rejected: " + err;
            }
            m_modFeedbackTimer = 4.0f;
        }
        UnloadDroppedFiles(dropped);
    }

    // --- modal overlays swallow everything beneath them -----------------------
    if (m_modAiWarnFor >= 0) {
        int w = 560, h = 230;
        int x = m_screenW / 2 - w / 2, y = m_screenH / 2 - h / 2;
        Rectangle off{(float)(x + 24), (float)(y + h - 58), 250.0f, 36.0f};
        Rectangle can{(float)(x + w - 130), (float)(y + h - 58), 106.0f, 36.0f};
        if (click && CheckCollisionPointRec(mouse, off)) {
            Audio::get().playSfx("toggle_off");
            m_config.aiLearning = false;
            m_config.save(m_configPath);
            mm.setEnabled((size_t)m_modAiWarnFor, true);
            m_modAiWarnFor = -1;
        } else if ((click && CheckCollisionPointRec(mouse, can)) || IsKeyPressed(KEY_ESCAPE)) {
            Audio::get().playSfx("back");
            m_modAiWarnFor = -1;
        }
        return;
    }

    if (m_modDeleteFor >= 0) {
        int w = 460, h = 180;
        int x = m_screenW / 2 - w / 2, y = m_screenH / 2 - h / 2;
        Rectangle del{(float)(x + w - 220), (float)(y + h - 52), 96.0f, 34.0f};
        Rectangle can{(float)(x + w - 114), (float)(y + h - 52), 96.0f, 34.0f};
        if (click && CheckCollisionPointRec(mouse, del)) {
            Audio::get().playSfx("confirm");
            std::string err;
            if (!mm.removeMod((size_t)m_modDeleteFor, err)) {
                m_modFeedback = err;
                m_modFeedbackTimer = 3.0f;
            } else {
                clearModThumbnails();
            }
            m_modDeleteFor = -1;
            m_modIndex = std::clamp(m_modIndex, 0, std::max(0, (int)mods.size() - 1));
        } else if ((click && CheckCollisionPointRec(mouse, can)) || IsKeyPressed(KEY_ESCAPE)) {
            Audio::get().playSfx("back");
            m_modDeleteFor = -1;
        }
        return;
    }

    if (m_modAdvancedFor >= 0) {
        if (m_modAdvancedFor >= (int)mods.size()) { m_modAdvancedFor = -1; return; }
        ModEntry& e = mods[m_modAdvancedFor];
        const int w = PermLayout::boxW(), h = PermLayout::boxH();
        int x = m_screenW / 2 - w / 2, y = m_screenH / 2 - h / 2;
        if (y < 10) y = 10;                // as in drawModAdvanced

        // The same layout the draw uses, so the hit boxes cannot drift from it.
        const PermLayout pl{x, y, w};
        const auto& bits = modAllModuleBits();
        for (int i = 0; i < (int)bits.size(); i++) {
            const uint64_t bit = bits[(size_t)i];
            bool locked = !(e.manifest.modules & bit) || bit == MODULE_CORE;
            if (!locked && click && CheckCollisionPointRec(mouse, pl.toggle(i)) &&
                (Audio::get().playSfx("click_light"), true))
                mm.setGrant((size_t)m_modAdvancedFor, bit, !(e.grants & bit));
        }
        int ry = y + pl.height();

        // Conflict overrides. The same walk as the draw, so the hit boxes line
        // up; a bridged pair has no toggle because nothing needs deciding.
        ry += 6 + 12 + 26;
        int shown = 0;
        if (e.manifestValid) {
            for (auto& other : mm.mods()) {
                if (!other.manifestValid || other.id == e.id) continue;

                bool declared = false;
                for (const auto& c : e.manifest.conflicts)
                    if (c.id == other.id) declared = true;
                for (const auto& c : other.manifest.conflicts)
                    if (c.id == e.id) declared = true;

                bool observed = false;
                for (const auto& cl : ModConflicts::get().clashes())
                    if ((cl.modA == e.id && cl.modB == other.id) ||
                        (cl.modB == e.id && cl.modA == other.id)) observed = true;

                if (!declared && !observed) continue;
                if (shown >= 3) break;

                if (!mm.bridged(e.id, other.id)) {
                    Rectangle b{(float)(x + w - 150), (float)ry, 112.0f, 24.0f};
                    if (click && CheckCollisionPointRec(mouse, b)) {
                        Audio::get().playSfx("click_light");
                        bool on = e.overridesConflictWith(other.id);
                        mm.setConflictOverride((size_t)m_modAdvancedFor, other.id, !on);
                        m_modFeedback = on ? "Conflict blocked again"
                                           : "Allowed — reload for it to take effect";
                        m_modFeedbackTimer = 3.0f;
                        return;
                    }
                }
                ry += 30;
                shown++;
            }
        }
        Rectangle close{(float)(x + w - 120), (float)(y + h - 46), 96.0f, 32.0f};
        if (((click && CheckCollisionPointRec(mouse, close)) || IsKeyPressed(KEY_ESCAPE)) &&
            (Audio::get().playSfx("back"), true))
            m_modAdvancedFor = -1;
        return;
    }

    // --- list navigation ------------------------------------------------------
    const int startY = 130, itemH = 92, bottomBar = 70;
    int maxVisible = std::max(1, (m_screenH - startY - bottomBar) / itemH);
    int maxScroll = std::max(0, (int)mods.size() - maxVisible);

    if (IsKeyPressed(KEY_ESCAPE)) { m_currentScreen = SCREEN_MENU; return; }
    if (IsKeyPressed(KEY_DOWN) && !mods.empty())
        m_modIndex = std::min(m_modIndex + 1, (int)mods.size() - 1);
    if (IsKeyPressed(KEY_UP)) m_modIndex = std::max(m_modIndex - 1, 0);
    if (m_modIndex < m_modScroll) m_modScroll = m_modIndex;
    if (m_modIndex >= m_modScroll + maxVisible) m_modScroll = m_modIndex - maxVisible + 1;
    m_modScroll = std::clamp(m_modScroll - (int)odScrollWheelScreen(), 0, maxScroll);

    // --- bottom bar -----------------------------------------------------------
    int by = m_screenH - 52;
    Rectangle addB{40.0f, (float)by, 200.0f, 36.0f};
    Rectangle relB{250.0f, (float)by, 190.0f, 36.0f};
    Rectangle findB{450.0f, (float)by, 180.0f, 36.0f};
    Rectangle backB{(float)(m_screenW - 140), (float)by, 100.0f, 36.0f};

    if (click && CheckCollisionPointRec(mouse, backB)) { Audio::get().playSfx("back"); m_currentScreen = SCREEN_MENU; return; }
    if (click && CheckCollisionPointRec(mouse, findB)) {
        Audio::get().playSfx("click_light");
        // Opening a browser is as far as this goes, exactly as the "Can be
        // updated" button does: the game does not fetch a mod, and a directory
        // is not a reason to change that.
        odlink::open(kModDirectoryUrl);
        m_modFeedback = T("Opened the mod directory in your browser");
        m_modFeedbackTimer = 3.0f;
        return;
    }
    if (click && CheckCollisionPointRec(mouse, relB)) {
        Audio::get().playSfx("click_light");
        m_modReloading = true;
        m_modReloadFrames = 0;
        return;
    }
    if (click && CheckCollisionPointRec(mouse, addB)) {
        Audio::get().playSfx("click_light");
        std::string p = pickOdmodFile();
        if (p.empty()) {
            m_modFeedback = T("Drag a .odmod file onto the window to add it");
            m_modFeedbackTimer = 3.0f;
        } else {
            std::string err;
            if (mm.importFile(p, err)) {
                clearModThumbnails();
                m_modFeedback = "Added " + odBaseName(p);   // dropped paths are native
            } else {
                m_modFeedback = "Rejected: " + err;
            }
            m_modFeedbackTimer = 4.0f;
        }
        return;
    }

    // --- rows -----------------------------------------------------------------
    for (int i = 0; i < (int)mods.size(); ++i) {
        int y = startY + (i - m_modScroll) * itemH;
        if (y + itemH < 0 || y > m_screenH - bottomBar) continue;
        Rectangle row{40.0f, (float)y, (float)m_screenW - 80.0f, (float)itemH - 8};

        const int btn = 30;
        int bx = (int)(row.x + row.width) - 12 - btn;
        int bY = (int)row.y + (itemH - 8 - btn) / 2;
        Rectangle delB{(float)bx, (float)bY, (float)btn, (float)btn};
        Rectangle rldB{(float)(bx - btn - 8), (float)bY, (float)btn, (float)btn};
        Rectangle advB{(float)(bx - 2 * (btn + 8)), (float)bY, (float)btn, (float)btn};
        Rectangle togB{(float)(bx - 3 * (btn + 8) - 34), (float)bY, 64.0f, (float)btn};

        if (!click) continue;

        // "Can be updated" opens the author's page in a browser and does
        // nothing else. The game never downloads or installs a mod: that would
        // mean fetching and running code chosen by a third party, which is the
        // one thing the whole capability sandbox exists to prevent.
        const auto& me = mods[i];
        if (me.manifestValid) {
            if (const auto* up = ModUpdates::get().infoFor(me.id)) {
                if (up->newer && !up->page.empty()) {
                    std::string status = modStateName(me.state);
                    if (me.state == ModState::PendingReload)
                        status = "Needs reload to take effect";
                    if (!me.diagnostic.empty()) status += " — " + me.diagnostic;
                    else if (!me.warnings.empty()) status += " — " + me.warnings[0];
                    if (status.size() > 96) status.resize(96);

                    float thumb = (float)itemH - 28;
                    int badgeX = (int)(row.x + 10 + thumb + 14)
                               + MeasureText(status.c_str(), 13) + 12;
                    if (ModConflicts::get().anyFor(me.id))
                        badgeX += MeasureText("conflict", 12) + 14 + 6;
                    Rectangle upB{(float)badgeX, row.y + 55,
                                  (float)(MeasureText(T("Can be updated"), 12) + 14), 19.0f};
                    if (CheckCollisionPointRec(mouse, upB)) {
                        Audio::get().playSfx("click_light");
                        odlink::open(up->page.c_str());
                        m_modFeedback = T("Opened the mod's page in your browser");
                        m_modFeedbackTimer = 3.0f;
                        return;
                    }
                }
            }
        }

        if (CheckCollisionPointRec(mouse, delB))  { Audio::get().playSfx("click_light"); m_modDeleteFor = i; return; }
        if (CheckCollisionPointRec(mouse, advB))  { Audio::get().playSfx("click_light"); m_modAdvancedFor = i; return; }
        if (CheckCollisionPointRec(mouse, rldB))  {
            Audio::get().playSfx("click_light");
            mm.reloadOne((size_t)i);
            clearModThumbnails();
            m_modFeedback = T("Reloaded");
            m_modFeedbackTimer = 2.0f;
            return;
        }
        if (CheckCollisionPointRec(mouse, togB)) {
            ModEntry& e = mods[i];
            // The interlock: never let a mod and AI learning both be live.
            // Blocked by the interlock: the click did something, but not the
            // thing it looks like, so it must not sound like a toggle.
            if (!e.enabled && m_config.aiLearning) {
                Audio::get().playSfx("deny");
                m_modAiWarnFor = i;
                return;
            }
            Audio::get().playSfx(!e.enabled ? "toggle_on" : "toggle_off");
            mm.setEnabled((size_t)i, !e.enabled);
            if (mods[i].state == ModState::PendingReload) {
                m_modFeedback = T("Enabled — reload to apply while a game is running");
                m_modFeedbackTimer = 4.0f;
            }
            return;
        }
        if (CheckCollisionPointRec(mouse, row)) { Audio::get().playSfx("click_light"); m_modIndex = i; return; }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Gearbox 1.1 backing
// ─────────────────────────────────────────────────────────────────────────────
//
// Every getter tolerates a missing world and an out-of-range handle by
// returning a neutral value rather than trapping: a mod polling during a map
// change must not take the game down with it.
//
// The four order functions are the only writes, and each is a THIN WRAPPER over
// the same pending-order queue the player's clicks and the AI's decisions use.
// They deliberately do not validate anything themselves -- adjacency, range,
// at-war and the percentage bounds are enforced in Game_TurnLogic's resolvers,
// which is the one place every order source converges. Validating here as well
// would be a second copy of the rules to drift out of step with the first.

int Game::modShipCount() const { return (int)m_ships.size(); }
bool Game::modShipExists(int sid) const {
    return sid >= 0 && (size_t)sid < m_ships.size() && m_ships[sid].countryId > 0;
}
int Game::modShipOwner(int sid) const {
    return modShipExists(sid) ? m_ships[sid].countryId : 0;
}
std::string Game::modShipType(int sid) const {
    return modShipExists(sid) ? m_ships[sid].type : std::string();
}
double Game::modShipLon(int sid) const { return modShipExists(sid) ? m_ships[sid].lon : 0.0; }
double Game::modShipLat(int sid) const { return modShipExists(sid) ? m_ships[sid].lat : 0.0; }
int Game::modShipHealth(int sid) const { return modShipExists(sid) ? m_ships[sid].health : 0; }
int Game::modShipCrew(int sid) const { return modShipExists(sid) ? m_ships[sid].crew : 0; }
double Game::modShipRange(int sid) const {
    // Mods are told full-resolution pixels, whatever raster the game loaded.
    return modShipExists(sid) ? (double)shipMaxRangePx(m_ships[sid]) * odmap::rasterDivisor() : 0.0;
}

int Game::modArmyStackCount(int pid) const {
    auto it = m_provinceArmies.find(pid);
    return it == m_provinceArmies.end() ? 0 : (int)it->second.size();
}
int Game::modArmyStackOwner(int pid, int index) const {
    auto it = m_provinceArmies.find(pid);
    if (it == m_provinceArmies.end() || index < 0 || (size_t)index >= it->second.size()) return 0;
    return it->second[index].countryId;
}
long long Game::modArmyStackSize(int pid, int index) const {
    auto it = m_provinceArmies.find(pid);
    if (it == m_provinceArmies.end() || index < 0 || (size_t)index >= it->second.size()) return 0;
    return it->second[index].count;
}
long long Game::modCountryArmy(int cid) const {
    long long n = 0;
    for (const auto& [pid, units] : m_provinceArmies) {
        (void)pid;
        for (const auto& u : units) if (u.countryId == cid) n += u.count;
    }
    return n;
}
int Game::modProvinceFortification(int pid) const {
    auto it = m_provinceIndustry.find(pid);
    return it == m_provinceIndustry.end() ? 0 : it->second.fortification;
}
int Game::modProvincePortLevel(int pid) const {
    auto it = m_provincePorts.find(pid);
    return it == m_provincePorts.end() ? 0 : it->second.level;
}

bool Game::modOrderArmyMove(int fromPid, int toPid, int pct) {
    const Province* f = m_provinces.getProvinceById(fromPid);
    const Province* t = m_provinces.getProvinceById(toPid);
    if (!f || !t || f->countryId <= 0) return false;
    // Queued for the owner of the source province, so a mod cannot move a
    // country's army on behalf of somebody else.
    m_pendingMoveOrders.push_back({fromPid, toPid, std::clamp(pct, 0, 100), f->countryId});
    return true;
}
bool Game::modOrderShipMove(int sid, double lon, double lat) {
    if (!modShipExists(sid)) return false;
    // The same bound the multiplayer order path enforces (see mpApplyOrders'
    // pendingShipMoveOrders): a non-finite or off-the-globe destination put a
    // NaN into the queue that processNavyMovement then steered a hull towards.
    // The mod ABI reaches the same queue and must refuse the same input.
    if (!std::isfinite(lon) || !std::isfinite(lat) ||
        lon < -180.0 || lon > 180.0 || lat < -90.0 || lat > 90.0)
        return false;
    m_pendingShipMoveOrders.push_back({sid, lon, lat});
    return true;
}
bool Game::modOrderShipEngage(int sid, int targetSid) {
    if (!modShipExists(sid) || !modShipExists(targetSid) || sid == targetSid) return false;
    m_pendingShipEngageOrders.push_back({sid, targetSid});
    return true;
}
bool Game::modOrderShipBombard(int sid, int pid, const std::string& ammo) {
    if (!modShipExists(sid) || !m_provinces.getProvinceById(pid) || ammo.empty()) return false;
    m_pendingShipBombardOrders.push_back({sid, pid, ammo});
    return true;
}

int Game::modResearchNodeCount() const { return (int)m_researchNodes.size(); }
static const ResearchNode* modNodeAt(const std::vector<ResearchNode>& v, int i) {
    return (i >= 0 && (size_t)i < v.size()) ? &v[i] : nullptr;
}
std::string Game::modResearchNodeId(int i) const {
    const ResearchNode* n = modNodeAt(m_researchNodes, i); return n ? n->id : std::string();
}
std::string Game::modResearchNodeName(int i) const {
    const ResearchNode* n = modNodeAt(m_researchNodes, i); return n ? n->name : std::string();
}
std::string Game::modResearchNodeCategory(int i) const {
    const ResearchNode* n = modNodeAt(m_researchNodes, i); return n ? n->category : std::string();
}
int Game::modResearchNodeCost(int i) const {
    const ResearchNode* n = modNodeAt(m_researchNodes, i); return n ? n->cost : 0;
}
bool Game::modCountryHasResearched(int cid, const std::string& nodeId) const {
    auto it = m_countryResearched.find(cid);
    return it != m_countryResearched.end() && it->second.count(nodeId) > 0;
}
// A SHARE OF INCOME, 0..1 -- not an absolute sum. That is how the game stores
// it and how the economy screen presents it, and a mod handed "points per turn"
// would be describing a quantity that does not exist.
double Game::modCountryResearchFunding(int cid) const {
    auto it = m_countryResearchAllocation.find(cid);
    return it == m_countryResearchAllocation.end() ? 0.0 : (double)it->second;
}
bool Game::modSetCountryResearchFunding(int cid, double value) {
    if (!m_countries.getCountry(cid)) return false;
    // NaN survives std::clamp -- `NaN < lo` and `hi < NaN` are both false, so it
    // is returned unchanged -- and a NaN allocation then poisons every research
    // and economy sum that reads it. Reject it before the clamp.
    if (!std::isfinite(value)) return false;
    m_countryResearchAllocation[cid] = (float)std::clamp(value, 0.0, 1.0);
    return true;
}

double Game::modCountryCompassEcon(int cid) const {
    auto it = m_countryCompass.find(cid);
    return it == m_countryCompass.end() ? 0.0 : (double)it->second.economic;
}
double Game::modCountryCompassSocial(int cid) const {
    auto it = m_countryCompass.find(cid);
    return it == m_countryCompass.end() ? 0.0 : (double)it->second.social;
}
double Game::modProvinceUnrest(int pid) const {
    // AGAINST ITS OWN GOVERNMENT, not the player's. The one-argument overload
    // answers for m_playerCountryId, which is right on a screen the player is
    // looking at and wrong here: a mod asking about a province it does not own
    // -- which is most of them -- was given that province's distance from a
    // compass on the other side of the world, as a number with no sign that it
    // was about somebody else.
    const Province* p = m_provinces.getProvinceById(pid);
    const int owner = p ? p->countryId : 0;
    return (double)const_cast<Game*>(this)->getProvinceRebellionChance(pid, owner);
}
int Game::modPolicyCount() const { return (int)m_allPolicies.size(); }
std::string Game::modPolicyId(int i) const {
    return (i >= 0 && (size_t)i < m_allPolicies.size()) ? m_allPolicies[i].id : std::string();
}
std::string Game::modPolicyName(int i) const {
    return (i >= 0 && (size_t)i < m_allPolicies.size()) ? m_allPolicies[i].name : std::string();
}
bool Game::modCountryHasPolicy(int cid, const std::string& policyId) const {
    auto it = m_countryActivePolicyIndices.find(cid);
    if (it == m_countryActivePolicyIndices.end()) return false;
    for (int idx : it->second)
        if (idx >= 0 && (size_t)idx < m_activePolicies.size() &&
            m_activePolicies[idx].policyId == policyId) return true;
    return false;
}
// ROUTED THROUGH enactPolicy/cancelPolicy, NOT written into m_activePolicies.
// A mod that appended the struct itself would skip canCountryEnactPolicy -- the
// cost, the prerequisites, the per-turn enactment cap -- and produce a country
// running policies it could never have afforded. The same rule as every other
// write in this ABI: use the path the player's own click uses.
bool Game::modSetCountryPolicy(int cid, const std::string& policyId, bool on) {
    if (!m_countries.getCountry(cid)) return false;
    const Policy* def = nullptr;
    for (const auto& p : m_allPolicies)
        if (p.id == policyId) { def = &p; break; }
    if (!def) return false;

    const bool has = modCountryHasPolicy(cid, policyId);
    if (on == has) return true;  // already in the asked-for state

    if (on) {
        if (!canCountryEnactPolicy(cid, *def)) return false;
        enactPolicy(cid, policyId);
        return modCountryHasPolicy(cid, policyId);
    }

    auto it = m_countryActivePolicyIndices.find(cid);
    if (it == m_countryActivePolicyIndices.end()) return false;
    for (int idx : it->second) {
        if (idx >= 0 && (size_t)idx < m_activePolicies.size() &&
            m_activePolicies[idx].policyId == policyId) {
            cancelPolicy(idx);
            return true;
        }
    }
    return false;
}

int Game::modProvinceMinorityCount(int pid) const {
    auto it = m_provinceMinorities.find(pid);
    return it == m_provinceMinorities.end() ? 0 : (int)it->second.size();
}
std::string Game::modProvinceMinorityName(int pid, int index) const {
    auto it = m_provinceMinorities.find(pid);
    if (it == m_provinceMinorities.end() || index < 0 || (size_t)index >= it->second.size())
        return {};
    return it->second[index].name;
}
double Game::modProvinceMinorityShare(int pid, int index) const {
    auto it = m_provinceMinorities.find(pid);
    if (it == m_provinceMinorities.end() || index < 0 || (size_t)index >= it->second.size())
        return 0.0;
    return (double)it->second[index].pct;
}

// ── ABI 1.3: who governs ────────────────────────────────────────────────────
//
// One lookup helper, because eight accessors that each index the vector
// themselves are eight chances to forget a bound -- and an index a mod chose
// is a stranger's number.
namespace {
const odparty::Party* partyAt(const std::unordered_map<int, odparty::Legislature>& all,
                              int cid, int index) {
    auto it = all.find(cid);
    if (it == all.end() || index < 0 || (size_t)index >= it->second.parties.size())
        return nullptr;
    return &it->second.parties[(size_t)index];
}
}  // namespace

// The mods running now, in the form a world records them.
//
// From ModManager's own attestation rather than a second list, so this cannot
// disagree with what the multiplayer handshake reports about the same install.
//
// `persisted` is false for every mod today: nothing can add persisted content
// yet, because .add.persist does not exist. It is recorded per mod rather than
// per world because the choice is the MOD's -- one mod may persist its content
// while another re-declares it, and the warning has to say the right thing
// about each. Writing the field now means saves made before .add lands already
// carry the shape it needs.
std::vector<odprov::ModRecord> Game::runningMods() const {
    std::vector<odprov::ModRecord> out;
    for (const ModAttestEntry& e : ModManager::get().attestation()) {
        odprov::ModRecord m;
        m.id = e.id;
        m.version = e.version;
        // TRUE ONLY IF THIS MOD ACTUALLY PUT SOMETHING IN THE SAVE. It was
        // hard-coded false until Country existed and there was nothing a mod
        // could persist; now it is the real answer, and it decides whether
        // losing the mod is reported as costly or as merely a shame.
        m.persisted = m_countryFields.persistsAnything(e.id) ||
                      m_modContent.persistsAnything(e.id);
        out.push_back(m);
    }
    // Sorted by id so two saves of the same world compare equal regardless of
    // the order the mod menu happened to enumerate them in.
    std::sort(out.begin(), out.end(),
              [](const odprov::ModRecord& a, const odprov::ModRecord& b) {
                  return a.id < b.id;
              });
    return out;
}

int Game::modCountryPartyCount(int cid) const {
    auto it = m_countryParties.find(cid);
    return it == m_countryParties.end() ? 0 : (int)it->second.parties.size();
}
std::string Game::modCountryPartyName(int cid, int index) const {
    const odparty::Party* p = partyAt(m_countryParties, cid, index);
    return p ? p->name : std::string();
}
std::string Game::modCountryPartyShortName(int cid, int index) const {
    const odparty::Party* p = partyAt(m_countryParties, cid, index);
    return p ? p->shortName : std::string();
}
double Game::modCountryPartySupport(int cid, int index) const {
    const odparty::Party* p = partyAt(m_countryParties, cid, index);
    // 0..1 on the wire, as province_minority_share is, while the game stores a
    // percentage. The ABI's unit is the one the doc promises; converting here
    // keeps the promise in one place.
    return p ? (double)p->support * 0.01 : 0.0;
}
double Game::modCountryPartyCompassEcon(int cid, int index) const {
    const odparty::Party* p = partyAt(m_countryParties, cid, index);
    return p ? (double)p->stance.economic : 0.0;
}
double Game::modCountryPartyCompassSocial(int cid, int index) const {
    const odparty::Party* p = partyAt(m_countryParties, cid, index);
    return p ? (double)p->stance.social : 0.0;
}
int Game::modCountryPartyIsHistorical(int cid, int index) const {
    const odparty::Party* p = partyAt(m_countryParties, cid, index);
    return (p && p->historical) ? 1 : 0;
}
int Game::modCountryRulingParty(int cid) const {
    auto it = m_countryParties.find(cid);
    if (it == m_countryParties.end()) return -1;
    const int r = it->second.ruling;
    // -1 for "nobody", and also for an index that is not in the list: a mod
    // must never be handed an index it cannot safely pass straight back.
    return (r >= 0 && (size_t)r < it->second.parties.size()) ? r : -1;
}

// ── ABI 1.2 ─────────────────────────────────────────────────────────────────
//
// Districts, what a country publishes, the books, and the army by kind. Every
// one of these reads the same state the game's own screens read; none of them
// re-derives anything, which is what keeps a mod's view and the player's view
// from disagreeing.
//
// The district readers are NOT const, because asking a country for its
// districts is what builds them: they are made on demand, the way the Districts
// tab makes them when it is first opened. A mod that asks about a country
// nobody has divided gets the default single district rather than nothing.

int Game::modCountryDistrictCount(int cid) {
    if (!m_countries.getCountry(cid)) return 0;
    ensureDefaultDistrict(cid);
    auto it = m_districts.find(cid);
    return it == m_districts.end() ? 0 : (int)it->second.size();
}

const District* Game::modDistrictAt(int cid, int index) {
    if (!m_countries.getCountry(cid)) return nullptr;
    ensureDefaultDistrict(cid);
    auto it = m_districts.find(cid);
    if (it == m_districts.end() || index < 0 || (size_t)index >= it->second.size()) return nullptr;
    return &it->second[(size_t)index];
}

std::string Game::modCountryDistrictName(int cid, int index) {
    const District* d = modDistrictAt(cid, index);
    return d ? d->name : std::string();
}

int Game::modCountryDistrictShare(int cid, int index) {
    const District* d = modDistrictAt(cid, index);
    return d ? d->sharePct : 0;
}

int Game::modCountryDistrictProvinceCount(int cid, int index) {
    const District* d = modDistrictAt(cid, index);
    return d ? (int)d->provinces.size() : 0;
}

int Game::modCountryDistrictProvince(int cid, int index, int n) {
    const District* d = modDistrictAt(cid, index);
    if (!d || n < 0 || (size_t)n >= d->provinces.size()) return -1;
    return d->provinces[(size_t)n];
}

int Game::modCountryDistrictLawCount(int cid, int index) {
    const District* d = modDistrictAt(cid, index);
    return d ? (int)d->policies.size() : 0;
}

std::string Game::modCountryDistrictLaw(int cid, int index, int n) {
    const District* d = modDistrictAt(cid, index);
    if (!d || n < 0 || (size_t)n >= d->policies.size()) return std::string();
    return d->policies[(size_t)n];
}

int Game::modDistrictLawCount() const { return (int)m_districtLaws.size(); }

std::string Game::modDistrictLawId(int index) const {
    if (index < 0 || (size_t)index >= m_districtLaws.size()) return std::string();
    return m_districtLaws[(size_t)index].id;
}

std::string Game::modDistrictLawName(int index) const {
    if (index < 0 || (size_t)index >= m_districtLaws.size()) return std::string();
    return m_districtLaws[(size_t)index].name;
}

// The wire uses a small enum rather than the bit values, so a mod never has to
// know the layout of m_countryDisclosure.
static unsigned discloseBitOf(int field) {
    switch (field) {
        case 0: return Game::DISCLOSE_EXPENSES;
        case 1: return Game::DISCLOSE_DOCTRINES;
        case 2: return Game::DISCLOSE_TREASURY;
        case 3: return Game::DISCLOSE_DISTRICT_LAWS;
        default: return 0;
    }
}

bool Game::modCountryDiscloses(int cid, int field) const {
    const unsigned bit = discloseBitOf(field);
    return bit != 0 && discloses(cid, bit);
}

bool Game::modSetCountryDistrictShare(int cid, int index, int pct) {
    if (!modDistrictAt(cid, index)) return false;
    auto& v = m_districts[cid];
    v[(size_t)index].sharePct = std::clamp(pct, 0, 100);
    // Through the game's own rebalance, so the shares still sum to 100 -- the
    // resolver divides by their total and a mod cannot be allowed to break that.
    normaliseDistrictShares(cid, index);
    return true;
}

bool Game::modSetCountryDistrictLaw(int cid, int index, const std::string& lawId, bool on) {
    if (!modDistrictAt(cid, index)) return false;
    if (!districtLawById(lawId)) return false;
    auto& pol = m_districts[cid][(size_t)index].policies;
    const auto it = std::find(pol.begin(), pol.end(), lawId);
    if (on && it == pol.end())       pol.push_back(lawId);
    else if (!on && it != pol.end()) pol.erase(it);
    return true;
}

bool Game::modSetCountryDisclosure(int cid, int field, bool on) {
    if (!m_countries.getCountry(cid)) return false;
    const unsigned bit = discloseBitOf(field);
    if (bit == 0) return false;
    if (on) m_countryDisclosure[cid] |= bit;
    else    m_countryDisclosure[cid] &= ~bit;
    return true;
}

double Game::modCountryExpenses(int cid) const {
    auto it = m_incomeHistory.find(cid);
    if (it != m_incomeHistory.end() && !it->second.empty())
        return (double)it->second.back().expenses;
    if (!m_countries.getCountry(cid)) return 0.0;
    return (double)computeCountryIncome(cid).expenses;
}

double Game::modCountryNationalValue(int cid) const {
    if (!m_countries.getCountry(cid)) return 0.0;
    return (double)countryNationalValue(cid);
}

long long Game::modCountryPopulation(int cid) const {
    if (!m_countries.getCountry(cid)) return 0;
    return countryPopulation(cid);
}

int Game::modTroopTypeCount() const { return (int)TROOP_TYPE_COUNT; }

std::string Game::modTroopTypeId(int index) const {
    if (index < 0 || index >= (int)TROOP_TYPE_COUNT) return std::string();
    return TROOP_TYPES[index].id;
}

// -1 for a name that is not a troop type, so "no soldiers of a kind that does
// not exist" is told apart from "no soldiers".
static int modTroopTypeIndex(const std::string& id) {
    for (int i = 0; i < (int)TROOP_TYPE_COUNT; ++i)
        if (id == TROOP_TYPES[i].id) return i;
    return -1;
}

// ABI 1.8. Through orderRecruitment, the multiplayer host's own path, so a
// mod is held to exactly what a client is: an owned province, a kind it has
// researched (paratroopers only at an airfield), and the full price now.
bool Game::modOrderRecruit(int cid, int pid, const std::string& type, int count) {
    if (cid <= 0 || cid >= SPC_CID || !m_countries.getCountry(cid)) return false;
    const int t = modTroopTypeIndex(type);
    if (t < 0 || count <= 0 || count > 100000000) return false;
    return orderRecruitment(cid, pid, count, (TroopType)t);
}

// ── ABI 1.8: the army changes of Dec 2026 ──

// One column of a kind's row in TROOP_TYPES, the table the recruit panel's
// comparison card and the battle resolver both read. troop_stat order.
double Game::modTroopTypeStat(const std::string& type, int stat) const {
    const int t = modTroopTypeIndex(type);
    if (t < 0) return 0.0;
    const TroopCost& c = troopCost((TroopType)t);
    switch (stat) {
        case 0: return c.money;
        case 1: return c.munitions;
        case 2: return c.manpower;
        case 3: return c.frontage;
        case 4: return c.atk;
        case 5: return c.def;
        case 6: return c.fuel;
        default: return 0.0;
    }
}

bool Game::modCountryTroopTypeUnlocked(int cid, const std::string& type) const {
    const int t = modTroopTypeIndex(type);
    if (t < 0 || cid <= 0 || cid >= SPC_CID || !m_countries.getCountry(cid)) return false;
    return troopTypeUnlocked(cid, (TroopType)t);
}

// The same queue and the same owner rule as modOrderArmyMove, limited to one
// kind: what the player's move panel does with a kind tab selected.
bool Game::modOrderArmyMoveKind(int fromPid, int toPid, int pct, const std::string& type) {
    const int t = modTroopTypeIndex(type);
    if (t < 0) return false;
    const Province* f = m_provinces.getProvinceById(fromPid);
    const Province* d = m_provinces.getProvinceById(toPid);
    if (!f || !d || f->countryId <= 0) return false;
    PendingMoveOrder mo{fromPid, toPid, std::clamp(pct, 0, 100), f->countryId};
    mo.troopType = t;
    m_pendingMoveOrders.push_back(mo);
    return true;
}

// The forecast the move panel shows, from the same functions: weighAssault on
// `pct` of the country's men in `from`, then forecastAssault and menToCarry.
// what: 0 the outcome (assault_outcome, -1 when there is nothing to send),
// 1 attacker losses, 2 defender losses, 3 men more to carry (-1 never).
long long Game::modForecastAssault(int cid, int fromPid, int toPid, int pct, int what) const {
    const Province* f = m_provinces.getProvinceById(fromPid);
    const Province* d = m_provinces.getProvinceById(toPid);
    const bool ok = f && d && cid > 0 && cid < SPC_CID && f->countryId == cid && fromPid != toPid;
    const ForceComposition atk = ok ? garrisonForce(fromPid, cid, -1, std::clamp(pct, 0, 100)) : ForceComposition{};
    if (atk.empty()) return what == 0 ? -1 : 0;
    const AssaultPowers w = weighAssault(cid, toPid, atk, false);
    const AssaultForecast fc = forecastAssault(w, atk.total(), false);
    switch (what) {
        case 0: return !fc.contested ? 0 : fc.carries ? 1 : fc.battleOpens ? 2 : 3;
        case 1: return fc.atkLoss;
        case 2: return fc.defLoss;
        case 3: return menToCarry(cid, toPid, atk);
        default: return 0;
    }
}

int Game::modBattleCount() const { return (int)m_lastTurnBattles.size(); }

// field: 0 province, 1 attacker, 2 defender, 3 captured, 4 walk-in,
// 10 + battle_men (sent, engaged, defenders, survivors).
long long Game::modBattleField(int index, int field) const {
    if (index < 0 || index >= (int)m_lastTurnBattles.size()) return 0;
    const BattleRecord& b = m_lastTurnBattles[(size_t)index];
    switch (field) {
        case 0:  return b.provinceId;
        case 1:  return b.attackerCid;
        case 2:  return b.defenderCid;
        case 3:  return b.captured ? 1 : 0;
        case 4:  return b.walkIn ? 1 : 0;
        case 10: return b.sent;
        case 11: return b.engaged;
        case 12: return b.defenders;
        case 13: return b.survivors;
        default: return 0;
    }
}

int Game::modCountryTerritoryLost(int cid) const {
    if (cid <= 0 || cid >= SPC_CID || !m_countries.getCountry(cid)) return 0;
    return (int)std::lround(territoryLostShare(cid) * 1000.0f);
}

long long Game::modCountryArmyOfType(int cid, const std::string& type) const {
    const int t = modTroopTypeIndex(type);
    if (t < 0 || !m_countries.getCountry(cid)) return 0;
    long long men = 0;
    for (const auto& [pid, units] : m_provinceArmies)
        for (const ArmyUnit& u : units)
            if (u.countryId == cid && (int)u.type == t) men += u.count;
    return men;
}

long long Game::modProvinceTroopsOfType(int pid, int cid, const std::string& type) const {
    const int t = modTroopTypeIndex(type);
    if (t < 0) return 0;
    auto it = m_provinceArmies.find(pid);
    if (it == m_provinceArmies.end()) return 0;
    long long men = 0;
    for (const ArmyUnit& u : it->second)
        if (u.countryId == cid && (int)u.type == t) men += u.count;
    return men;
}

int Game::modCountryResearchGroups(int cid) const {
    if (!m_countries.getCountry(cid)) return 0;
    return std::clamp(researchGroupsUnlocked(cid), 1, RESEARCH_GROUPS_MAX);
}

bool Game::modSetCountryResearchGroups(int cid, int groups) {
    if (!m_countries.getCountry(cid)) return false;
    if (groups < 0 || groups > RESEARCH_GROUPS_MAX) return false;
    if (groups == 0) m_scriptResearchGroups.erase(cid);
    else             m_scriptResearchGroups[cid] = groups;
    return true;
}

double Game::modCountryIncomeGross(int cid) const {
    if (!m_countries.getCountry(cid)) return 0.0;
    return (double)const_cast<Game*>(this)->computeCountryIncome(cid).total;
}
double Game::modCountryIncomeNet(int cid) const {
    if (!m_countries.getCountry(cid)) return 0.0;
    return (double)const_cast<Game*>(this)->computeCountryIncome(cid).net;
}
double Game::modCountryArmyUpkeep(int cid) const {
    if (!m_countries.getCountry(cid)) return 0.0;
    return (double)const_cast<Game*>(this)->computeCountryIncome(cid).armyExpenses;
}
double Game::modCountryNavyUpkeep(int cid) const {
    if (!m_countries.getCountry(cid)) return 0.0;
    return (double)const_cast<Game*>(this)->computeCountryIncome(cid).navyExpenses;
}
bool Game::modCountryIsBankrupt(int cid) const {
    return const_cast<Game*>(this)->isBankrupt(cid);
}
int Game::modProvinceIndustryLevel(int pid) const {
    auto it = m_provinceIndustry.find(pid);
    return it == m_provinceIndustry.end() ? 0 : it->second.level;
}
std::string Game::modProvinceIndustrySpecialization(int pid) const {
    auto it = m_provinceIndustry.find(pid);
    return it == m_provinceIndustry.end() ? std::string() : it->second.specialization;
}
double Game::modProvinceResource(int pid, const std::string& which) const {
    auto it = m_provinceResources.find(pid);
    if (it == m_provinceResources.end()) return 0.0;
    const auto& r = it->second;
    if (which == "oil") return r.oil.amount;
    if (which == "gold") return r.gold.amount;
    if (which == "metal") return r.metal.amount;
    if (which == "rubber") return r.rubber.amount;
    if (which == "gemstones") return r.gemstones.amount;
    return 0.0;
}
bool Game::modSetProvinceIndustryLevel(int pid, int level) {
    if (!m_provinces.getProvinceById(pid)) return false;
    auto& ind = m_provinceIndustry[pid];      // indexed, not found: see processUpgrades
    ind.level = std::clamp(level, 0, 10);
    ind.income = ind.level * 2.0f;
    return true;
}

bool Game::modProvinceIsCoastal(int pid) const {
    return const_cast<Game*>(this)->isProvinceCoastal(pid);
}
bool Game::modSeaRouteExists(double lon1, double lat1, double lon2, double lat2) const {
    return navReachable(lon1, lat1, lon2, lat2);
}
bool Game::modPointIsLand(double lon, double lat) const {
    return m_landSea.isLand((float)lon, (float)lat);
}
