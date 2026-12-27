// The air brain: see AirBrain.h for what it decides and why it is shaped so.
//
// Every candidate set here is the LEGAL set, as the game's own functions say:
// upgradeQuote for a build, airOrderProblem for an order, missionProblem for a
// mission, isNodeAvailableFor for research, designProblem for a design. Where
// a legal set is too large to score every turn it is thinned by the brain's
// own RNG -- never by distance, value or anything else a network should be
// weighing for itself -- and the bound is stated where it is applied.

#include "AirBrain.h"

#include "../Game.h"
#include "../AirMissions.h"
#include "../AirParts.h"
#include "../AirStructures.h"
#include "../MilitaryBudget.h"
#include "../sim/Order.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>

namespace {

constexpr float kGamma = 0.95f;        // bootstrap discount, per turn
constexpr float kPpoClip = 0.2f;
constexpr float kEntropy = 0.01f;
constexpr size_t kMaxPendingTurns = 12;
constexpr size_t kMaxReady = 4096;

// Thinning bounds: how many of a legal set are scored in one turn.
constexpr int kMaxBuildCands = 48;
constexpr int kMaxBases = 4;
constexpr int kMaxTargetsPerBase = 16;
constexpr int kMaxMissionsPerTurn = 3;
constexpr int kMaxOrdersPerTurn = 2;
constexpr int kMaxDesigns = 6;

float lg(double x) { return (float)std::log1p(std::max(0.0, x)); }

template <typename T>
void thin(std::vector<T>& v, size_t n, std::mt19937& rng) {
    if (v.size() <= n) return;
    std::shuffle(v.begin(), v.end(), rng);
    v.resize(n);
}

// Candidate layout: [0..3] decision kind, [4] "none", [5..] kind-specific.
enum CandKind { K_RESEARCH = 0, K_BUILD, K_PRODUCE, K_MISSION };
std::vector<float> candBase(CandKind k, bool none = false) {
    std::vector<float> c(AirBrain::CAND_FEATS, 0.0f);
    c[(size_t)k] = 1.0f;
    c[4] = none ? 1.0f : 0.0f;
    return c;
}

}  // namespace

bool AirBrain::enabled() {
    static const bool on = [] {
        const char* v = std::getenv("OD_AI_AIR");
        return v && *v && std::strcmp(v, "0") != 0;
    }();
    return on;
}

AirBrain::AirBrain(int trunkOut, int featureCount)
    : m_trunkOut(trunkOut), m_featureCount(featureCount), m_rng(0xA1B2C3u) {
    m_budget = NeuralNet({trunkOut + AIR_FEATS, 64, BUDGET_OUT}, 911);
    m_design = NeuralNet({trunkOut + AIR_FEATS + designStateSize(), 128, odair::kPartCount + 1}, 912);
    m_cand   = NeuralNet({AIR_FEATS + CAND_FEATS, 64, 1}, 913);
    m_value  = NeuralNet({featureCount + AIR_FEATS, 96, 1}, 914);
}

AirBrain::~AirBrain() {
    if (m_count.turns <= 0) return;
    fprintf(stderr, "[AIR] %lld country turns: %lld budget moves, %lld research picks, %lld builds, "
                    "%lld designs, %lld production orders, %lld missions, %lld turns trained\n",
            m_count.turns, m_count.budgetMoves, m_count.research, m_count.builds, m_count.designs,
            m_count.orders, m_count.missions, m_trained);
}

int AirBrain::designStateSize() const { return DESIGN_STEPS + odair::kPartCount + 2; }

std::vector<float> AirBrain::valueInput(const std::vector<float>& features, const std::vector<float>& air) const {
    std::vector<float> v(features);
    v.resize((size_t)m_featureCount, 0.0f);
    v.insert(v.end(), air.begin(), air.end());
    return v;
}

int AirBrain::researchWish(int cid) const {
    auto it = m_wish.find(cid);
    return it == m_wish.end() ? -1 : it->second;
}

// ── SAMPLING ────────────────────────────────────────────────────────────────

int AirBrain::pickFixed(NeuralNet& net, const std::vector<float>& in, const std::vector<uint8_t>& mask,
                        float temperature, float epsilon, float& logProb) {
    const std::vector<float> logits = net.forward(in);
    std::vector<float> masked(logits.size(), -1e9f);
    std::vector<int> legal;
    for (size_t i = 0; i < logits.size(); ++i)
        if (i < mask.size() && mask[i]) {
            masked[i] = std::isfinite(logits[i]) ? logits[i] : 0.0f;
            legal.push_back((int)i);
        }
    if (legal.empty()) { logProb = 0.0f; return -1; }
    int a;
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    if (epsilon > 0.0f && u(m_rng) < epsilon) {
        a = legal[std::uniform_int_distribution<size_t>(0, legal.size() - 1)(m_rng)];
    } else {
        a = NeuralNet::samplePolicy(masked, std::max(0.05f, temperature), m_rng);
        if (a < 0 || a >= (int)masked.size() || !mask[(size_t)a]) a = legal.front();
    }
    logProb = NeuralNet::logProbOf(masked, a);
    return a;
}

