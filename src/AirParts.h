#pragma once
// ═══ AIRCRAFT: PARTS, DESIGNS, ROLE FIT ══════════════════════════════════════
//
// Phase 3 of docs/design/military-budget-and-air-plan.md. A country researches
// PARTS, puts them together into DESIGNS, and orders designs built at its
// airfields. A design is only a list of part ids -- every number it has
// (speed, range, attack, bombload, what it costs) is derived here, on demand,
// and never stored, so a design in a save cannot disagree with the catalogue.
//
// ── THE POINT OF THE WHOLE MECHANIC: ROLE FIT ──
//
// A design is scored 0..1 against each of five roles -- interception, escort,
// strategic bombing, ship strike, paradrop -- and no design can be good at all
// of them. Three things make that true rather than hoped:
//
//   * the airframe's class gates the roles outright (a transport cannot
//     intercept, a fighter airframe carries little bombload, see classFit)
//   * everything weighs something, and weight costs speed and range, so the
//     bomb bay that makes a bomber is what makes it a poor interceptor
//   * slots are few, so a gun in a slot is a bomb rack that is not there
//
// Pure functions, no Game, for the same reason as src/AirStructures.h: one
// copy of every number, read by the designer, the production queue, the turn
// and tests/air_parts_test.cpp.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace odair {

enum PartKind : unsigned char { P_BODY = 0, P_ENGINE, P_TANK, P_ARMOUR, P_WEAPON, P_KIND_COUNT };

/** What an airframe is for. Decides which airfield it needs and which roles it can fill. */
enum BodyClass : unsigned char { C_NONE = 0, C_TRAINER, C_TRANSPORT, C_FIGHTER, C_BOMBER };

enum Role : unsigned char { R_INTERCEPT = 0, R_ESCORT, R_BOMBING, R_SHIP_STRIKE, R_PARADROP, R_COUNT };

struct Part {
    const char* id;
    const char* name;
    PartKind    kind;
    const char* research;     // the research node that unlocks it; "" = always available
    float cost;               // to build one aircraft with it
    float weight;             // tonnes
    // Airframes
    BodyClass cls = C_NONE;
    float aero = 0;           // speed per unit of power-to-weight
    int   slots = 0;          // weapon slots
    float maxWeight = 0;      // all-up weight it can lift
    int   capacity = 0;       // paratroopers carried (transports)
    int   engines = 1;        // how many of the engine part it takes
    // Engines
    float power = 0;
    float economy = 0;        // km per unit of fuel, per tonne flown
    // Tanks
    float fuel = 0;
    // Everything that fights
    float armour = 0;
    float attack = 0;         // air-to-air
    float bombload = 0;       // tonnes of bombs carried
    float antiShip = 0;       // torpedoes: counted only against ships
    float reliability = 1.0f; // 0..1; airframes and engines multiply together
};

