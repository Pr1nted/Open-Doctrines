// The exile brain: see ExileBrain.h for what it decides and why it is shaped so.

#include "ExileBrain.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace {
constexpr float kGamma = 0.95f;
constexpr float kPpoClip = 0.2f;
constexpr float kEntropy = 0.02f;
constexpr size_t kMaxPendingTurns = 16;
constexpr size_t kMaxReady = 4096;

void put32(std::vector<uint8_t>& out, uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back((uint8_t)(v >> (8 * i))); }
bool get32(const std::vector<uint8_t>& b, size_t& at, uint32_t& v) {
    if (at + 4 > b.size()) return false;
    v = 0;
    for (int i = 0; i < 4; ++i) v |= (uint32_t)b[at + i] << (8 * i);
    at += 4;
    return true;
}
}  // namespace

ExileBrain::ExileBrain() : m_rng(0xE7111Eu) {
    m_action = NeuralNet({STATE, 32, ACTIONS}, 931);
    m_cand   = NeuralNet({STATE + CAND, 32, 1}, 932);
    m_value  = NeuralNet({STATE, 32, 1}, 933);
}

ExileBrain::~ExileBrain() {
    if (m_decisions <= 0) return;
    fprintf(stderr, "[EXILE] %lld exile turns: %lld idle, %lld stir, %lld appeal, %lld rise; %lld turns trained\n",
            m_decisions, m_actions[0], m_actions[1], m_actions[2], m_actions[3], m_trained);
    // How often each action was on offer, and the standing it was decided at:
    // a brain that idles because nothing else is legal has nothing to learn.
    fprintf(stderr, "[EXILE] legal: stir %lld, appeal %lld, rise %lld; mean standing %.1f\n",
            m_legal[1], m_legal[2], m_legal[3], m_standingSum / (double)m_decisions * 100.0);
}

std::vector<float> ExileBrain::candInput(const std::vector<float>& state, const std::vector<float>& cand) const {
    std::vector<float> in(state);
    in.resize(STATE, 0.0f);
    in.insert(in.end(), cand.begin(), cand.end());
    in.resize(STATE + CAND, 0.0f);
    return in;
}

bool ExileBrain::decide(int cid, const View& v, float temperature, float epsilon, bool record,
                        int& action, int& target) {
    action = 0; target = 0;
    std::vector<float> state(v.state);
    state.resize(STATE, 0.0f);
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const float temp = std::max(0.05f, temperature);

    // ── The action ──
    const std::vector<float> logits = m_action.forward(state);
    std::vector<float> masked(ACTIONS, -1e9f);
    std::vector<int> legal;
    for (int i = 0; i < ACTIONS; ++i)
        if (v.legal[i] && (i == 0 || !v.cands[i].empty())) {
            masked[i] = i < (int)logits.size() && std::isfinite(logits[i]) ? logits[i] : 0.0f;
            legal.push_back(i);
        }
    for (int i : legal) ++m_legal[i];
    m_standingSum += state[0];
    int a = 0;
    if (epsilon > 0.0f && u(m_rng) < epsilon)
        a = legal[std::uniform_int_distribution<size_t>(0, legal.size() - 1)(m_rng)];
    else {
        a = NeuralNet::samplePolicy(masked, temp, m_rng);
        if (a < 0 || a >= ACTIONS || masked[a] < -1e8f) a = 0;
    }
    Turn t;
    t.state = state;
    for (int i = 0; i < ACTIONS; ++i) t.mask[i] = masked[i] > -1e8f ? 1 : 0;
    t.action = a;
    t.actionLogProb = NeuralNet::logProbOf(masked, a);

    // ── Where ──
    if (a > 0) {
        const auto& cs = v.cands[a];
        std::vector<float> scores(cs.size(), 0.0f);
        std::vector<std::vector<float>> ins;
        ins.reserve(cs.size());
        for (size_t i = 0; i < cs.size(); ++i) {
            ins.push_back(candInput(state, cs[i]));
            const std::vector<float>& o = m_cand.forward(ins.back());
            scores[i] = o.empty() || !std::isfinite(o[0]) ? 0.0f : o[0];
        }
        int c;
        if (epsilon > 0.0f && u(m_rng) < epsilon)
            c = (int)std::uniform_int_distribution<size_t>(0, cs.size() - 1)(m_rng);
        else
            c = NeuralNet::samplePolicy(scores, temp, m_rng);
        if (c < 0 || c >= (int)cs.size()) c = 0;
        t.chosen = c;
        t.candLogProb = NeuralNet::logProbOf(scores, c);
        if (cs.size() > 1) t.cands = std::move(ins);
        target = v.ids[a][(size_t)c];
    }
    action = a;
    ++m_decisions;
    ++m_actions[a];
    if (record) {
        auto& q = m_pending[cid];
        q.push_back(std::move(t));
        while (q.size() > kMaxPendingTurns) q.pop_front();
    }
    return true;
}

void ExileBrain::credit(int cid, float reward, bool terminal) {
    auto it = m_pending.find(cid);
    if (it == m_pending.end() || it->second.empty()) return;
    Turn t = std::move(it->second.front());
    it->second.pop_front();
    if (std::isfinite(reward)) {
        m_rMean = 0.99f * m_rMean + 0.01f * reward;
        const float dev = reward - m_rMean;
        m_rVar = 0.99f * m_rVar + 0.01f * dev * dev;
        // Terminal outcomes are kept at their own scale: they are the point,
        // and normalising them against a stream of small shaping rewards would
        // make a return worth about as much as a good turn.
        float target = terminal ? std::clamp(reward, -3.0f, 3.0f)
                                : std::clamp(dev / std::sqrt(m_rVar + 1e-4f), -3.0f, 3.0f) * 0.25f;
        if (!terminal && !it->second.empty()) {
            const std::vector<float>& v = m_value.forward(it->second.front().state);
            if (!v.empty() && std::isfinite(v[0])) target += kGamma * v[0];
        }
        t.target = std::clamp(target, -6.0f, 6.0f);
        if (m_ready.size() < kMaxReady) m_ready.push_back(std::move(t));
    }
    // An ended exile's later turns have nothing left to be credited with.
    if (terminal) m_pending.erase(it);
}