int AirBrain::pickPointer(const std::vector<std::vector<float>>& cands, float temperature, float epsilon,
                          float& logProb) {
    if (cands.empty()) { logProb = 0.0f; return -1; }
    std::vector<float> scores(cands.size(), 0.0f);
    for (size_t i = 0; i < cands.size(); ++i) {
        const std::vector<float>& o = m_cand.forward(cands[i]);
        scores[i] = o.empty() || !std::isfinite(o[0]) ? 0.0f : o[0];
    }
    int a;
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    if (epsilon > 0.0f && u(m_rng) < epsilon)
        a = (int)std::uniform_int_distribution<size_t>(0, cands.size() - 1)(m_rng);
    else
        a = NeuralNet::samplePolicy(scores, std::max(0.05f, temperature), m_rng);
    if (a < 0 || a >= (int)cands.size()) a = 0;
    logProb = NeuralNet::logProbOf(scores, a);
    return a;
}

// ── ONE COUNTRY'S AIR TURN ──────────────────────────────────────────────────

void AirBrain::decide(Game& g, int cid, const std::vector<float>& features, const std::vector<float>& emb,
                      float temperature, float epsilon, int turn, bool record, sim::OrderSink* orders) {
    if (!enabled()) return;
    auto issue = [&](sim::Order o) {
        if (orders) orders->issue(std::move(o));
        else sim::apply(g, o);
    };
    Country* me = g.m_countries.getCountry(cid);
    if (!me) return;
    // The brain's own dice, seeded by turn and country: its draws never move
    // the shared stream the four modules sample from.
    m_rng.seed((uint32_t)turn * 2654435761u ^ (uint32_t)cid * 40503u ^ 0x5A17u);
    ++m_count.turns;
    // TEST HOOK, never set in play or training: every air node granted, so a
    // short run reaches building, designing, production and missions without
    // forty turns of research first. See tests and the Phase 5 notes.
    static const bool grant = [] { const char* v = std::getenv("OD_AI_AIR_GRANT"); return v && *v && *v != '0'; }();
    if (grant)
        for (const ResearchNode& n : g.m_researchNodes)
            if (n.aiHidden) g.m_countryResearched[cid].insert(n.id);

    const auto& owned = g.m_countryProvinces[cid];
    auto ownerOf = [&](int pid) { const Province* p = g.m_provinces.getProvinceById(pid); return p ? p->countryId : 0; };
    auto atWar = [&](int other) { return other > 0 && other != cid && g.atWarCids(cid, other); };

    // Graph steps from every province at war with us, so a candidate can say
    // how near the front it is. Bounded at 12 steps.
    std::unordered_map<int, int> frontDist;
    {
        std::deque<int> q;
        for (const auto& [pid, p] : g.m_provinces.getAllProvinces())
            if (atWar(p.countryId)) { frontDist[pid] = 0; q.push_back(pid); }
        while (!q.empty()) {
            const int p = q.front(); q.pop_front();
            const int d = frontDist[p];
            if (d >= 12) continue;
            auto it = g.m_provinceNeighbors.find(p);
            if (it == g.m_provinceNeighbors.end()) continue;
            for (int n : it->second)
                if (!frontDist.count(n)) { frontDist[n] = d + 1; q.push_back(n); }
        }
    }
    auto front = [&](int pid) { auto it = frontDist.find(pid); return it == frontDist.end() ? 1.0f : std::min(1.0f, it->second / 12.0f); };

    // ── THE COUNTRY'S AIR SITUATION ──
    const CountryIncomeSnapshot cs = g.computeCountryIncome(cid);
    std::vector<float> air((size_t)AIR_FEATS, 0.0f);
    {
        int fields = 0, aa = 0, enemyFields = 0, enemyAA = 0;
        float dmg = 0.0f;
        for (const auto& [pid, st] : g.m_provinceAir) {
            const int o = ownerOf(pid);
            if (o == cid) { (st.kind == odair::AIRFIELD ? fields : aa)++; dmg += st.damage; }
            else if (atWar(o)) (st.kind == odair::AIRFIELD ? enemyFields : enemyAA)++;
        }
        int byClass[5] = {}, enemyPlanes = 0;
        for (const auto& [pid, sq] : g.m_provinceAircraft)
            for (const odair::Squadron& s : sq) {
                if (s.countryId == cid) {
                    if (const odair::Design* d = g.airDesign(cid, s.designId))
                        byClass[std::min<int>(odair::designStats(*d).cls, 4)] += s.count;
                } else if (atWar(s.countryId)) enemyPlanes += s.count;
            }
        int orders = 0, missions = 0;
        for (const odair::Order& o : g.m_airOrders) if (o.countryId == cid) ++orders;
        for (const odair::Mission& m : g.m_airMissions) if (m.countryId == cid) ++missions;
        int wars = 0;
        for (const auto& [ocid, c] : g.m_countries.getAll()) if (atWar(ocid)) ++wars;
        int parts = 0;
        for (const odair::Part& p : odair::kParts) if (g.airResearchHas(cid, p.research)) ++parts;
        auto dit = g.m_countryAirDesigns.find(cid);
        const int designs = dit == g.m_countryAirDesigns.end() ? 0 : (int)dit->second.size();
        auto lost = g.m_airLostThisTurn.find(cid);
        air[0] = fields / 10.0f;
        air[1] = aa / 10.0f;
        air[2] = (fields + aa) > 0 ? dmg / (fields + aa) : 0.0f;
        air[3] = byClass[odair::C_TRAINER] / 50.0f;
        air[4] = byClass[odair::C_TRANSPORT] / 50.0f;
        air[5] = byClass[odair::C_FIGHTER] / 50.0f;
        air[6] = byClass[odair::C_BOMBER] / 50.0f;
        air[7] = designs / (float)kMaxDesigns;
        air[8] = orders / 5.0f;
        air[9] = missions / 5.0f;
        air[10] = g.militaryFunding(cid, odmil::BRANCH_ARMY) - 1.0f;
        air[11] = g.militaryFunding(cid, odmil::BRANCH_NAVY) - 1.0f;
        air[12] = g.militaryFunding(cid, odmil::BRANCH_AIR) - 1.0f;
        air[13] = lg(me->treasury) / 10.0f;
        air[14] = lg(cs.total) / 8.0f;
        air[15] = wars / 5.0f;
        air[16] = enemyFields / 10.0f;
        air[17] = enemyAA / 10.0f;
        air[18] = enemyPlanes / 50.0f;
        air[19] = g.researchedAirLevel(cid, odair::AIRFIELD) / 3.0f;
        air[20] = g.researchedAirLevel(cid, odair::AA) / 3.0f;
        air[21] = parts / (float)odair::kPartCount;
        air[22] = cs.total > 0 ? std::min(2.0f, cs.airExpenses / cs.total) : 0.0f;
        air[23] = lost == g.m_airLostThisTurn.end() ? 0.0f : lost->second / 10.0f;
        for (float& v : air) if (!std::isfinite(v)) v = 0.0f;
    }

    Turn T;
    T.valueIn = valueInput(features, air);
    auto withAir = [&](const std::vector<float>& c) {
        std::vector<float> v(air);
        v.insert(v.end(), c.begin(), c.end());
        return v;
    };
    std::vector<float> ctx(emb);
    ctx.resize((size_t)m_trunkOut, 0.0f);
    ctx.insert(ctx.end(), air.begin(), air.end());

    // ── 1. BUDGETS ──
    {
        const std::vector<uint8_t> all(BUDGET_OUT, 1);
        for (int br = 0; br < odmil::BRANCH_COUNT; ++br) {
            std::vector<uint8_t> mask(BUDGET_OUT, 0);
            const float f = g.militaryFunding(cid, br);
            mask[(size_t)br * 3 + 1] = 1;                                         // hold
            if (f > odmil::kFundingMin + 1e-4f) mask[(size_t)br * 3 + 0] = 1;      // down
            if (f < odmil::kFundingMax - 1e-4f) mask[(size_t)br * 3 + 2] = 1;      // up
            float lp = 0.0f;
            const int a = pickFixed(m_budget, ctx, mask, temperature, epsilon, lp);
            if (a < 0) continue;
            const int step = a % 3;
            if (step != 1) {
                g.setMilitaryFunding(cid, br, f + (step == 0 ? -0.1f : 0.1f));
                ++m_count.budgetMoves;
            }
            if (record) { Sample s; s.net = 0; s.in = ctx; s.mask = mask; s.chosen = a; s.oldLogProb = lp; T.samples.push_back(std::move(s)); }
        }
        (void)all;
    }

    // A pointer decision: score `cands` (plus a learned "none"), pick, record.
    auto pointer = [&](CandKind k, std::vector<std::vector<float>> cands) -> int {
        cands.insert(cands.begin(), withAir(candBase(k, true)));     // index 0 is "none"
        float lp = 0.0f;
        const int a = pickPointer(cands, temperature, epsilon, lp);
        if (record && cands.size() > 1) {
            Sample s; s.net = 2; s.cands = std::move(cands); s.chosen = a; s.oldLogProb = lp;
            T.samples.push_back(std::move(s));
        }
        return a - 1;   // -1 = none
    };

    // ── 2. RESEARCH: which air node, if any, the next free slot goes to ──
    {
        std::vector<int> nodes;
        std::vector<std::vector<float>> cands;
        for (int i = 0; i < (int)g.m_researchNodes.size(); ++i) {
            const ResearchNode& n = g.m_researchNodes[i];
            if (!n.aiHidden || !g.isNodeAvailableFor(n, cid)) continue;
            std::vector<float> c = candBase(K_RESEARCH);
            c[5] = n.cost / 150.0f;
            c[6] = n.category == "air" ? 1.0f : 0.0f;
            c[7] = n.subcategory == "airframes" ? 1.0f : 0.0f;
            c[8] = n.subcategory == "engines" ? 1.0f : 0.0f;
            c[9] = n.subcategory == "fuel" ? 1.0f : 0.0f;
            c[10] = n.subcategory == "armour" ? 1.0f : 0.0f;
            c[11] = n.subcategory == "weapons" ? 1.0f : 0.0f;
            c[12] = n.subcategory == "ordnance" ? 1.0f : 0.0f;
            c[13] = n.id.rfind("air", 0) == 0 ? 1.0f : 0.0f;    // airfield levels
            c[14] = n.id.rfind("aa", 0) == 0 ? 1.0f : 0.0f;     // AA levels
            c[15] = n.posY / 400.0f;                            // depth in its tree
            nodes.push_back(i);
            cands.push_back(withAir(c));
        }
        m_wish.erase(cid);
        if (!nodes.empty()) {
            const int k = pointer(K_RESEARCH, std::move(cands));
            if (k >= 0) { m_wish[cid] = nodes[(size_t)k]; ++m_count.research; }
        }
    }

    // ── 3. BUILD: one air structure, upgrade or repair a turn ──
    {
        struct B { int pid; const char* type; float cost; int next; };
        std::vector<B> legal;
        for (int pid : owned) {
            for (const char* type : {"airfield", "aa", "air_repair"}) {
                float cost = 0.0f; int next = 0, turns = 0;
                if (!g.upgradeQuote(pid, type, cost, next, turns, cid) || me->treasury < cost) continue;
                bool pending = false;
                for (const PendingUpgrade& pu : g.m_pendingUpgrades) if (pu.provinceId == pid) { pending = true; break; }
                // And what this turn has issued but a buffering sink has not
                // applied yet (see AISystem::pendingAny).
                if (!pending && orders)
                    if (const std::vector<sim::Order>* b = orders->buffered())
                        for (const sim::Order& o : *b)
                            if (const PendingUpgrade* pu = std::get_if<PendingUpgrade>(&o))
                                if (pu->provinceId == pid) { pending = true; break; }
                if (!pending) legal.push_back({pid, type, cost, next});
            }
        }
        thin(legal, kMaxBuildCands, m_rng);   // bound: kMaxBuildCands scored a turn
        if (!legal.empty()) {
            std::vector<std::vector<float>> cands;
            for (const B& b : legal) {
                std::vector<float> c = candBase(K_BUILD);
                const odair::Structure* st = g.airStructureAt(b.pid);
                c[5] = std::strcmp(b.type, "airfield") == 0 ? 1.0f : 0.0f;
                c[6] = std::strcmp(b.type, "aa") == 0 ? 1.0f : 0.0f;
                c[7] = std::strcmp(b.type, "air_repair") == 0 ? 1.0f : 0.0f;
                c[8] = b.next / 3.0f;
                c[9] = st ? st->damage : 0.0f;
                c[10] = me->treasury > 0 ? std::min(1.0f, b.cost / (float)me->treasury) : 1.0f;
                c[11] = front(b.pid);
                auto pp = g.m_provincePopulations.find(b.pid);
                c[12] = pp == g.m_provincePopulations.end() ? 0.0f : lg((double)pp->second) / 16.0f;
                auto ind = g.m_provinceIndustry.find(b.pid);
                c[13] = ind == g.m_provinceIndustry.end() ? 0.0f : ind->second.level / 10.0f;
                int nearOwnAir = 0, nearEnemyAir = 0;
                for (int q : g.provincesWithin(b.pid, 3)) {
                    if (!g.airStructureAt(q)) continue;
                    const int o = ownerOf(q);
                    if (o == cid) ++nearOwnAir; else if (atWar(o)) ++nearEnemyAir;
                }
                c[14] = nearOwnAir / 5.0f;
                c[15] = nearEnemyAir / 5.0f;
                c[16] = g.aircraftBasedAt(b.pid) / 30.0f;
                cands.push_back(withAir(c));
            }
            const int k = pointer(K_BUILD, std::move(cands));
            PendingUpgrade u;
            if (k >= 0 && g.chargeUpgrade(legal[(size_t)k].pid, legal[(size_t)k].type, cid, u)) {
                issue(u);
                ++m_count.builds;
            }
        }
    }

    // ── 4. DESIGN: part by part ──
    {
        auto dit = g.m_countryAirDesigns.find(cid);
        const int designs = dit == g.m_countryAirDesigns.end() ? 0 : (int)dit->second.size();
        bool anyBody = false;
        for (const odair::Part& p : odair::kParts) if (p.kind == odair::P_BODY && g.airResearchHas(cid, p.research)) anyBody = true;
        if (designs < kMaxDesigns && anyBody) {
            odair::Design d;
            std::vector<int> counts((size_t)odair::kPartCount, 0);
            const int STOP = odair::kPartCount;   // step 0: "no new design"; weapon steps: "leave empty"
            float weight = 0.0f, maxW = 0.0f;
            int slots = 0, engines = 1;
            bool abandoned = false;
            for (int step = 0; step < DESIGN_STEPS; ++step) {
                const odair::PartKind kind = step == 0 ? odair::P_BODY : step == 1 ? odair::P_ENGINE
                                           : step == 2 ? odair::P_TANK : step == 3 ? odair::P_ARMOUR : odair::P_WEAPON;
                if (kind == odair::P_WEAPON && step - 4 >= slots) break;
                std::vector<uint8_t> mask((size_t)odair::kPartCount + 1, 0);
                int legalN = 0;
                for (int i = 0; i < odair::kPartCount; ++i) {
                    const odair::Part& p = odair::kParts[i];
                    if (p.kind != kind || !g.airResearchHas(cid, p.research)) continue;
                    // Still fits the airframe, counting what is already in it.
                    const float add = kind == odair::P_ENGINE ? p.weight * engines : p.weight;
                    if (kind != odair::P_BODY && weight + add > maxW + 1e-4f) continue;
                    mask[(size_t)i] = 1; ++legalN;
                }
                if (step == 0 || kind == odair::P_WEAPON) mask[(size_t)STOP] = 1;
                if (legalN == 0 && !mask[(size_t)STOP]) { abandoned = true; break; }
                std::vector<float> in(ctx);
                std::vector<float> st((size_t)designStateSize(), 0.0f);
                st[(size_t)step] = 1.0f;
                for (int i = 0; i < odair::kPartCount; ++i) st[(size_t)DESIGN_STEPS + i] = counts[(size_t)i] / 5.0f;
                st[(size_t)DESIGN_STEPS + odair::kPartCount] = maxW > 0 ? weight / maxW : 0.0f;
                st[(size_t)DESIGN_STEPS + odair::kPartCount + 1] = (slots - std::max(0, step - 4)) / 5.0f;
                in.insert(in.end(), st.begin(), st.end());
                float lp = 0.0f;
                const int a = pickFixed(m_design, in, mask, temperature, epsilon, lp);
                if (record && a >= 0) { Sample s; s.net = 1; s.in = std::move(in); s.mask = mask; s.chosen = a; s.oldLogProb = lp; T.samples.push_back(std::move(s)); }
                if (a < 0) { abandoned = true; break; }
                if (a == STOP) { if (step == 0) abandoned = true; break; }
                const odair::Part& p = odair::kParts[a];
                counts[(size_t)a]++;
                switch (kind) {
                    case odair::P_BODY:   d.body = p.id; weight = p.weight; maxW = p.maxWeight; slots = p.slots; engines = p.engines; break;
                    case odair::P_ENGINE: d.engine = p.id; weight += p.weight * engines; break;
                    case odair::P_TANK:   d.tank = p.id; weight += p.weight; break;
                    case odair::P_ARMOUR: d.armour = p.id; weight += p.weight; break;
                    default:              d.weapons.push_back(p.id); weight += p.weight; break;
                }
            }
            // The game's own verdict: an underpowered or incomplete design is
            // simply not saved. The parts it chose stay recorded, so the turn's
            // outcome teaches the head that this path built nothing.
            if (!abandoned && g.saveAirDesign(cid, d).empty()) ++m_count.designs;
        }
    }

    // ── 5. PRODUCTION ──
    auto fieldsOf = [&]() {
        std::vector<int> f;
        for (const auto& [pid, st] : g.m_provinceAir)
            if (st.kind == odair::AIRFIELD && ownerOf(pid) == cid) f.push_back(pid);
        std::sort(f.begin(), f.end());
        return f;
    };
    for (int n = 0; n < kMaxOrdersPerTurn; ++n) {
        auto dit = g.m_countryAirDesigns.find(cid);
        if (dit == g.m_countryAirDesigns.end() || dit->second.empty()) break;
        struct P { int design, pid, qty; };
        std::vector<P> legal;
        std::vector<int> fields = fieldsOf();
        thin(fields, kMaxBases, m_rng);
        for (const odair::Design& d : dit->second)
            for (int pid : fields)
                for (int qty : {2, 4, 8})
                    if (g.airOrderProblem(cid, d.id, qty, pid).empty()) legal.push_back({d.id, pid, qty});
        if (legal.empty()) break;
        std::vector<std::vector<float>> cands;
        for (const P& p : legal) {
            const odair::Stats s = odair::designStats(*g.airDesign(cid, p.design));
            const odair::Structure* st = g.airStructureAt(p.pid);
            std::vector<float> c = candBase(K_PRODUCE);
            c[5] = s.speed / 1500.0f; c[6] = s.range / 3000.0f; c[7] = s.attack / 12.0f;
            c[8] = s.bombload / 5.0f; c[9] = s.antiShip / 3.0f; c[10] = s.capacity / 40.0f;
            c[11] = s.armour / 12.0f; c[12] = s.reliability;
            c[13 + std::clamp<int>(s.cls, 1, 4) - 1] = 1.0f;        // 13..16 class
            c[17] = p.qty / 8.0f;
            c[18] = me->treasury > 0 ? std::min(1.0f, s.cost * p.qty / (float)me->treasury) : 1.0f;
            c[19] = st ? st->level / 3.0f : 0.0f;
            c[20] = st ? (float)(g.aircraftBasedAt(p.pid) + g.aircraftOrderedFor(p.pid)) /
                             std::max(1, odair::airfieldCapacity(st->level)) : 1.0f;
            c[21] = front(p.pid);
            for (int r = 0; r < odair::R_COUNT && 22 + r < CAND_FEATS; ++r) c[(size_t)22 + r] = s.fit[r];
            cands.push_back(withAir(c));
        }
        const int k = pointer(K_PRODUCE, std::move(cands));
        if (k < 0) break;
        odair::Order o;
        if (g.prepareAirOrder(cid, legal[(size_t)k].design, legal[(size_t)k].qty, legal[(size_t)k].pid, o)) {
            issue(o);
            ++m_count.orders;
        }
    }

    // ── 6. MISSIONS ──
    for (int n = 0; n < kMaxMissionsPerTurn; ++n) {
        std::vector<int> bases;
        for (int pid : fieldsOf()) {
            const odair::Structure* st = g.airStructureAt(pid);
            if (st && odair::usable(*st) && g.aircraftBasedAt(pid) > 0) bases.push_back(pid);
        }
        thin(bases, kMaxBases, m_rng);
        if (bases.empty()) break;
        const auto patrols = g.patrolsByProvince();
        std::vector<odair::Mission> legal;
        std::vector<std::vector<float>> cands;
        for (int base : bases) {
            for (int t = 0; t < odair::M_TYPE_COUNT; ++t) {
                // The package: every free aircraft that can serve the mission.
                odair::Mission m;
                m.countryId = cid; m.type = (odair::MissionType)t; m.basePid = base;
                if (auto it = g.m_provinceAircraft.find(base); it != g.m_provinceAircraft.end())
                    for (const odair::Squadron& s : it->second) {
                        const odair::Design* d = s.countryId == cid ? g.airDesign(cid, s.designId) : nullptr;
                        const int free = d ? g.aircraftAvailable(base, cid, s.designId) : 0;
                        if (free <= 0) continue;
                        const odair::Stats st = odair::designStats(*d);
                        const bool fits = t == odair::M_PATROL ? st.attack > 0
                                        : t == odair::M_PARADROP ? st.capacity > 0
                                        : t == odair::M_SHIP_STRIKE ? st.antiShip > 0 || st.bombload > 0
                                        : st.bombload > 0;
                        if (fits) m.flights.push_back({s.designId, free});
                    }
                const odair::PackageStats full = g.missionPackage(m);
                if (!odair::packageProblem(m.type, full).empty()) continue;
                // Targets: the legal set, thinned by the dice.
                std::vector<odair::Mission> tgts;
                if (t == odair::M_SHIP_STRIKE) {
                    for (const NavyShip& s : g.m_ships) {
                        if (s.health <= 0 || !atWar(s.countryId)) continue;
                        odair::Mission x = m;
                        x.shipLon = (float)s.lon; x.shipLat = (float)s.lat;
                        tgts.push_back(x);
                    }
                } else {
                    const float reach = t == odair::M_PATROL ? full.range * 0.5f : full.range * 0.5f;
                    for (const auto& [pid, p] : g.m_provinces.getAllProvinces()) {
                        const bool ok = t == odair::M_PATROL ? (p.countryId == cid || g.alliedCids(p.countryId, cid))
                                                             : atWar(p.countryId);
                        if (!ok || (t == odair::M_MONUMENT && !g.m_monuments.count(pid))) continue;
                        if (g.provinceDistanceKm(base, pid) > reach) continue;
                        odair::Mission x = m;
                        x.targetPid = pid;
                        tgts.push_back(x);
                    }
                }
                thin(tgts, kMaxTargetsPerBase, m_rng);
                for (odair::Mission& x : tgts) {
                    if (!g.missionProblem(x).empty()) continue;
                    // The route's expected losses, from the resolver's own numbers
                    // -- reckoned, under fog, from what THIS country can see, as
                    // the player's heatmap is. The resolver itself uses the truth,
                    // and so does this under OD_FOG_AI_TRUTH, like the AI's lens:
                    // fogAiReadsTruth against no country is exactly that switch
                    // (and a country that has no fog of its own).
                    const bool seenOnly = g.m_fogOfWar && !g.fogAiReadsTruth(cid, -1);
                    float loss = 0.0f;
                    if (t != odair::M_PATROL) {
                        auto bc = g.m_provinceCenters.find(base);
                        if (bc != g.m_provinceCenters.end()) {
                            float survive = 1.0f;
                            for (int q : g.routeProvinces(bc->second, g.missionTargetPoint(x)))
                                if (q != base) survive *= 1.0f - g.crossingLoss(cid, q, full, seenOnly, &patrols, nullptr);
                            loss = 1.0f - survive;
                        }
                    }
                    for (float share : {0.5f, 1.0f}) {
                        odair::Mission y = x;
                        for (odair::Flight& f : y.flights) f.count = std::max(1, (int)std::lround(f.count * share));
                        const odair::PackageStats p = g.missionPackage(y);
                        std::vector<float> c = candBase(K_MISSION);
                        c[(size_t)5 + t] = 1.0f;                                   // 5..9 type
                        c[10] = share;
                        c[11] = full.range > 0 ? g.missionDistanceKm(y) / full.range : 1.0f;
                        c[12] = loss;
                        c[13] = lg(p.planes) / 4.0f;
                        c[14] = lg(p.attack) / 6.0f;
                        c[15] = lg(p.bombload) / 4.0f;
                        c[16] = lg(p.capacity) / 5.0f;
                        if (y.targetPid > 0) {
                            long long troops = 0, mine = 0;
                            if (auto a = g.m_provinceArmies.find(y.targetPid); a != g.m_provinceArmies.end())
                                for (const ArmyUnit& u : a->second) (u.countryId == cid ? mine : troops) += u.count;
                            c[17] = lg((double)troops) / 14.0f;
                            c[18] = lg((double)mine) / 14.0f;
                            auto ind = g.m_provinceIndustry.find(y.targetPid);
                            if (ind != g.m_provinceIndustry.end()) { c[19] = ind->second.level / 10.0f; c[20] = ind->second.fortification / 6.0f; }
                            if (const odair::Structure* ts = g.airStructureAt(y.targetPid)) {
                                c[21] = ts->kind == odair::AIRFIELD ? ts->level / 3.0f : 0.0f;
                                c[22] = ts->kind == odair::AA ? ts->level / 3.0f : 0.0f;
                            }
                            c[23] = g.aircraftBasedAt(y.targetPid) / 30.0f;
                            if (auto mon = g.m_monuments.find(y.targetPid); mon != g.m_monuments.end()) c[24] = mon->second.level / 3.0f;
                            c[25] = front(y.targetPid);
                        } else {
                            const int si = g.shipNearForStrike(y);
                            if (si >= 0) { c[26] = g.m_ships[(size_t)si].health / 100.0f; c[27] = g.m_ships[(size_t)si].crew > 0 ? 1.0f : 0.0f; }
                        }
                        legal.push_back(y);
                        cands.push_back(withAir(c));
                    }
                }
            }
        }
        if (legal.empty()) break;
        const int k = pointer(K_MISSION, std::move(cands));
        if (k < 0) break;
        odair::Mission m = legal[(size_t)k];
        if (g.prepareAirMission(m)) {
            issue(std::move(m));
            ++m_count.missions;
        }
    }

    if (record && !T.samples.empty()) {
        auto& q = m_pending[cid];
        q.push_back(std::move(T));
        while (q.size() > kMaxPendingTurns) q.pop_front();
    }
}