// ── THE CATALOGUE ───────────────────────────────────────────────────────────
//
// Order is display order in the designer's pickers, nothing else: designs and
// saves name parts by id. Append freely; never rename an id.
//
//            id                name                     kind      research        cost wt
inline const Part kParts[] = {
    // Airframes. Weight is the empty airframe; maxWeight is what it can lift
    // including itself.
    {"body_trainer", "Trainer airframe", P_BODY, "ap_trainer", 4, 1.2f, C_TRAINER, 0.80f, 1, 2.6f, 0, 1},
    {"body_fighter1", "Monoplane fighter", P_BODY, "ap_fighter1", 8, 2.0f, C_FIGHTER, 1.00f, 2, 4.0f, 0, 1},
    {"body_fighter2", "Heavy fighter", P_BODY, "ap_fighter2", 14, 3.2f, C_FIGHTER, 0.95f, 4, 8.0f, 0, 2},
    {"body_fighter3", "Jet fighter airframe", P_BODY, "ap_fighter3", 24, 4.0f, C_FIGHTER, 1.30f, 4, 9.0f, 0, 1},
    {"body_bomber1", "Medium bomber", P_BODY, "ap_bomber1", 16, 5.0f, C_BOMBER, 0.85f, 3, 13.0f, 0, 2},
    {"body_bomber2", "Heavy bomber", P_BODY, "ap_bomber2", 28, 9.0f, C_BOMBER, 0.80f, 5, 26.0f, 0, 4},
    {"body_bomber3", "Jet bomber", P_BODY, "ap_bomber3", 40, 10.0f, C_BOMBER, 1.10f, 4, 26.0f, 0, 2},
    {"body_transport1", "Transport airframe", P_BODY, "ap_transport1", 10, 6.0f, C_TRANSPORT, 0.80f, 0, 13.0f, 20, 2},
    {"body_transport2", "Heavy transport", P_BODY, "ap_transport2", 18, 10.0f, C_TRANSPORT, 0.80f, 1, 22.0f, 40, 4},

    // Engines.
    {"eng_piston1",   "Piston engine",          P_ENGINE, "ap_engine1",  3, 0.6f, C_NONE, 0, 0, 0, 0, 1, 1200, 6.0f, 0, 0, 0, 0, 0, 0.90f},
    {"eng_piston2",   "Supercharged piston",    P_ENGINE, "ap_engine2",  5, 0.8f, C_NONE, 0, 0, 0, 0, 1, 2000, 5.5f, 0, 0, 0, 0, 0, 0.88f},
    {"eng_radial",    "Radial engine",          P_ENGINE, "ap_engine3",  4, 0.9f, C_NONE, 0, 0, 0, 0, 1, 1700, 7.0f, 0, 0, 0, 0, 0, 0.92f},
    {"eng_jet1",      "Turbojet",               P_ENGINE, "ap_engine4", 12, 1.2f, C_NONE, 0, 0, 0, 0, 1, 6000, 3.0f, 0, 0, 0, 0, 0, 0.80f},
    {"eng_jet2",      "Turbofan",               P_ENGINE, "ap_engine5", 18, 1.6f, C_NONE, 0, 0, 0, 0, 1, 9000, 5.0f, 0, 0, 0, 0, 0, 0.90f},

    // Fuel.
    {"tank_small",    "Small fuel tank",        P_TANK, "ap_tank1", 1, 0.3f, C_NONE, 0, 0, 0, 0, 1, 0, 0,  300},
    {"tank_long",     "Long-range tank",        P_TANK, "ap_tank2", 2, 0.8f, C_NONE, 0, 0, 0, 0, 1, 0, 0,  800},
    {"tank_drop",     "Drop tanks",             P_TANK, "ap_tank3", 3, 1.4f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 1500},
    {"tank_wing",     "Wing tanks",             P_TANK, "ap_tank4", 5, 3.0f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 3500},

    // Armour. "None" is free and needs nothing: a design does not need armour.
    {"arm_none",      "No armour",              P_ARMOUR, "",           0, 0.0f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 0, 0},
    {"arm_cockpit",   "Armoured cockpit",       P_ARMOUR, "ap_armour1", 2, 0.3f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 0, 2},
    {"arm_sealing",   "Self-sealing tanks",     P_ARMOUR, "ap_armour2", 4, 0.7f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 0, 4},
    {"arm_plate",     "Armour plate",           P_ARMOUR, "ap_armour3", 7, 1.6f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 0, 7},

    // Weapons. A rack's weight includes the bombs it carries.
    {"wpn_mg",        "Machine gun",            P_WEAPON, "ap_gun1",  1, 0.1f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 0, 0,  2.0f},
    {"wpn_hmg",       "Heavy machine gun",      P_WEAPON, "ap_gun2",  2, 0.2f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 0, 0,  3.5f},
    {"wpn_cannon",    "Autocannon",             P_WEAPON, "ap_gun3",  4, 0.4f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 0, 0,  6.0f},
    {"wpn_missile",   "Air-to-air missiles",    P_WEAPON, "ap_gun4",  8, 0.3f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 0, 0, 10.0f},
    {"wpn_rack_light","Light bomb rack",        P_WEAPON, "ap_rack1", 2, 0.6f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0.5f},
    {"wpn_bay",       "Bomb bay",               P_WEAPON, "ap_rack2", 4, 1.6f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1.5f},
    {"wpn_bay_heavy", "Heavy bomb bay",         P_WEAPON, "ap_rack3", 7, 3.4f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 3.5f},
    {"wpn_torpedo",   "Aerial torpedo",         P_WEAPON, "ap_rack4", 5, 1.0f, C_NONE, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0.0f, 1.5f},
};
inline constexpr int kPartCount = (int)(sizeof(kParts) / sizeof(kParts[0]));

