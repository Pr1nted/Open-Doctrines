#pragma once
// ═══ THE EXILE BRAIN ═════════════════════════════════════════════════════════
//
// How an AI government in exile (src/Game_Exile.cpp) plays: which of its three
// actions to take each turn -- stir unrest, appeal to a foreign power, rise --
// or none, and where.
//
// Shaped like the air brain (AirBrain.h) and for the same reasons: it sits
// BESIDE the four modules with its own nets, its own samples, its own file
// (`<model>.exile`) and its own RNG, so the shipped model loads unchanged and a
// world without exiles is byte-for-byte what it was. It also cannot be a module
// for a simpler reason: an exile has no provinces, and the trunk's features of
// a country with no provinces say nothing.
//
// TWO DECISIONS A TURN. A fixed head picks the action from the exile's state
// (standing, how much of the homeland is held, the people's share and loyalty,
// whether it has a backer...), masked to what is legal. Then, for an action
// that needs one, a pointer net scores every legal target -- a province to stir
// or rise in, a country to appeal to -- from that target's own numbers, which
// are the game's: the occupier's revolt chance there, the people's loyalty, the
// occupation anger, whether a candidate backer would accept.
//
// WHAT IT IS PAID FOR. Shaped reward, potential-based so the shaping cannot
// change what the best policy is: each turn the change in the exile's
// prospects (best chance to rise, a backer, the people still there, a little
// standing), and at the end +1 plus the homeland regained for a return, -1 for
// dissolving. Game::processExiles computes it; this file only learns from it.
//
// UNTRAINED, IT DOES NOT PLAY. Game falls back to the fixed rule while
// ready() is false -- no file loaded and nothing trained this session -- so a
// player never meets exiles choosing at random. A training run (m_aiTraining)
// lets it play from the first turn, which is how it becomes ready.

#include "NeuralNet.h"

#include <cstdint>
#include <deque>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

class ExileBrain {
public:
    static constexpr int STATE = 16;     ///< the exile's situation
    static constexpr int CAND = 14;      ///< one target of any action
    static constexpr int ACTIONS = 4;    ///< none, stir, appeal, rise (Game::ExileAction order)

    /** What Game hands over for one exile's turn. */
    struct View {
        std::vector<float> state;                      // STATE floats
        uint8_t legal[ACTIONS] = {1, 0, 0, 0};         // none is always legal
        std::vector<std::vector<float>> cands[ACTIONS]; // per action: CAND floats each
        std::vector<int> ids[ACTIONS];                  // per action: province or country id
    };

    ExileBrain();
    ~ExileBrain();

    /**
     * One exile's choice. False when it has nothing to say (not ready and not
     * told to explore). `action` is an index into ACTIONS, `target` an id from
     * the view, 0 for none. Records the sample when `record`.
     */
    bool decide(int cid, const View& v, float temperature, float epsilon, bool record,
                int& action, int& target);
    /** The outcome of `cid`'s oldest uncredited turn. `terminal`: the exile ended. */
    void credit(int cid, float reward, bool terminal);
    void train(float lr);
    void forget();
    bool save(const std::string& path) const;
    bool load(const std::string& path);
    bool blendToward(const ExileBrain& other, float share);
    /** Loaded from a file, or trained at least once: fit to play for a player. */
    bool ready() const { return m_loaded || m_trained > 0; }
    /** Anything worth writing: a run that never met an exile writes no file. */
    bool touched() const { return m_loaded || m_trained > 0 || !m_pending.empty(); }
    long long samplesTrained() const { return m_trained; }

private:
    NeuralNet m_action;   ///< {STATE, 32, ACTIONS}
    NeuralNet m_cand;     ///< {STATE + CAND, 32, 1}
    NeuralNet m_value;    ///< {STATE, 32, 1}
    struct Turn {
        std::vector<float> state;
        uint8_t mask[ACTIONS] = {1, 0, 0, 0};
        int action = 0;
        float actionLogProb = 0.0f;
        std::vector<std::vector<float>> cands;   // empty: no pointer decision this turn
        int chosen = 0;
        float candLogProb = 0.0f;
        float target = 0.0f;
    };
    std::unordered_map<int, std::deque<Turn>> m_pending;
    std::vector<Turn> m_ready;
    std::mt19937 m_rng;
    float m_rMean = 0.0f, m_rVar = 1.0f;
    long long m_trained = 0;
    bool m_loaded = false;
    long long m_decisions = 0, m_actions[ACTIONS] = {0, 0, 0, 0}, m_legal[ACTIONS] = {0, 0, 0, 0};
    double m_standingSum = 0;
    std::vector<float> candInput(const std::vector<float>& state, const std::vector<float>& cand) const;
};