// ── LEARNING ────────────────────────────────────────────────────────────────

void AirBrain::credit(int cid, float reward, const std::vector<float>* nextFeatures, Game* g) {
    if (!enabled()) return;
    auto it = m_pending.find(cid);
    if (it == m_pending.end() || it->second.empty()) return;
    // The oldest turn still waiting is the one this outcome belongs to.
    Turn t = std::move(it->second.front());
    it->second.pop_front();
    if (!std::isfinite(reward)) return;
    m_rMean = 0.99f * m_rMean + 0.01f * reward;
    const float dev = reward - m_rMean;
    m_rVar = 0.99f * m_rVar + 0.01f * dev * dev;
    float norm = std::clamp(dev / std::sqrt(m_rVar + 1e-4f), -3.0f, 3.0f);
    // One-step bootstrap from the turn that follows, if there is one: the
    // value of a bomber is mostly in the turns after it is built.
    if (nextFeatures && !it->second.empty()) {
        const std::vector<float>& v = m_value.forward(it->second.front().valueIn);
        if (!v.empty() && std::isfinite(v[0])) norm += kGamma * v[0];
    }
    (void)g;
    t.target = std::clamp(norm, -6.0f, 6.0f);
    t.credited = true;
    if (m_ready.size() < kMaxReady) m_ready.push_back(std::move(t));
}