// A table, not a scan. autoDesign rates hundreds of thousands of candidates
// and every rating looks each part up by name several times; comparing the
// name against the catalogue one entry at a time was more than half of a
// world's load on a slow machine (on Scratch, most of half an hour).
inline const Part* findPart(const std::string& id) {
    static const std::unordered_map<std::string, const Part*> byId = [] {
        std::unordered_map<std::string, const Part*> m;
        for (const Part& p : kParts) m.emplace(p.id, &p);   // first entry wins, as the scan did
        return m;
    }();
    auto it = byId.find(id);
    return it == byId.end() ? nullptr : it->second;
}

/** Slower than this, km/h, and a design is refused as underpowered. */
inline constexpr float kMinSpeed = 180.0f;

/** The most weapon slots any airframe has; bounds a design off the wire. */
inline constexpr int kMaxSlots = 5;

// ── DESIGNS ─────────────────────────────────────────────────────────────────

struct Design {
    int id = 0;               // per country, never reused while anything names it
    std::string name;
    std::string body, engine, tank, armour = "arm_none";
    std::vector<std::string> weapons;   // empty strings are empty slots
};

struct Stats {
    BodyClass cls = C_NONE;
    float weight = 0, maxWeight = 0;
    float speed = 0;          // km/h
    float range = 0;          // km
    float attack = 0, bombload = 0, antiShip = 0, armour = 0;
    float reliability = 0;
    int   capacity = 0;
    float cost = 0;           // to build one
    float upkeep = 0;         // per aircraft per turn, before the air budget
    int   buildTurns = 0;     // for the first aircraft of an order
    int   airfieldLevel = 0;  // the lowest airfield that can build and base it
    float fit[R_COUNT] = {};  // 0..1 per role
};

inline int requiredAirfieldLevel(BodyClass c) {
    switch (c) {
        case C_TRAINER: case C_TRANSPORT: return 1;
        case C_FIGHTER: return 2;
        case C_BOMBER:  return 3;
        default:        return 99;
    }
}

/** How many aircraft an airfield of each level can base. */
inline int airfieldCapacity(int level) {
    static constexpr int CAP[4] = {0, 12, 30, 60};
    return CAP[std::clamp(level, 0, 3)];
}

/** Running cost of one aircraft, as a share of its build price. */
inline constexpr float kUpkeepShare = 0.02f;   // 0.04 until 1.4.1b

namespace detail {
inline float sat(float x, float good) { return good > 0 ? std::clamp(x / good, 0.0f, 1.0f) : 0.0f; }
/** How much of a role an airframe class can fill at all. */
inline float classFit(BodyClass c, Role r) {
    //                             intercept escort bombing ship  paradrop
    static constexpr float T[5][R_COUNT] = {
        /* none      */ {0.0f, 0.0f, 0.0f, 0.0f, 0.0f},
        /* trainer   */ {0.45f, 0.30f, 0.15f, 0.25f, 0.0f},
        /* transport */ {0.0f, 0.0f, 0.10f, 0.0f, 1.0f},
        /* fighter   */ {1.0f, 1.0f, 0.35f, 0.75f, 0.0f},
        /* bomber    */ {0.15f, 0.20f, 1.0f, 1.0f, 0.10f},
    };
    return T[std::min<int>(c, 4)][r];
}
}  // namespace detail

/**
 * Why this design cannot be built, or "" if it can. `has(researchId)` answers
 * whether the country has the research; pass nothing to check shape only.
 */
template <typename HasResearch>
inline std::string designProblem(const Design& d, HasResearch has) {
    const Part* b = findPart(d.body);
    const Part* e = findPart(d.engine);
    const Part* t = findPart(d.tank);
    const Part* a = findPart(d.armour.empty() ? std::string("arm_none") : d.armour);
    if (!b || b->kind != P_BODY)   return "No airframe";
    if (!e || e->kind != P_ENGINE) return "No engine";
    if (!t || t->kind != P_TANK)   return "No fuel tank";
    if (!a || a->kind != P_ARMOUR) return "Unknown armour";
    int used = 0;
    for (const std::string& w : d.weapons) {
        if (w.empty()) continue;
        const Part* p = findPart(w);
        if (!p || p->kind != P_WEAPON) return "Unknown weapon";
        ++used;
        if (*p->research && !has(std::string(p->research))) return "A part is not researched";
    }
    if (used > b->slots) return "More weapons than the airframe has slots";
    for (const Part* p : {b, e, t, a})
        if (*p->research && !has(std::string(p->research))) return "A part is not researched";
    float w = b->weight + e->weight * b->engines + t->weight + a->weight;
    for (const std::string& id : d.weapons) if (const Part* p = id.empty() ? nullptr : findPart(id)) w += p->weight;
    if (w > b->maxWeight + 1e-4f) return "Too heavy for the airframe";
    // An airframe that can lift the load but not move it: 90 km/h bombers
    // are what a role score that ignored speed used to suggest.
    if (b->aero * e->power * b->engines / std::max(0.5f, w) < kMinSpeed) return "Underpowered: too slow to fly a mission";
    return "";
}
inline std::string designProblem(const Design& d) {
    return designProblem(d, [](const std::string&) { return true; });
}

