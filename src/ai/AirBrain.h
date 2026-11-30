#pragma once
// ═══ THE AIR BRAIN ═══════════════════════════════════════════════════════════
//
// Phase 5 of docs/design/military-budget-and-air-plan.md: the country AI's
// control of the military budget and the air force, decided by networks
// rather than by rules.
//
// ── WHY IT IS NOT A FIFTH MODULE ──
//
// The four modules are woven through ~40 tables sized by MOD_COUNT, the model
// file stores them in MOD_COUNT-sized blocks, and every module's first pick
// enters the decision hash and draws from the shared RNG even when only idle
// is legal. A fifth module would have broken the shipped model's load, the
// league files and the inertness of every non-air world at once. So the air
// brain sits BESIDE the modules, the way the diplomacy net does: its own nets,
// its own samples, its own file (`<model>.air`), its own RNG.
//
// ── EVERYTHING IS DECIDED, NOTHING IS RANKED ──
//
// Game rules only decide what is LEGAL; the networks choose among what is.
//
//   budgets     three 3-way heads: army / navy / air funding down, hold, up
//   research    which air node the next research slot goes to, or none
//   build       which province gets which air structure (or a repair), or none
//   design      an aircraft built part by part: airframe, engine, tank,
//               armour, each weapon slot -- one decision per part, masked to
//               what is researched and still fits the airframe
//   production  which design, how many, at which airfield, or none
//   missions    which mission, from which field, at which target, with how
//               much of the package, or none -- up to three a turn
//
// A choice over a set whose size changes (provinces, airfields, targets) is a
// pointer: every legal candidate is scored by one net from its own features,
// and the softmax is taken across the scores, the same shape as the war
// module's attack head. The candidate features are the RESOLVER's numbers --
// the route's expected losses, the target's troops and industry, the design's
// derived stats -- so the network weighs what the game will actually do.
//
// ── OFF BY DEFAULT ──
//
// OD_AI_AIR=1 switches it on. Off, nothing here runs: no RNG is drawn, no
// sample is kept, no file is written, and the air research nodes stay hidden
// from the AI, so the shipped model plays every world byte for byte as it did.

#include "NeuralNet.h"

#include <cstdint>
#include <deque>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

class Game;
namespace sim { class OrderSink; }

class AirBrain {
public:
    /** OD_AI_AIR set to anything but "0". Read once. */
    static bool enabled();

    static constexpr int AIR_FEATS = 24;     ///< the country's air situation, shared by every decision
    static constexpr int CAND_FEATS = 28;    ///< one candidate of any pointer decision
    static constexpr int DESIGN_STEPS = 9;   ///< airframe, engine, tank, armour, 5 weapon slots
    static constexpr int BUDGET_OUT = 9;     ///< 3 branches x {down, hold, up}

    AirBrain(int trunkOut, int featureCount);
    /** Says what it did, on stderr, if it ever ran: "[AIR] ..." */
    ~AirBrain();

    /**
     * One country's air turn, after its four modules. `features` and `emb` are
     * what the modules decided from. Records its samples for training unless
     * `record` is false.
     *
     * ITS ORDERS GO THROUGH `orders`, the AI's order stream (src/sim/Order.h),
     * when one is in force -- structure builds, aircraft orders and missions,
     * each priced and validated first, as the four modules' executors do --
     * and straight to the game when it is null, which is the same push. The
     * budget sliders and saved designs are the country's settings, not
     * orders for the turn, and are set directly like its research allocation.
     */
    void decide(Game& g, int cid, const std::vector<float>& features, const std::vector<float>& emb,
                float temperature, float epsilon, int turn, bool record, sim::OrderSink* orders = nullptr);

    /** The research node index this brain wants next for `cid`, or -1. */
    int researchWish(int cid) const;

    /** Last turn's outcome for `cid`, and the state it ended in (empty at episode end). */
    void credit(int cid, float reward, const std::vector<float>* nextFeatures, Game* g);
    /** One gradient step over everything credited since the last. */
    void train(float lr);
    /** Drop every pending sample (a new map, a new episode). */
    void forget();

    bool save(const std::string& path) const;
    bool load(const std::string& path);
    bool blendToward(const AirBrain& other, float share);
    long long paramCount() const;
    long long samplesTrained() const { return m_trained; }

    /** What the brain did, for the trace and the bench. */
    struct Counters {
        long long turns = 0, designs = 0, builds = 0, orders = 0, missions = 0, research = 0, budgetMoves = 0;
    };
    const Counters& counters() const { return m_count; }

private:
    int m_trunkOut, m_featureCount;
    NeuralNet m_budget;   ///< {trunkOut + AIR_FEATS, 64, BUDGET_OUT}
    NeuralNet m_design;   ///< {trunkOut + AIR_FEATS + designState, 128, partCount + 1}
    NeuralNet m_cand;     ///< {AIR_FEATS + CAND_FEATS, 64, 1}
    NeuralNet m_value;    ///< {featureCount + AIR_FEATS, 96, 1}

    struct Sample {
        int net = 0;                              // 0 budget, 1 design, 2 pointer
        std::vector<float> in;                    // fixed heads
        std::vector<uint8_t> mask;                // fixed heads: the legal outputs
        std::vector<std::vector<float>> cands;    // pointer: every candidate's input
        int chosen = 0;
        float oldLogProb = 0.0f;
    };
    struct Turn {
        std::vector<float> valueIn;
        std::vector<Sample> samples;
        float reward = 0.0f;
        bool credited = false;
        float target = 0.0f;
    };
    std::unordered_map<int, std::deque<Turn>> m_pending;   ///< cid -> turns awaiting their outcome
    std::vector<Turn> m_ready;                             ///< targets known, waiting for train()
    std::unordered_map<int, int> m_wish;
    std::mt19937 m_rng;
    float m_rMean = 0.0f, m_rVar = 1.0f;
    long long m_trained = 0;
    Counters m_count;

    int designStateSize() const;
    int pickFixed(NeuralNet& net, const std::vector<float>& in, const std::vector<uint8_t>& mask,
                  float temperature, float epsilon, float& logProb);
    int pickPointer(const std::vector<std::vector<float>>& cands, float temperature, float epsilon,
                    float& logProb);
    std::vector<float> valueInput(const std::vector<float>& features, const std::vector<float>& air) const;
};