void AirBrain::train(float lr) {
    if (!enabled() || m_ready.empty()) return;
    NeuralNet::Scratch sv, sb, sd, sc;
    m_value.initScratch(sv); m_budget.initScratch(sb); m_design.initScratch(sd); m_cand.initScratch(sc);
    for (Turn& t : m_ready) {
        m_value.forwardInto(sv, t.valueIn);
        const float base = sv.acts.back().empty() ? 0.0f : sv.acts.back()[0];
        const float adv = std::clamp(t.target - base, -3.0f, 3.0f);
        m_value.accumulateValueInto(sv, t.target);
        for (Sample& s : t.samples) {
            if (s.net == 0 || s.net == 1) {
                NeuralNet& net = s.net == 0 ? m_budget : m_design;
                NeuralNet::Scratch& sc2 = s.net == 0 ? sb : sd;
                net.forwardInto(sc2, s.in);
                net.accumulatePPOInto(sc2, s.chosen, adv, s.oldLogProb, kPpoClip, kEntropy, &s.mask);
            } else if (s.cands.size() > 1) {
                // The PPO surrogate over a candidate set: the ratio is taken on
                // the chosen candidate's probability, and a clipped sample
                // contributes nothing, exactly as in the fixed-head case.
                std::vector<float> scores(s.cands.size(), 0.0f);
                for (size_t i = 0; i < s.cands.size(); ++i) {
                    m_cand.forwardInto(sc, s.cands[i]);
                    const auto& o = sc.acts.back();
                    scores[i] = o.empty() || !std::isfinite(o[0]) ? 0.0f : o[0];
                }
                std::vector<float> probs;
                NeuralNet::softmax(scores, 1.0f, probs);
                const float pa = std::max(1e-8f, probs[(size_t)s.chosen]);
                const float ratio = std::exp(std::log(pa) - s.oldLogProb);
                if ((adv > 0 && ratio > 1.0f + kPpoClip) || (adv < 0 && ratio < 1.0f - kPpoClip)) continue;
                for (size_t i = 0; i < s.cands.size(); ++i) {
                    const float gi = adv * ratio * (probs[i] - (i == (size_t)s.chosen ? 1.0f : 0.0f));
                    m_cand.forwardInto(sc, s.cands[i]);
                    m_cand.accumulateOutputGradInto(sc, gi);
                }
            }
        }
        ++m_trained;
    }
    m_value.mergeScratch(sv); m_budget.mergeScratch(sb); m_design.mergeScratch(sd); m_cand.mergeScratch(sc);
    m_value.flushBatch(lr); m_budget.flushBatch(lr); m_design.flushBatch(lr); m_cand.flushBatch(lr);
    m_ready.clear();
}