/** Everything a design is, derived from its parts. Zeroes for a design that does not hold together. */
inline Stats designStats(const Design& d) {
    Stats s;
    if (!designProblem(d).empty()) {
        // Still report weight and class, so the designer can say how far over it is.
        if (const Part* b = findPart(d.body); b && b->kind == P_BODY) {
            s.cls = b->cls; s.maxWeight = b->maxWeight; s.weight = b->weight;
            s.airfieldLevel = requiredAirfieldLevel(b->cls);
        }
        const Part* bb = findPart(d.body);
        const int n = bb && bb->kind == P_BODY ? bb->engines : 1;
        if (const Part* p = findPart(d.engine)) s.weight += p->weight * n;
        for (const std::string* id : {&d.tank, &d.armour})
            if (const Part* p = findPart(*id)) s.weight += p->weight;
        for (const std::string& id : d.weapons) if (const Part* p = id.empty() ? nullptr : findPart(id)) s.weight += p->weight;
        return s;
    }
    const Part* b = findPart(d.body);
    const Part* e = findPart(d.engine);
    const Part* t = findPart(d.tank);
    const Part* a = findPart(d.armour.empty() ? std::string("arm_none") : d.armour);
    s.cls = b->cls;
    s.maxWeight = b->maxWeight;
    s.capacity = b->capacity;
    s.weight = b->weight + e->weight * b->engines + t->weight + a->weight;
    s.cost = b->cost + e->cost * b->engines + t->cost + a->cost;
    s.armour = b->armour + a->armour;
    // Airframes are given a base armour by class: a bomber's structure soaks
    // more than a trainer's whatever is bolted to it.
    s.armour += b->cls == C_BOMBER ? 3.0f : b->cls == C_TRANSPORT ? 1.0f : b->cls == C_FIGHTER ? 1.0f : 0.0f;
    for (const std::string& id : d.weapons) {
        const Part* p = id.empty() ? nullptr : findPart(id);
        if (!p) continue;
        s.weight += p->weight;
        s.cost += p->cost;
        s.attack += p->attack;
        s.bombload += p->bombload;
        s.antiShip += p->antiShip;
    }
    s.speed = b->aero * e->power * b->engines / std::max(0.5f, s.weight);
    // 3.0 since 1.4.1b (was 1.6). At 1.6 a medium bomber on a small tank flew
    // 440 km, a 220 km strike radius: short of the next province's centre in
    // most of the world, so the first bomber a player built reached nothing.
    s.range = t->fuel * e->economy / std::max(0.5f, s.weight) * 3.0f;
    s.reliability = std::clamp(b->reliability * e->reliability, 0.0f, 1.0f);
    s.upkeep = s.cost * kUpkeepShare;
    s.buildTurns = std::clamp(1 + (int)(s.cost / 40.0f), 1, 4);   // /25, up to 6, until 1.4.1b
    s.airfieldLevel = requiredAirfieldLevel(s.cls);

    using detail::sat;
    using detail::classFit;
    float raw[R_COUNT];
    // Speeds are judged against jets, so a piston fighter is a fair
    // interceptor and a jet a good one -- research has to show in the score.
    raw[R_INTERCEPT]   = 0.45f * sat(s.speed, 1000) + 0.40f * sat(s.attack, 12) + 0.15f * sat(s.armour, 6);
    raw[R_ESCORT]      = 0.40f * sat(s.range, 1600) + 0.35f * sat(s.attack, 10) + 0.25f * sat(s.speed, 900);
    raw[R_BOMBING]     = 0.40f * sat(s.bombload, 5) + 0.25f * sat(s.range, 2200) + 0.15f * sat(s.armour, 10) +
                         0.20f * sat(s.speed, 600);
    raw[R_SHIP_STRIKE] = 0.45f * sat(s.antiShip + 0.5f * s.bombload, 2.0f) + 0.30f * sat(s.speed, 500) +
                         0.25f * sat(s.range, 1200);
    raw[R_PARADROP]    = 0.65f * sat((float)s.capacity, 40) + 0.35f * sat(s.range, 1500);
    // A fighter with nothing to fight with intercepts nothing, a bomber with
    // no bombs bombs nothing: the role's defining stat must be non-zero.
    if (s.attack <= 0) raw[R_INTERCEPT] = raw[R_ESCORT] = 0;
    if (s.bombload <= 0) raw[R_BOMBING] = 0;
    if (s.antiShip <= 0 && s.bombload <= 0) raw[R_SHIP_STRIKE] = 0;
    if (s.capacity <= 0) raw[R_PARADROP] = 0;
    for (int r = 0; r < R_COUNT; ++r)
        s.fit[r] = std::clamp(raw[r] * classFit(s.cls, (Role)r) * (0.5f + 0.5f * s.reliability), 0.0f, 1.0f);
    return s;
}

