#pragma once
// The sector tax book: what each country has set as its tax or subsidy on each
// specialised resource, and what is actually in force.
//
// It was two maps on Game, written by six Game methods and read by three other
// files, so nothing about it could be checked without building a whole Game.
// The state and its rules now live here, and Game keeps thin wrappers that
// supply the two things only a Game knows: the doctrine ceilings for a country
// (`room`), and which caches to clear when a rate in force moves.
//
// A RATE IS A TARGET, NOT A SWITCH. What the player sets is the target; what is
// charged is the rate in force, which advance() walks towards it by kDrift
// points a turn. Both are read through today's ceilings, so a doctrine that
// narrows them takes effect at once -- it is a law -- and the walk resumes from
// there. A country with every rate at zero has no entry at all, which is what
// lets every AI country skip the whole calculation.
//
// tests/spec_tax_book_test.cpp pins the rules.

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <unordered_map>
#include <vector>

class SpecTaxBook {
public:
    static constexpr int   kResources = 5;     ///< Game::SPEC_RESOURCES
    static constexpr float kStep      = 5.0f;  ///< a target snaps to this
    static constexpr float kDrift     = 2.0f;  ///< points a turn the rate in force moves

    using Rates = std::array<float, kResources>;

    /** How far a country may go today: deepest subsidy and highest tax,
     *  both positive percentages. */
    struct Room { float subsidy = 0.0f; float tax = 0.0f; };

    /** The target the player set, percent; 0 if none. Not clamped. */
    float target(int cid, int res) const { return at(m_target, cid, res); }

    /** The rate in force, percent, through today's ceilings. */
    float inForce(int cid, int res, Room room) const {
        const float pct = at(m_now, cid, res);
        return pct == 0.0f ? 0.0f : clamp(pct, room);
    }

    /** Set a target, clamped to `room` and snapped to kStep. False for a
     *  country or resource that cannot have one, or when nothing changed. */
    bool setTarget(int cid, int res, float pct, Room room) {
        if (!valid(cid, res)) return false;
        pct = clamp(std::round(pct / kStep) * kStep, room);
        Rates& rates = m_target[cid];
        if (rates[(size_t)res] == pct) { dropIfZero(m_target, cid); return false; }
        rates[(size_t)res] = pct;
        dropIfZero(m_target, cid);
        return true;
    }

    /** Set a target AND put it in force at once, skipping the walk: a
     *  scenario's starting rates, a mod. True when the rate in force moved. */
    bool setInForce(int cid, int res, float pct, Room room) {
        if (!valid(cid, res)) return false;
        setTarget(cid, res, pct, room);
        const float t = target(cid, res);
        Rates& now = m_now[cid];
        const bool moved = now[(size_t)res] != t;
        now[(size_t)res] = t;
        dropIfZero(m_now, cid);
        return moved;
    }

    /** Turns until the rate in force reaches its target. */
    int turnsLeft(int cid, int res, Room room) const {
        const float t = clamp(target(cid, res), room);
        const float n = inForce(cid, res, room);
        return (int)std::ceil(std::fabs(t - n) / kDrift - 1e-4f);
    }

    /**
     * The turn step: every rate in force moves kDrift points towards its
     * target, both read through `roomFor(cid)`. Returns the countries whose
     * rates moved, so the caller can clear what it cached about them.
     */
    template <class RoomFor>
    std::vector<int> advance(RoomFor roomFor) {
        std::vector<int> moved;
        for (int cid : countries()) {
            const Room room = roomFor(cid);
            Rates now{};
            if (auto it = m_now.find(cid); it != m_now.end()) now = it->second;
            const Rates was = now;
            for (int r = 0; r < kResources; ++r) {
                const float t = clamp(target(cid, r), room);
                float& n = now[(size_t)r];
                n = clamp(n, room);
                n = t > n ? std::min(t, n + kDrift) : std::max(t, n - kDrift);
            }
            if (now == was) continue;
            m_now[cid] = now;
            dropIfZero(m_now, cid);
            moved.push_back(cid);
        }
        return moved;
    }

    /** True when the country has set any target. */
    bool hasTarget(int cid) const { return m_target.count(cid) != 0; }

    /** True when the country has any rate in force: false for every AI. */
    bool anyInForce(int cid) const { return m_now.count(cid) != 0; }

    /** Every country with a target or a rate in force, ascending. */
    std::vector<int> countries() const {
        std::vector<int> out;
        for (const auto& [cid, _] : m_target) out.push_back(cid);
        for (const auto& [cid, _] : m_now) if (!m_target.count(cid)) out.push_back(cid);
        std::sort(out.begin(), out.end());
        return out;
    }

    /** The raw rate in force, unclamped: what a save writes. */
    float storedInForce(int cid, int res) const { return at(m_now, cid, res); }

    /** Load one stored pair, as a save wrote it. Both are clamped to
     *  `widest`, the most any doctrines could allow. */
    void load(int cid, int res, float target, float now, float widest) {
        if (res < 0 || res >= kResources) return;
        auto fix = [widest](float v) {
            return std::isfinite(v) ? std::clamp(v, -widest, widest) : 0.0f;
        };
        if (const float t = fix(target); t != 0.0f) m_target[cid][(size_t)res] = t;
        if (const float n = fix(now); n != 0.0f) m_now[cid][(size_t)res] = n;
    }

    void clear() { m_target.clear(); m_now.clear(); }

private:
    std::unordered_map<int, Rates> m_target;   ///< cid -> TARGET percent per resource
    std::unordered_map<int, Rates> m_now;      ///< cid -> percent IN FORCE per resource

    static bool valid(int cid, int res) { return cid > 0 && res >= 0 && res < kResources; }
    static float clamp(float pct, Room room) { return std::clamp(pct, -room.subsidy, room.tax); }
    static float at(const std::unordered_map<int, Rates>& m, int cid, int res) {
        if (res < 0 || res >= kResources) return 0.0f;
        auto it = m.find(cid);
        return it == m.end() ? 0.0f : it->second[(size_t)res];
    }
    static void dropIfZero(std::unordered_map<int, Rates>& m, int cid) {
        auto it = m.find(cid);
        if (it != m.end() && std::all_of(it->second.begin(), it->second.end(),
                                         [](float v) { return v == 0.0f; }))
            m.erase(it);
    }
};