void AirBrain::forget() {
    m_pending.clear();
    m_ready.clear();
    m_wish.clear();
}

// ── THE FILE ────────────────────────────────────────────────────────────────
//
// "ODAB", a version byte, then the four nets as length-prefixed NeuralNet
// blobs, then the reward statistics. Its own file beside the model, so the
// model's format -- and every reader of it -- is untouched.

namespace {
void put32(std::vector<uint8_t>& out, uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back((uint8_t)(v >> (8 * i))); }
bool get32(const std::vector<uint8_t>& b, size_t& at, uint32_t& v) {
    if (at + 4 > b.size()) return false;
    v = 0;
    for (int i = 0; i < 4; ++i) v |= (uint32_t)b[at + i] << (8 * i);
    at += 4;
    return true;
}
}  // namespace

bool AirBrain::save(const std::string& path) const {
    std::vector<uint8_t> out = {'O', 'D', 'A', 'B', 1};
    for (const NeuralNet* n : {&m_budget, &m_design, &m_cand, &m_value}) {
        std::vector<uint8_t> b;
        n->serialize(b);
        put32(out, (uint32_t)b.size());
        out.insert(out.end(), b.begin(), b.end());
    }
    uint32_t bits;
    std::memcpy(&bits, &m_rMean, 4); put32(out, bits);
    std::memcpy(&bits, &m_rVar, 4); put32(out, bits);
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    const size_t w = std::fwrite(out.data(), 1, out.size(), f);
    std::fclose(f);
    if (w != out.size()) { std::remove(tmp.c_str()); return false; }
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

bool AirBrain::load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (b.size() < 5 || std::memcmp(b.data(), "ODAB", 4) != 0 || b[4] != 1) {
        fprintf(stderr, "[AI] air brain: %s is not an air brain file -- starting fresh\n", path.c_str());
        return false;
    }
    size_t at = 5;
    // Into copies first: a file that fails half way must not leave half a brain.
    NeuralNet nets[4] = {m_budget, m_design, m_cand, m_value};
    for (NeuralNet& n : nets) {
        uint32_t len = 0;
        if (!get32(b, at, len) || at + len > b.size() || !n.deserialize(b.data() + at, len)) {
            fprintf(stderr, "[AI] air brain: %s does not match this build -- starting fresh\n", path.c_str());
            return false;
        }
        at += len;
    }
    uint32_t mean = 0, var = 0;
    if (get32(b, at, mean) && get32(b, at, var)) {
        std::memcpy(&m_rMean, &mean, 4);
        std::memcpy(&m_rVar, &var, 4);
        if (!std::isfinite(m_rMean)) m_rMean = 0.0f;
        if (!(m_rVar > 1e-6f) || !std::isfinite(m_rVar)) m_rVar = 1.0f;
    }
    m_budget = nets[0]; m_design = nets[1]; m_cand = nets[2]; m_value = nets[3];
    return true;
}

bool AirBrain::blendToward(const AirBrain& o, float share) {
    bool ok = m_budget.blendToward(o.m_budget, share);
    ok &= m_design.blendToward(o.m_design, share);
    ok &= m_cand.blendToward(o.m_cand, share);
    ok &= m_value.blendToward(o.m_value, share);
    m_rMean = (1.0f - share) * m_rMean + share * o.m_rMean;
    m_rVar = (1.0f - share) * m_rVar + share * o.m_rVar;
    return ok;
}

long long AirBrain::paramCount() const {
    return (long long)m_budget.paramCount() + m_design.paramCount() + m_cand.paramCount() + m_value.paramCount();
}