inline const char* roleKey(Role r) {
    static const char* K[R_COUNT] = {"intercept", "escort", "bombing", "ship_strike", "paradrop"};
    return r < R_COUNT ? K[r] : "";
}
inline const char* roleName(Role r) {
    static const char* N[R_COUNT] = {"Interception", "Escort", "Strategic bombing", "Ship strike", "Paradrop"};
    return r < R_COUNT ? N[r] : "";
}
/** What an auto-design for a role is called: "Interceptor Mk 3". */
inline const char* roleNoun(Role r) {
    static const char* N[R_COUNT] = {"Interceptor", "Escort fighter", "Bomber", "Strike aircraft", "Transport"};
    return r < R_COUNT ? N[r] : "";
}
inline const char* className(BodyClass c) {
    switch (c) {
        case C_TRAINER: return "Trainer";
        case C_TRANSPORT: return "Transport";
        case C_FIGHTER: return "Fighter";
        case C_BOMBER: return "Bomber";
        default: return "";
    }
}

// ── AUTO-DESIGN ─────────────────────────────────────────────────────────────
//
// The best design for one role from the parts a country has. Used by the
// designer's "Suggest" buttons now, and by the AI and the maps' starting air
// forces later (plan, Phases 5 and 6).
//
// EXHAUSTIVE, NOT SEARCHED, and therefore deterministic without any seed:
// every airframe whose class can fill the role at all, every engine, tank and
// armour, and every multiset of weapons up to the slot count. The catalogue
// is small enough that this is a few hundred thousand cheap evaluations at
// most. Ties go to the cheaper design, then to the earlier catalogue entry,
// so the same research always suggests the same aircraft. Returns false when
// nothing researched can fill the role.
namespace detail {
// What autoDesign found, by role and by which parts were on offer. The search
// depends on nothing else, so every country with the same research gets the
// same answer -- and a map hands most countries the same research, which made
// the starting air forces the same search run a few hundred times over.
struct AutoDesignMemo {
    std::mutex mu;
    std::unordered_map<std::string, std::pair<bool, Design>> found;
};
inline AutoDesignMemo& autoDesignMemo() { static AutoDesignMemo m; return m; }
}  // namespace detail

template <typename Ok>
inline bool autoDesignSearch(Role role, Ok ok, Design& out);

template <typename HasResearch>
inline bool autoDesign(Role role, HasResearch has, Design& out) {
    auto ok = [&](const Part& p) { return !*p.research || has(std::string(p.research)); };
    std::string key(1, (char)('A' + (int)role));
    for (const Part& p : kParts) key += ok(p) ? '1' : '0';
    {
        detail::AutoDesignMemo& m = detail::autoDesignMemo();
        std::lock_guard<std::mutex> lock(m.mu);
        if (auto it = m.found.find(key); it != m.found.end()) {
            if (it->second.first) out = it->second.second;
            return it->second.first;
        }
    }
    Design best;
    const bool any = autoDesignSearch(role, ok, best);
    {
        detail::AutoDesignMemo& m = detail::autoDesignMemo();
        std::lock_guard<std::mutex> lock(m.mu);
        m.found.emplace(std::move(key), std::make_pair(any, best));
    }
    if (any) out = best;
    return any;
}