void ExileBrain::train(float lr) {
    if (m_ready.empty()) return;
    NeuralNet::Scratch sv, sa, sc;
    m_value.initScratch(sv); m_action.initScratch(sa); m_cand.initScratch(sc);
    for (Turn& t : m_ready) {
        m_value.forwardInto(sv, t.state);
        const float base = sv.acts.back().empty() ? 0.0f : sv.acts.back()[0];
        const float adv = std::clamp(t.target - base, -3.0f, 3.0f);
        m_value.accumulateValueInto(sv, t.target);
        std::vector<uint8_t> mask(t.mask, t.mask + ACTIONS);
        m_action.forwardInto(sa, t.state);
        m_action.accumulatePPOInto(sa, t.action, adv, t.actionLogProb, kPpoClip, kEntropy, &mask);
        if (t.cands.size() > 1) {
            std::vector<float> scores(t.cands.size(), 0.0f);
            for (size_t i = 0; i < t.cands.size(); ++i) {
                m_cand.forwardInto(sc, t.cands[i]);
                const auto& o = sc.acts.back();
                scores[i] = o.empty() || !std::isfinite(o[0]) ? 0.0f : o[0];
            }
            std::vector<float> probs;
            NeuralNet::softmax(scores, 1.0f, probs);
            const float pa = std::max(1e-8f, probs[(size_t)t.chosen]);
            const float ratio = std::exp(std::log(pa) - t.candLogProb);
            if (!((adv > 0 && ratio > 1.0f + kPpoClip) || (adv < 0 && ratio < 1.0f - kPpoClip)))
                for (size_t i = 0; i < t.cands.size(); ++i) {
                    const float gi = adv * ratio * (probs[i] - (i == (size_t)t.chosen ? 1.0f : 0.0f));
                    m_cand.forwardInto(sc, t.cands[i]);
                    m_cand.accumulateOutputGradInto(sc, gi);
                }
        }
        ++m_trained;
    }
    m_value.mergeScratch(sv); m_action.mergeScratch(sa); m_cand.mergeScratch(sc);
    m_value.flushBatch(lr); m_action.flushBatch(lr); m_cand.flushBatch(lr);
    m_ready.clear();
}

void ExileBrain::forget() {
    m_pending.clear();
    m_ready.clear();
}

// "ODEX", a version byte, the three nets length-prefixed, the reward statistics.
bool ExileBrain::save(const std::string& path) const {
    std::vector<uint8_t> out = {'O', 'D', 'E', 'X', 1};
    for (const NeuralNet* n : {&m_action, &m_cand, &m_value}) {
        std::vector<uint8_t> b;
        n->serialize(b);
        put32(out, (uint32_t)b.size());
        out.insert(out.end(), b.begin(), b.end());
    }
    uint32_t bits;
    std::memcpy(&bits, &m_rMean, 4); put32(out, bits);
    std::memcpy(&bits, &m_rVar, 4); put32(out, bits);
    put32(out, (uint32_t)std::min<long long>(m_trained, 0xFFFFFFFFll));
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    const size_t w = std::fwrite(out.data(), 1, out.size(), f);
    std::fclose(f);
    if (w != out.size()) { std::remove(tmp.c_str()); return false; }
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

bool ExileBrain::load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (b.size() < 5 || std::memcmp(b.data(), "ODEX", 4) != 0 || b[4] != 1) {
        fprintf(stderr, "[AI] exile brain: %s is not an exile brain file -- starting fresh\n", path.c_str());
        return false;
    }
    size_t at = 5;
    NeuralNet nets[3] = {m_action, m_cand, m_value};
    for (NeuralNet& n : nets) {
        uint32_t len = 0;
        if (!get32(b, at, len) || at + len > b.size() || !n.deserialize(b.data() + at, len)) {
            fprintf(stderr, "[AI] exile brain: %s does not match this build -- starting fresh\n", path.c_str());
            return false;
        }
        at += len;
    }
    uint32_t mean = 0, var = 0, trained = 0;
    if (get32(b, at, mean) && get32(b, at, var)) {
        std::memcpy(&m_rMean, &mean, 4);
        std::memcpy(&m_rVar, &var, 4);
        if (!std::isfinite(m_rMean)) m_rMean = 0.0f;
        if (!(m_rVar > 1e-6f) || !std::isfinite(m_rVar)) m_rVar = 1.0f;
    }
    if (get32(b, at, trained)) m_trained = trained;
    m_action = nets[0]; m_cand = nets[1]; m_value = nets[2];
    m_loaded = true;
    return true;
}

bool ExileBrain::blendToward(const ExileBrain& o, float share) {
    bool ok = m_action.blendToward(o.m_action, share);
    ok &= m_cand.blendToward(o.m_cand, share);
    ok &= m_value.blendToward(o.m_value, share);
    m_rMean = (1.0f - share) * m_rMean + share * o.m_rMean;
    m_rVar = (1.0f - share) * m_rVar + share * o.m_rVar;
    return ok;
}