template <typename Ok>
inline bool autoDesignSearch(Role role, Ok ok, Design& out) {
    std::vector<const Part*> bodies, engines, tanks, armours, weapons;
    for (const Part& p : kParts) {
        if (!ok(p)) continue;
        switch (p.kind) {
            case P_BODY:   if (detail::classFit(p.cls, role) >= 0.3f) bodies.push_back(&p); break;
            case P_ENGINE: engines.push_back(&p); break;
            case P_TANK:   tanks.push_back(&p); break;
            case P_ARMOUR: armours.push_back(&p); break;
            // Only weapons that count toward the role: a bomb rack adds
            // nothing to an interceptor but weight, so trying it is waste
            // the exhaustive search would discard anyway.
            case P_WEAPON: {
                const bool gun = p.attack > 0, ord = p.bombload > 0 || p.antiShip > 0;
                if ((role == R_INTERCEPT || role == R_ESCORT) ? gun
                    : role == R_BOMBING ? p.bombload > 0
                    : role == R_SHIP_STRIKE ? ord : false)
                    weapons.push_back(&p);
                break;
            }
            default: break;
        }
    }
    if (bodies.empty() || engines.empty() || tanks.empty() || armours.empty()) return false;

    float bestFit = 0.0f, bestCost = 0.0f;
    bool found = false;
    Design cand;
    std::vector<int> pick;   // weapon indices, nondecreasing; -1 = empty slot
    for (const Part* b : bodies) {
        const int slots = b->slots;
        for (const Part* e : engines)
        for (const Part* t : tanks)
        for (const Part* a : armours) {
            const float baseW = b->weight + e->weight * b->engines + t->weight + a->weight;
            if (baseW > b->maxWeight) continue;
            // Every multiset of weapons of size 0..slots, as a nondecreasing
            // index sequence where -1 (empty) sorts first.
            pick.assign((size_t)slots, -1);
            const int nW = (int)weapons.size();
            while (true) {
                cand.body = b->id; cand.engine = e->id; cand.tank = t->id; cand.armour = a->id;
                cand.weapons.clear();
                for (int i : pick) if (i >= 0) cand.weapons.push_back(weapons[(size_t)i]->id);
                const Stats s = designStats(cand);
                const float f = s.fit[role];
                if (f > 0.0f && (!found || f > bestFit + 1e-5f ||
                                 (std::fabs(f - bestFit) <= 1e-5f && s.cost < bestCost - 1e-4f))) {
                    out = cand; bestFit = f; bestCost = s.cost; found = true;
                }
                // Next nondecreasing sequence over {-1, 0..nW-1}.
                int k = slots - 1;
                while (k >= 0 && pick[(size_t)k] == nW - 1) --k;
                if (k < 0) break;
                const int v = pick[(size_t)k] + 1;
                for (int j = k; j < slots; ++j) pick[(size_t)j] = v;
            }
        }
    }
    return found;
}

// ── PRODUCTION ──────────────────────────────────────────────────────────────

/** Largest order a single click can place, and the most an order can be nudged to. */
inline constexpr int kMaxOrderQuantity = 60;

/** Turns to deliver `qty` of a design whose first takes `unitTurns`: a line, not a batch of one-offs. */
inline int orderTurns(int unitTurns, int qty) {
    if (qty <= 0) return 0;
    return std::clamp(unitTurns + (qty - 1) / 4, 1, 20);
}

}  // namespace odair

namespace odair {

/** Aircraft of one design, parked at one airfield. */
struct Squadron {
    int countryId = 0;
    int designId = 0;
    int count = 0;
};

/**
 * A production order: `quantity` of one design, to be delivered to one
 * airfield. A rebase is the same record with `fromPid` set and nothing paid:
 * aircraft already built, in the air for a turn between two airfields. Paid IN FULL when placed, refunded in full if cancelled before
 * delivery, lost if the airfield is lost. The countdown pauses while the
 * airfield is out of service.
 */
struct Order {
    int id = 0;             // unique in the world, for cancelling one order of several alike
    int countryId = 0;
    int designId = 0;
    int quantity = 0;
    int pid = 0;            // the destination airfield
    int turnsLeft = 0;
    float paid = 0.0f;
    int fromPid = 0;        // a REBASE: the airfield the aircraft left; 0 for a production order
};

}  // namespace odair
