#include "NeuralNet.h"
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

// Optional vectorised BLAS for the forward pass. Enabled by CMake on macOS
// only (OD_USE_ACCELERATE); everywhere else the portable scalar loop below is
// compiled instead, so the build has no hard dependency on any BLAS.
#if defined(OD_USE_ACCELERATE) && !defined(OD_FORCE_SCALAR)
#include <Accelerate/Accelerate.h>
#endif

// ─── THE DOT PRODUCT, IN SIXTEEN LANES ──────────────────────
//
// Every layer is out dot products of length in. The plain loop summed each one
// into a single running total, which is a chain of dependent additions: the
// compiler may not reorder float additions, so it could neither vectorise the
// loop nor overlap one multiply-add with the next. NeuralNet::forward was a
// third of the samples in a profile of an AI turn.
//
// So each dot product keeps LANES partial sums: lane k gets every term whose
// index i satisfies i % LANES == k, in increasing i, and the lanes are folded
// in one fixed tree at the end. That is a FIXED summation order -- not BLAS's,
// which varies with width and with the run (see forward()) -- so a pass is
// still bit-reproducible on a given build, and the loop vectorises: 7.6x
// faster than the single total on a trunk-sized net on Apple silicon (sixteen
// lanes beat four, eight and thirty-two there).
//
// The lane is decided by the GLOBAL index, never by where a loop started, so a
// sum split at any point (primePrefix / forwardSuffix) performs exactly the
// additions the unsplit sum does. That is what keeps forwardSuffix() bit-equal
// to forward().
//
// It is a different order from the old single total, so outputs moved in the
// last bits when this landed and the decision hash with them.
//
// STRICT ORDER, INSIDE A FAST-MATH FILE. CMakeLists.txt builds this file with
// -ffast-math (/fp:fast on MSVC) for the training loops, and fast-math lets
// the compiler reassociate sums -- it vectorised the old single total that
// way, in an order of its own choosing, which is why the split pass was never
// actually bit-equal to forward() in the shipped build whatever the header
// said. The kernels below switch reassociation back off, so the lane order is
// the order the hardware runs and the equality in tests/neural_net_test.cpp
// holds in the real build, not only in an unoptimised one.
#if defined(__clang__)
#  define OD_FP_ORDERED _Pragma("clang fp reassociate(off)")
#  define OD_FP_ORDERED_FN
#elif defined(__GNUC__)
#  define OD_FP_ORDERED
#  define OD_FP_ORDERED_FN __attribute__((optimize("no-associative-math")))
#else
#  define OD_FP_ORDERED
#  define OD_FP_ORDERED_FN
#endif
#if defined(_MSC_VER) && !defined(__clang__)
#  pragma float_control(precise, on, push)
#endif
namespace {
constexpr int LANES = 16;

// The lanes are worked on in a LOCAL array and written back once. Accumulated
// through the caller's pointer, the compiler cannot rule out that acc aliases
// w or x, keeps every lane in memory and does not vectorise -- measured 2.8x
// against the single total that way, against 7.6x like this.
OD_FP_ORDERED_FN inline void dotLanes(float* acc, const float* w, const float* x, int begin, int end) {
    OD_FP_ORDERED
    float a[LANES];
    std::copy(acc, acc + LANES, a);
    int i = begin;
    for (; i < end && (i % LANES) != 0; ++i) a[i % LANES] += w[i] * x[i];
    for (; i + LANES <= end; i += LANES)
        for (int k = 0; k < LANES; ++k) a[k] += w[i + k] * x[i + k];
    for (; i < end; ++i) a[i % LANES] += w[i] * x[i];
    std::copy(a, a + LANES, acc);
}

OD_FP_ORDERED_FN inline float foldLanes(float bias, const float* lanes) {
    OD_FP_ORDERED
    float a[LANES];
    std::copy(lanes, lanes + LANES, a);
    for (int h = LANES / 2; h >= 1; h /= 2)
        for (int k = 0; k < h; ++k) a[k] = a[k] + a[k + h];
    return bias + a[0];
}

// One whole dense layer: y = act(W x + b).
//
// Four outputs at a time, each with its OWN sixteen lanes filled exactly as
// dotLanes fills them, so every output is bit-equal to the one-at-a-time path
// (forwardSuffix still uses that one). It is only the schedule that changes:
// sixteen independent vector sums in flight instead of four, and each load of
// x serves four rows. A trunk's first layer is 148 wide -- nine lane steps per
// output -- so one row at a time spent its time waiting on its own additions.
OD_FP_ORDERED_FN inline void denseLayer(const float* w, const float* b, const float* x, float* y,
                                        int in, int out, bool hidden) {
    OD_FP_ORDERED
    const int body = in - in % LANES;
    int o = 0;
    for (; o + 4 <= out; o += 4) {
        const float* w0 = w + (size_t)o * in;
        const float* w1 = w0 + in;
        const float* w2 = w1 + in;
        const float* w3 = w2 + in;
        float a0[LANES] = {}, a1[LANES] = {}, a2[LANES] = {}, a3[LANES] = {};
        for (int i = 0; i < body; i += LANES)
            for (int k = 0; k < LANES; ++k) {
                const float xv = x[i + k];
                a0[k] += w0[i + k] * xv;
                a1[k] += w1[i + k] * xv;
                a2[k] += w2[i + k] * xv;
                a3[k] += w3[i + k] * xv;
            }
        for (int i = body; i < in; ++i) {
            a0[i % LANES] += w0[i] * x[i];
            a1[i % LANES] += w1[i] * x[i];
            a2[i % LANES] += w2[i] * x[i];
            a3[i % LANES] += w3[i] * x[i];
        }
        const float s0 = foldLanes(b[o], a0), s1 = foldLanes(b[o + 1], a1);
        const float s2 = foldLanes(b[o + 2], a2), s3 = foldLanes(b[o + 3], a3);
        y[o]     = hidden ? std::tanh(s0) : s0;
        y[o + 1] = hidden ? std::tanh(s1) : s1;
        y[o + 2] = hidden ? std::tanh(s2) : s2;
        y[o + 3] = hidden ? std::tanh(s3) : s3;
    }
    for (; o < out; ++o) {
        float acc[LANES] = {};
        dotLanes(acc, w + (size_t)o * in, x, 0, in);
        const float s = foldLanes(b[o], acc);
        y[o] = hidden ? std::tanh(s) : s;
    }
}
} // namespace
#if defined(_MSC_VER) && !defined(__clang__)
#  pragma float_control(pop)
#endif

NeuralNet::NeuralNet(const std::vector<int>& layerSizes, uint32_t seed) {
    m_sizes = layerSizes;
    if (m_sizes.size() < 2) return;
    std::mt19937 rng(seed);
    m_layers.resize(m_sizes.size() - 1);
    for (size_t l = 0; l < m_layers.size(); ++l) {
        Layer& L = m_layers[l];
        L.in = m_sizes[l];
        L.out = m_sizes[l + 1];
        // Xavier/Glorot uniform
        float lim = std::sqrt(6.0f / (float)(L.in + L.out));
        std::uniform_real_distribution<float> d(-lim, lim);
        L.w.resize((size_t)L.out * L.in);
        for (auto& v : L.w) v = d(rng);
        L.b.assign(L.out, 0.0f);
        if (!kNNInferenceOnly) {
            L.mw.assign(L.w.size(), 0.0f);
            L.vw.assign(L.w.size(), 0.0f);
            L.mb.assign(L.out, 0.0f);
            L.vb.assign(L.out, 0.0f);
        }
    }
    inf().acts.resize(m_sizes.size());
    m_grads.resize(m_sizes.size());
    for (size_t i = 0; i < m_sizes.size(); ++i) {
        inf().acts[i].assign(m_sizes[i], 0.0f);
        m_grads[i].assign(m_sizes[i], 0.0f);
    }
}

thread_local bool NeuralNet::t_private = false;

namespace {
thread_local std::unordered_map<const NeuralNet*, NeuralNet::InferState>* t_privateInf = nullptr;
}

NeuralNet::InferState& NeuralNet::privateInf() const {
    if (!t_privateInf) t_privateInf = new std::unordered_map<const NeuralNet*, InferState>();
    auto it = t_privateInf->find(this);
    if (it == t_privateInf->end() || it->second.acts.size() != m_inf.acts.size())
        it = t_privateInf->insert_or_assign(this, m_inf).first;
    return it->second;
}

void NeuralNet::setThreadPrivate(bool on) {
    t_private = on;
    if (!on && t_privateInf) { delete t_privateInf; t_privateInf = nullptr; }
}

const std::vector<float>& NeuralNet::forward(const std::vector<float>& in) {
    if (!valid() || (int)in.size() != m_sizes.front()) {
        static std::vector<float> bad;
        return bad;
    }
    inf().acts[0] = in;
    for (size_t l = 0; l < m_layers.size(); ++l) {
        const Layer& L = m_layers[l];
        const std::vector<float>& x = inf().acts[l];
        std::vector<float>& y = inf().acts[l + 1];
        bool hidden = (l + 1 < m_layers.size()) || m_tanhOutput;
#if defined(OD_USE_ACCELERATE) && !defined(OD_FORCE_SCALAR)
        // y = W*x + b. W is (out x in) row-major, so this is a plain sgemv with
        // the bias preloaded into y and beta = 1. Mathematically identical to
        // the scalar loop below; BLAS may sum the dot products in a different
        // order, so results can differ in the last bit or two of float
        // precision — harmless for the policy, but it does mean a run is not
        // bit-reproducible across the two code paths.
        //
        // AND NOT ALWAYS REPRODUCIBLE AGAINST ITSELF. Measured 2026-08-03:
        // at 96 inputs three identical --eval-ai runs returned 1.08x every
        // time; at 104 and 112 the SAME binary and model returned 0.83x, 1.34x,
        // 0.87x. Accelerate evidently selects a different (and internally
        // non-deterministic) kernel at some widths. A last-bit difference is
        // harmless to one decision and fatal to a benchmark: it flips an
        // occasional sampled action and the two games diverge from there --
        // traced to turn 4, identical province ownership and treasury, army
        // counts already differing.
        //
        // -DOD_FORCE_SCALAR=1 compiles the portable loop instead, which is
        // bit-reproducible at every width. That is the build to measure with
        // when the feature count is anything other than a width Accelerate
        // happens to be stable on.
        std::copy(L.b.begin(), L.b.end(), y.begin());
        cblas_sgemv(CblasRowMajor, CblasNoTrans, L.out, L.in,
                    1.0f, L.w.data(), L.in, x.data(), 1, 1.0f, y.data(), 1);
        if (hidden)
            for (int o = 0; o < L.out; ++o) y[o] = std::tanh(y[o]);
#else
        denseLayer(L.w.data(), L.b.data(), x.data(), y.data(), L.in, L.out, hidden); // hidden: tanh, output: linear
#endif
    }
    return inf().acts.back();
}

void NeuralNet::primePrefix(const std::vector<float>& prefix) {
    inf().prefixLen = 0;
    if (!valid() || m_layers.empty()) return;
    const Layer& L = m_layers[0];
    if ((int)prefix.size() >= L.in) return;      // nothing left for a suffix
    inf().prefix = prefix;
    // LANES partial sums per output, not one: the suffix continues each lane
    // where the prefix left it, see dotLanes. The bias joins at the fold.
    inf().prefixPartial.assign((size_t)L.out * LANES, 0.0f);
    const int p = (int)prefix.size();
    for (int o = 0; o < L.out; ++o)
        dotLanes(&inf().prefixPartial[(size_t)o * LANES], &L.w[(size_t)o * L.in], prefix.data(), 0, p);
    inf().prefixLen = p;
}

const std::vector<float>& NeuralNet::forwardSuffix(const std::vector<float>& suffix) {
    static std::vector<float> bad;
    if (!valid() || m_layers.empty()) return bad;
    const Layer& L0 = m_layers[0];
    // NOT a silent zero. If the prefix was never primed, or the two halves do
    // not add up to the input width, this falls back to the ordinary pass
    // rather than returning an empty result -- which a caller reads as a score
    // of zero, so a width that changed somewhere else would quietly turn every
    // candidate into a tie instead of failing.
    if (inf().prefixLen <= 0 || inf().prefixLen + (int)suffix.size() != L0.in) {
        if (inf().prefixLen <= 0) return bad;        // nothing to rebuild from
        std::vector<float> whole;
        whole.reserve(inf().prefix.size() + suffix.size());
        whole.insert(whole.end(), inf().prefix.begin(), inf().prefix.end());
        whole.insert(whole.end(), suffix.begin(), suffix.end());
        return forward(whole);
    }

#if defined(OD_USE_ACCELERATE) && !defined(OD_FORCE_SCALAR)
    // BLAS picks its own summation order, so a split sum is not guaranteed to
    // match an unsplit one. Correctness over speed: rebuild the whole input and
    // take the ordinary path. See the note in forward().
    std::vector<float> whole;
    whole.reserve(L0.in);
    whole.insert(whole.end(), inf().prefix.begin(), inf().prefix.end());
    whole.insert(whole.end(), suffix.begin(), suffix.end());
    return forward(whole);
#else
    // backprop reads inf().acts[0], so it gets the whole input even though layer
    // one no longer walks all of it.
    std::vector<float>& x0 = inf().acts[0];
    x0.resize(L0.in);
    std::copy(inf().prefix.begin(), inf().prefix.end(), x0.begin());
    std::copy(suffix.begin(), suffix.end(), x0.begin() + inf().prefixLen);

    // Layer one, continued from the shared partial.
    {
        std::vector<float>& y = inf().acts[1];
        const bool hidden = (m_layers.size() > 1) || m_tanhOutput;
        for (int o = 0; o < L0.out; ++o) {
            float acc[LANES];
            std::copy(&inf().prefixPartial[(size_t)o * LANES], &inf().prefixPartial[(size_t)o * LANES] + LANES, acc);
            // x0 holds the whole input, so the suffix is read at its global
            // index and lands in the lane the unsplit sum would put it in.
            dotLanes(acc, &L0.w[(size_t)o * L0.in], x0.data(), inf().prefixLen, L0.in);
            const float sum = foldLanes(L0.b[o], acc);
            y[o] = hidden ? std::tanh(sum) : sum;
        }
    }

    // ...and the rest exactly as forward() runs them.
    for (size_t l = 1; l < m_layers.size(); ++l) {
        const Layer& L = m_layers[l];
        const std::vector<float>& x = inf().acts[l];
        std::vector<float>& y = inf().acts[l + 1];
        const bool hidden = (l + 1 < m_layers.size()) || m_tanhOutput;
        denseLayer(L.w.data(), L.b.data(), x.data(), y.data(), L.in, L.out, hidden);
    }
    return inf().acts.back();
#endif
}

void NeuralNet::backprop(const std::vector<float>& outputGrad, float lr) {
    if (kNNInferenceOnly || !valid()) return;
    m_grads.back() = outputGrad;
    m_adamT++;
    const float b1 = 0.9f, b2 = 0.999f, eps = 1e-8f;
    // Bias-corrected step size
    float alpha = lr * std::sqrt(1.0f - std::pow(b2, (float)m_adamT)) /
                  (1.0f - std::pow(b1, (float)m_adamT));

    for (int l = (int)m_layers.size() - 1; l >= 0; --l) {
        Layer& L = m_layers[l];
        const std::vector<float>& x = inf().acts[l];
        std::vector<float>& gy = m_grads[l + 1];
        std::vector<float>& gx = m_grads[l];
        std::fill(gx.begin(), gx.end(), 0.0f);

        for (int o = 0; o < L.out; ++o) {
            float g = gy[o];
            if (g == 0.0f) continue;
            // Per-element gradient clip. Saturated weights (|w|~1e6 after past
            // NaN poisoning) blow the backward chain up to inf within a layer
            // or two, and inf/inf in the Adam step mints fresh NaN weights.
            // Clipping here keeps every downstream product finite.
            if (!std::isfinite(g)) continue;
            g = std::clamp(g, -10.0f, 10.0f);
            float* wr = &L.w[(size_t)o * L.in];
            float* mwr = &L.mw[(size_t)o * L.in];
            float* vwr = &L.vw[(size_t)o * L.in];
            for (int i = 0; i < L.in; ++i) {
                float gw = g * x[i];
                gx[i] += wr[i] * g;
                mwr[i] = b1 * mwr[i] + (1 - b1) * gw;
                vwr[i] = b2 * vwr[i] + (1 - b2) * gw * gw;
                wr[i] -= alpha * mwr[i] / (std::sqrt(vwr[i]) + eps);
            }
            L.mb[o] = b1 * L.mb[o] + (1 - b1) * g;
            L.vb[o] = b2 * L.vb[o] + (1 - b2) * g * g;
            L.b[o] -= alpha * L.mb[o] / (std::sqrt(L.vb[o]) + eps);
        }
        // Through the tanh of the layer below (unless we've reached the input)
        if (l > 0) {
            const std::vector<float>& a = inf().acts[l];
            for (int i = 0; i < (int)gx.size(); ++i)
                gx[i] *= (1.0f - a[i] * a[i]); // d/dx tanh = 1 - tanh^2
        }
    }
    m_updates++;
}

void NeuralNet::policyGradientUpdate(int action, float advantage, float lr) {
    if (!valid() || action < 0 || action >= outputSize()) return;
    // grad of -advantage * log softmax(logits)[action] wrt logits is
    // advantage * (softmax - onehot). We DESCEND on that.
    const std::vector<float>& logits = inf().acts.back();
    std::vector<float> probs;
    softmax(logits, 1.0f, probs);
    std::vector<float> g(probs.size());
    for (size_t i = 0; i < probs.size(); ++i)
        g[i] = advantage * (probs[i] - (i == (size_t)action ? 1.0f : 0.0f));
    backprop(g, lr);
}

void NeuralNet::crossEntropyUpdate(int target, float lr,
                                   const std::vector<uint8_t>* validMask) {
    if (!valid() || target < 0 || target >= outputSize()) return;
    const std::vector<float>& logits = inf().acts.back();
    std::vector<float> probs;
    if (validMask && !validMask->empty()) {
        std::vector<float> ml(logits);
        for (size_t i = 0; i < ml.size(); ++i)
            if (i >= validMask->size() || !(*validMask)[i]) ml[i] = -1e9f;
        softmax(ml, 1.0f, probs);
    } else {
        softmax(logits, 1.0f, probs);
    }
    std::vector<float> g(probs.size());
    for (size_t i = 0; i < probs.size(); ++i)
        g[i] = probs[i] - (i == (size_t)target ? 1.0f : 0.0f);
    backprop(g, lr);
}

// ─── Batched gradient accumulation ───────────────────────

void NeuralNet::backpropAccumulate(const std::vector<float>& outputGrad) {
    if (!valid()) return;
    if (m_batch.size() != m_layers.size()) {
        m_batch.resize(m_layers.size());
        for (size_t l = 0; l < m_layers.size(); ++l) {
            m_batch[l].w.assign(m_layers[l].w.size(), 0.0f);
            m_batch[l].b.assign(m_layers[l].b.size(), 0.0f);
        }
    }
    m_grads.back() = outputGrad;
    for (int l = (int)m_layers.size() - 1; l >= 0; --l) {
        Layer& L = m_layers[l];
        LayerGrad& G = m_batch[l];
        const std::vector<float>& x = inf().acts[l];
        std::vector<float>& gy = m_grads[l + 1];
        std::vector<float>& gx = m_grads[l];
        std::fill(gx.begin(), gx.end(), 0.0f);
        for (int o = 0; o < L.out; ++o) {
            float g = gy[o];
            if (g == 0.0f || !std::isfinite(g)) continue;
            g = std::clamp(g, -10.0f, 10.0f);
            const float* wr = &L.w[(size_t)o * L.in];
            float* gwr = &G.w[(size_t)o * L.in];
            for (int i = 0; i < L.in; ++i) {
                gwr[i] += g * x[i];
                gx[i] += wr[i] * g;
            }
            G.b[o] += g;
        }
        if (l > 0) {
            const std::vector<float>& a = inf().acts[l];
            for (int i = 0; i < (int)gx.size(); ++i)
                gx[i] *= (1.0f - a[i] * a[i]);
        }
    }
    m_batchN++;
}

void NeuralNet::accumulatePolicyGradient(int action, float advantage) {
    if (!valid() || action < 0 || action >= outputSize()) return;
    const std::vector<float>& logits = inf().acts.back();
    std::vector<float> probs;
    softmax(logits, 1.0f, probs);
    std::vector<float> g(probs.size());
    for (size_t i = 0; i < probs.size(); ++i)
        g[i] = advantage * (probs[i] - (i == (size_t)action ? 1.0f : 0.0f));
    backpropAccumulate(g);
}

void NeuralNet::accumulateValueGradient(float target) {
    if (!valid() || outputSize() < 1) return;
    std::vector<float> g(outputSize(), 0.0f);
    g[0] = (inf().acts.back()[0] - target);
    backpropAccumulate(g);
}

// ─── Thread-private accumulation ─────────────────────────

void NeuralNet::initScratch(Scratch& s) const {
    s.acts.resize(m_sizes.size());
    s.grads.resize(m_sizes.size());
    for (size_t i = 0; i < m_sizes.size(); ++i) {
        s.acts[i].assign(m_sizes[i], 0.0f);
        s.grads[i].assign(m_sizes[i], 0.0f);
    }
    s.gw.resize(m_layers.size());
    s.gb.resize(m_layers.size());
    for (size_t l = 0; l < m_layers.size(); ++l) {
        s.gw[l].assign(m_layers[l].w.size(), 0.0f);
        s.gb[l].assign(m_layers[l].b.size(), 0.0f);
    }
    s.n = 0;
}

const std::vector<float>& NeuralNet::forwardInto(Scratch& s, const std::vector<float>& in) const {
    if (!valid() || (int)in.size() != m_sizes.front() || s.acts.size() != m_sizes.size()) {
        static const std::vector<float> bad;
        return bad;
    }
    s.acts[0] = in;
    for (size_t l = 0; l < m_layers.size(); ++l) {
        const Layer& L = m_layers[l];
        const std::vector<float>& x = s.acts[l];
        std::vector<float>& y = s.acts[l + 1];
        // One scratch may serve nets of different widths (captureKLProbe runs
        // every module head through m_policy[0]'s), so size each output to the
        // layer that writes it. Without this a head wider than the one the
        // scratch was built for -- politics at 16 against military's width --
        // wrote past the end. A no-op when the sizes already match.
        if ((int)y.size() != L.out) y.resize(L.out);
        const bool hidden = (l + 1 < m_layers.size()) || m_tanhOutput;
#if defined(OD_USE_ACCELERATE) && !defined(OD_FORCE_SCALAR)
        std::copy(L.b.begin(), L.b.end(), y.begin());
        cblas_sgemv(CblasRowMajor, CblasNoTrans, L.out, L.in,
                    1.0f, L.w.data(), L.in, x.data(), 1, 1.0f, y.data(), 1);
        if (hidden)
            for (int o = 0; o < L.out; ++o) y[o] = std::tanh(y[o]);
#else
        denseLayer(L.w.data(), L.b.data(), x.data(), y.data(), L.in, L.out, hidden);
#endif
    }
    return s.acts.back();
}

// Backward pass into a Scratch. Mirrors backpropAccumulate exactly; the only
// difference is where the state lives.
static void backpropInto(const std::vector<int>& sizes, NeuralNet::Scratch& s,
                         const std::vector<float>& outputGrad,
                         const std::vector<const float*>& weights,
                         const std::vector<std::pair<int,int>>& dims,
                         bool tanhOutput = false) {
    s.grads.back() = outputGrad;
    // An activated output layer is squashed on the way forward, so the
    // gradient arriving on it must be squashed on the way back. Without this
    // the trunk would be trained as if its last layer were linear.
    if (tanhOutput) {
        const std::vector<float>& a = s.acts.back();
        for (size_t i = 0; i < s.grads.back().size() && i < a.size(); ++i)
            s.grads.back()[i] *= (1.0f - a[i] * a[i]);
    }
    for (int l = (int)dims.size() - 1; l >= 0; --l) {
        const int in = dims[l].first, out = dims[l].second;
        const float* w = weights[l];
        const std::vector<float>& x = s.acts[l];
        std::vector<float>& gy = s.grads[l + 1];
        std::vector<float>& gx = s.grads[l];
        std::fill(gx.begin(), gx.end(), 0.0f);
        float* gwr0 = s.gw[l].data();
        float* gbr = s.gb[l].data();
        for (int o = 0; o < out; ++o) {
            float g = gy[o];
            if (g == 0.0f || !std::isfinite(g)) continue;
            g = std::clamp(g, -10.0f, 10.0f);
            const float* wr = w + (size_t)o * in;
            float* gwr = gwr0 + (size_t)o * in;
            for (int i = 0; i < in; ++i) {
                gwr[i] += g * x[i];
                gx[i] += wr[i] * g;
            }
            gbr[o] += g;
        }
        if (l > 0) {
            const std::vector<float>& a = s.acts[l];
            for (int i = 0; i < (int)gx.size(); ++i)
                gx[i] *= (1.0f - a[i] * a[i]);
        }
    }
    (void)sizes;
    s.n++;
}

void NeuralNet::accumulatePolicyInto(Scratch& s, int action, float advantage) const {
    if (!valid() || action < 0 || action >= outputSize() || s.gw.size() != m_layers.size()) return;
    const std::vector<float>& logits = s.acts.back();
    std::vector<float> probs;
    softmax(logits, 1.0f, probs);
    std::vector<float> g(probs.size());
    for (size_t i = 0; i < probs.size(); ++i)
        g[i] = advantage * (probs[i] - (i == (size_t)action ? 1.0f : 0.0f));
    std::vector<const float*> w; std::vector<std::pair<int,int>> d;
    for (const Layer& L : m_layers) { w.push_back(L.w.data()); d.push_back({L.in, L.out}); }
    backpropInto(m_sizes, s, g, w, d, m_tanhOutput);
}

float NeuralNet::logProbOf(const std::vector<float>& logits, int action) {
    if (logits.empty() || action < 0 || action >= (int)logits.size()) return 0.0f;
    std::vector<float> probs;
    softmax(logits, 1.0f, probs);
    return std::log(std::max(1e-8f, probs[(size_t)action]));
}

void NeuralNet::accumulateCrossEntropyInto(Scratch& s, int target, float weight,
                                           const std::vector<uint8_t>* validMask) const {
    if (!valid() || target < 0 || target >= outputSize() ||
        s.gw.size() != m_layers.size()) return;
    const std::vector<float>& logits = s.acts.back();
    std::vector<float> probs;
    if (validMask && !validMask->empty()) {
        std::vector<float> ml(logits);
        for (size_t i = 0; i < ml.size(); ++i)
            if (i >= validMask->size() || !(*validMask)[i]) ml[i] = -1e9f;
        softmax(ml, 1.0f, probs);
    } else {
        softmax(logits, 1.0f, probs);
    }
    // d(-log p_target)/dz_i = p_i - [i == target]
    std::vector<float> g(probs.size(), 0.0f);
    for (size_t i = 0; i < probs.size(); ++i)
        g[i] = weight * (probs[i] - (i == (size_t)target ? 1.0f : 0.0f));

    std::vector<const float*> w; std::vector<std::pair<int,int>> d;
    for (const Layer& L : m_layers) { w.push_back(L.w.data()); d.push_back({L.in, L.out}); }
    backpropInto(m_sizes, s, g, w, d, m_tanhOutput);
}

void NeuralNet::accumulateCrossEntropyTargetInto(Scratch& s,
                                                 const std::vector<float>& target,
                                                 float weight,
                                                 const std::vector<uint8_t>* validMask) const {
    if (!valid() || target.empty() || s.gw.size() != m_layers.size()) return;
    const std::vector<float>& logits = s.acts.back();
    std::vector<float> probs;
    if (validMask && !validMask->empty()) {
        std::vector<float> ml(logits);
        for (size_t i = 0; i < ml.size(); ++i)
            if (i >= validMask->size() || !(*validMask)[i]) ml[i] = -1e9f;
        softmax(ml, 1.0f, probs);
    } else {
        softmax(logits, 1.0f, probs);
    }
    // Renormalise the target over the legal set. A visit share for an action
    // the mask now deletes is not evidence about the legal ones.
    double tot = 0.0;
    for (size_t i = 0; i < target.size() && i < probs.size(); ++i) {
        if (validMask && !validMask->empty() &&
            (i >= validMask->size() || !(*validMask)[i])) continue;
        if (target[i] > 0.0f) tot += target[i];
    }
    if (tot <= 0.0) return;

    // d(-sum_i t_i log p_i)/dz_j = p_j - t_j
    std::vector<float> g(probs.size(), 0.0f);
    for (size_t i = 0; i < probs.size(); ++i) {
        double t = 0.0;
        if (i < target.size() && target[i] > 0.0f &&
            (!validMask || validMask->empty() ||
             (i < validMask->size() && (*validMask)[i])))
            t = target[i] / tot;
        g[i] = weight * (probs[i] - (float)t);
    }

    std::vector<const float*> w; std::vector<std::pair<int,int>> d;
    for (const Layer& L : m_layers) { w.push_back(L.w.data()); d.push_back({L.in, L.out}); }
    backpropInto(m_sizes, s, g, w, d, m_tanhOutput);
}

void NeuralNet::accumulatePPOInto(Scratch& s, int action, float advantage,
                                  float oldLogProb, float clipEps,
                                  float entropyCoef,
                                  const std::vector<uint8_t>* validMask,
                                  float mixScale, float mixFloor,
                                  PPOStats* out) const {
    if (!valid() || action < 0 || action >= outputSize() || s.gw.size() != m_layers.size()) return;
    const std::vector<float>& logits = s.acts.back();
    std::vector<float> probs;
    if (validMask && !validMask->empty()) {
        // The same support the decision was made over. See the header note.
        std::vector<float> ml(logits);
        for (size_t i = 0; i < ml.size(); ++i)
            if (i >= validMask->size() || !(*validMask)[i]) ml[i] = -1e9f;
        softmax(ml, 1.0f, probs);
    } else {
        softmax(logits, 1.0f, probs);
    }

    const float p = std::max(1e-8f, probs[(size_t)action]);
    // The behaviour probability THIS policy would now produce, under the same
    // mixture the sample was drawn from. See the header note.
    const float pBeh = std::max(1e-8f, mixScale * p + mixFloor);
    // Clamped before exp: a stale sample can put this ratio far enough out that
    // exp() overflows to inf, and one inf in a gradient poisons every weight it
    // touches -- permanently, because the model is then saved to disk.
    const float ratio = std::exp(std::clamp(std::log(pBeh) - oldLogProb, -20.0f, 20.0f));

    // Beyond the clip, in the direction the advantage is pushing, the objective
    // is FLAT: no gradient at all. That flatness is the mechanism, not a
    // rounding of it -- it is what makes a too-large step worth nothing and so
    // stops the update taking it.
    // DUAL CLIP. Standard PPO bounds how far an update may CHASE an advantage
    // but not how hard it may punish one: with a negative advantage and a ratio
    // above 1 the surrogate is unclipped, so a single stale sample whose ratio
    // has drifted to e^20 can carry a gradient five orders of magnitude larger
    // than its neighbours -- enough to stomp a rare action's probability to the
    // floor in one batch. Rare actions are exactly where ratios drift most,
    // which is how "declare war" and "ceasefire" kept arriving at 0% or 100%
    // depending on which sign got lucky first. Beyond DUAL_CLIP the objective
    // goes flat, the same mechanism the ordinary clip already uses.
    static constexpr float DUAL_CLIP = 4.0f;
    const bool clipped = (advantage > 0.0f && ratio > 1.0f + clipEps) ||
                         (advantage < 0.0f && ratio < 1.0f - clipEps) ||
                         (advantage < 0.0f && ratio > DUAL_CLIP);

    std::vector<float> g(probs.size(), 0.0f);
    if (!clipped) {
        // d(-A*ratio)/dz = A*ratio*(p - onehot), the plain policy gradient with
        // the importance weight folded in.
        for (size_t i = 0; i < probs.size(); ++i)
            g[i] = advantage * ratio * (probs[i] - (i == (size_t)action ? 1.0f : 0.0f));
    }

    // Computed unconditionally, not just when the bonus is on: this is the
    // number the caller's collapse guard reads, and a guard that only sees the
    // policy while the bonus is already running cannot tell it to start.
    float H = 0.0f;
    for (float q : probs) if (q > 1e-8f) H -= q * std::log(q);

    if (entropyCoef > 0.0f) {
        // Loss carries -entropyCoef * H, so the gradient carries
        // +entropyCoef * p_i * (log p_i + H). Added even when the surrogate is
        // clipped: exploration should not switch off just because this
        // particular sample's step was too big.
        for (size_t i = 0; i < probs.size(); ++i) {
            const float q = std::max(1e-8f, probs[i]);
            g[i] += entropyCoef * q * (std::log(q) + H);
        }
    }

    if (out) {
        out->entropy = H;
        out->clipped = clipped;
        // Schulman's k3: (r - 1) - log r. Unbiased, and unlike -log r it is
        // never negative, so a mean over a batch cannot cancel itself to zero
        // while individual samples are far out.
        const float lr_ = std::clamp(std::log(pBeh) - oldLogProb, -20.0f, 20.0f);
        out->kl = (ratio - 1.0f) - lr_;
        int sup = 0;
        if (validMask && !validMask->empty()) {
            for (size_t i = 0; i < probs.size(); ++i)
                if (i < validMask->size() && (*validMask)[i]) ++sup;
        } else {
            sup = (int)probs.size();
        }
        out->support = sup;
    }

    std::vector<const float*> w; std::vector<std::pair<int,int>> d;
    for (const Layer& L : m_layers) { w.push_back(L.w.data()); d.push_back({L.in, L.out}); }
    backpropInto(m_sizes, s, g, w, d, m_tanhOutput);
}

void NeuralNet::accumulateValueInto(Scratch& s, float target) const {
    if (!valid() || outputSize() < 1 || s.gw.size() != m_layers.size()) return;
    std::vector<float> g(outputSize(), 0.0f);
    g[0] = (s.acts.back()[0] - target);
    std::vector<const float*> w; std::vector<std::pair<int,int>> d;
    for (const Layer& L : m_layers) { w.push_back(L.w.data()); d.push_back({L.in, L.out}); }
    backpropInto(m_sizes, s, g, w, d, m_tanhOutput);
}


void NeuralNet::attentionPool(const std::vector<std::vector<float>>& emb,
                              const std::vector<float>& scores,
                              std::vector<float>& pooled,
                              std::vector<float>& attnOut) {
    pooled.clear(); attnOut.clear();
    if (emb.empty() || emb.size() != scores.size()) return;
    const size_t d = emb[0].size();
    // Softmax, shifted by the max for numerical safety: a country with a
    // dominant neighbour produces large scores, and exp() of those overflows.
    float mx = scores[0];
    for (float v : scores) mx = std::max(mx, v);
    attnOut.assign(scores.size(), 0.0f);
    float sum = 0.0f;
    for (size_t i = 0; i < scores.size(); ++i) {
        attnOut[i] = std::exp(scores[i] - mx);
        sum += attnOut[i];
    }
    if (sum <= 0.0f || !std::isfinite(sum)) {
        attnOut.assign(scores.size(), 1.0f / (float)scores.size());
    } else {
        for (float& a : attnOut) a /= sum;
    }
    pooled.assign(d, 0.0f);
    for (size_t i = 0; i < emb.size(); ++i)
        for (size_t k = 0; k < d && k < emb[i].size(); ++k)
            pooled[k] += attnOut[i] * emb[i][k];
}

void NeuralNet::attentionPoolBackward(const std::vector<std::vector<float>>& emb,
                                      const std::vector<float>& attn,
                                      const std::vector<float>& gPooled,
                                      std::vector<std::vector<float>>& gEmb,
                                      std::vector<float>& gScores) {
    gEmb.clear(); gScores.clear();
    if (emb.empty() || emb.size() != attn.size()) return;
    const size_t d = gPooled.size();
    gEmb.assign(emb.size(), std::vector<float>(d, 0.0f));
    gScores.assign(emb.size(), 0.0f);
    // Direct path: d pooled / d e_i = a_i.
    for (size_t i = 0; i < emb.size(); ++i)
        for (size_t k = 0; k < d; ++k)
            gEmb[i][k] = attn[i] * gPooled[k];
    // Through the weights: dL/da_i = <gPooled, e_i>, then softmax's Jacobian
    // a_i (dL/da_i - sum_j a_j dL/da_j).
    std::vector<float> gA(emb.size(), 0.0f);
    for (size_t i = 0; i < emb.size(); ++i) {
        float dot = 0.0f;
        for (size_t k = 0; k < d && k < emb[i].size(); ++k) dot += gPooled[k] * emb[i][k];
        gA[i] = dot;
    }
    float weighted = 0.0f;
    for (size_t i = 0; i < emb.size(); ++i) weighted += attn[i] * gA[i];
    for (size_t i = 0; i < emb.size(); ++i)
        gScores[i] = attn[i] * (gA[i] - weighted);
}

void NeuralNet::accumulateVectorGradInto(Scratch& s,
                                         const std::vector<float>& gradOnOutputs) const {
    if (!valid() || s.gw.size() != m_layers.size()) return;
    if ((int)gradOnOutputs.size() != outputSize()) return;
    for (float g : gradOnOutputs) if (!std::isfinite(g)) return;
    std::vector<const float*> w; std::vector<std::pair<int,int>> d;
    for (const Layer& L : m_layers) { w.push_back(L.w.data()); d.push_back({L.in, L.out}); }
    backpropInto(m_sizes, s, gradOnOutputs, w, d, m_tanhOutput);
}

void NeuralNet::accumulateOutputGradInto(Scratch& s, float gradOnOutput) const {
    if (!valid() || outputSize() < 1 || s.gw.size() != m_layers.size()) return;
    if (!std::isfinite(gradOnOutput)) return;
    std::vector<float> g(outputSize(), 0.0f);
    g[0] = gradOnOutput;
    std::vector<const float*> w; std::vector<std::pair<int,int>> d;
    for (const Layer& L : m_layers) { w.push_back(L.w.data()); d.push_back({L.in, L.out}); }
    backpropInto(m_sizes, s, g, w, d, m_tanhOutput);
}

void NeuralNet::accumulateActionValueInto(Scratch& s, int action, float target) const {
    if (!valid() || s.gw.size() != m_layers.size()) return;
    if (action < 0 || action >= outputSize()) return;
    std::vector<float> g(outputSize(), 0.0f);
    g[action] = (s.acts.back()[action] - target);
    std::vector<const float*> w; std::vector<std::pair<int,int>> d;
    for (const Layer& L : m_layers) { w.push_back(L.w.data()); d.push_back({L.in, L.out}); }
    backpropInto(m_sizes, s, g, w, d, m_tanhOutput);
}

void NeuralNet::mergeScratch(Scratch& s) {
    if (s.n <= 0 || s.gw.size() != m_layers.size()) { s.n = 0; return; }
    if (m_batch.size() != m_layers.size()) {
        m_batch.resize(m_layers.size());
        for (size_t l = 0; l < m_layers.size(); ++l) {
            m_batch[l].w.assign(m_layers[l].w.size(), 0.0f);
            m_batch[l].b.assign(m_layers[l].b.size(), 0.0f);
        }
    }
    for (size_t l = 0; l < m_layers.size(); ++l) {
        for (size_t i = 0; i < m_batch[l].w.size(); ++i) { m_batch[l].w[i] += s.gw[l][i]; s.gw[l][i] = 0.0f; }
        for (size_t i = 0; i < m_batch[l].b.size(); ++i) { m_batch[l].b[i] += s.gb[l][i]; s.gb[l][i] = 0.0f; }
    }
    m_batchN += s.n;
    s.n = 0;
}

void NeuralNet::flushBatch(float lr) {
    if (kNNInferenceOnly || !valid() || m_batchN <= 0 || m_batch.size() != m_layers.size()) {
        m_batchN = 0;
        return;
    }
    const float inv = 1.0f / (float)m_batchN;
    m_adamT++;
    const float b1 = 0.9f, b2 = 0.999f, eps = 1e-8f;
    const float alpha = lr * std::sqrt(1.0f - std::pow(b2, (float)m_adamT)) /
                        (1.0f - std::pow(b1, (float)m_adamT));
    for (size_t l = 0; l < m_layers.size(); ++l) {
        Layer& L = m_layers[l];
        LayerGrad& G = m_batch[l];
        for (size_t i = 0; i < L.w.size(); ++i) {
            float g = G.w[i] * inv;
            G.w[i] = 0.0f;
            if (!std::isfinite(g)) continue;
            g = std::clamp(g, -10.0f, 10.0f);
            L.mw[i] = b1 * L.mw[i] + (1 - b1) * g;
            L.vw[i] = b2 * L.vw[i] + (1 - b2) * g * g;
            L.w[i] -= alpha * L.mw[i] / (std::sqrt(L.vw[i]) + eps);
        }
        for (size_t o = 0; o < L.b.size(); ++o) {
            float g = G.b[o] * inv;
            G.b[o] = 0.0f;
            if (!std::isfinite(g)) continue;
            g = std::clamp(g, -10.0f, 10.0f);
            L.mb[o] = b1 * L.mb[o] + (1 - b1) * g;
            L.vb[o] = b2 * L.vb[o] + (1 - b2) * g * g;
            L.b[o] -= alpha * L.mb[o] / (std::sqrt(L.vb[o]) + eps);
        }
    }
    // One optimiser step per batch, but the update counter still reflects how
    // many experiences went into the model — the epsilon schedule and the
    // dashboard both read it as "how much has this thing seen".
    m_updates += (uint64_t)m_batchN;
    m_batchN = 0;
}

void NeuralNet::valueUpdate(float target, float lr) {
    if (!valid() || outputSize() < 1) return;
    std::vector<float> g(outputSize(), 0.0f);
    g[0] = (inf().acts.back()[0] - target); // d/dy of 0.5*(y-target)^2
    backprop(g, lr);
}

// ─── Softmax / sampling ──────────────────────────────────

void NeuralNet::softmax(const std::vector<float>& logits, float temperature,
                        std::vector<float>& probsOut) {
    probsOut.resize(logits.size());
    if (logits.empty()) return;
    float t = std::max(0.05f, temperature);
    float mx = *std::max_element(logits.begin(), logits.end());
    double sum = 0.0;
    for (size_t i = 0; i < logits.size(); ++i) {
        probsOut[i] = std::exp((logits[i] - mx) / t);
        sum += probsOut[i];
    }
    if (sum <= 0) { // degenerate — uniform
        for (auto& p : probsOut) p = 1.0f / probsOut.size();
        return;
    }
    for (auto& p : probsOut) p = (float)(p / sum);
}

int NeuralNet::samplePolicy(const std::vector<float>& logits, float temperature,
                            std::mt19937& rng) {
    if (logits.empty()) return -1;
    if (temperature <= 0.05f) { // insane end: pure argmax
        return (int)(std::max_element(logits.begin(), logits.end()) - logits.begin());
    }
    std::vector<float> probs;
    softmax(logits, temperature, probs);
    std::uniform_real_distribution<float> d(0.0f, 1.0f);
    float r = d(rng), acc = 0.0f;
    for (size_t i = 0; i < probs.size(); ++i) {
        acc += probs[i];
        if (r <= acc) return (int)i;
    }
    return (int)probs.size() - 1;
}

// ─── Serialization ───────────────────────────────────────

static const uint32_t NN_MAGIC = 0x4F44414Eu; // "NADO"
// v2: Adam moments + step counter ride along with the weights, so resumed
// training keeps its optimizer momentum instead of cold-starting Adam.
static const uint32_t NN_VERSION = 2;

bool NeuralNet::blendToward(const NeuralNet& other, float alpha) {
    if (m_sizes != other.m_sizes || m_layers.size() != other.m_layers.size())
        return false;
    alpha = std::clamp(alpha, 0.0f, 1.0f);
    if (alpha <= 0.0f) return true;
    const float keep = 1.0f - alpha;
    auto mix = [&](std::vector<float>& a, const std::vector<float>& b) {
        if (a.size() != b.size()) return;
        for (size_t i = 0; i < a.size(); ++i) {
            const float v = keep * a[i] + alpha * b[i];
            // A peer that went non-finite must not take this one with it. The
            // model file is scrubbed on load for the same reason.
            a[i] = std::isfinite(v) ? v : a[i];
        }
    };
    for (size_t l = 0; l < m_layers.size(); ++l) {
        Layer& A = m_layers[l];
        const Layer& B = other.m_layers[l];
        mix(A.w, B.w);   mix(A.b, B.b);
        mix(A.mw, B.mw); mix(A.vw, B.vw);
        mix(A.mb, B.mb); mix(A.vb, B.vb);
    }
    // Experience is additive across workers: two processes that have each seen
    // a million samples have, between them, produced a model informed by two
    // million. The Adam step counter is NOT — it indexes the bias correction,
    // and inflating it would flatten the correction for everyone.
    m_updates = std::max(m_updates, other.m_updates);
    m_adamT = std::max(m_adamT, other.m_adamT);
    return true;
}

void NeuralNet::serialize(std::vector<uint8_t>& out) const {
    auto put32 = [&](uint32_t v) {
        out.push_back(v & 0xFF); out.push_back((v >> 8) & 0xFF);
        out.push_back((v >> 16) & 0xFF); out.push_back((v >> 24) & 0xFF);
    };
    auto putf = [&](float f) { uint32_t v; memcpy(&v, &f, 4); put32(v); };
    put32(NN_MAGIC);
    put32(NN_VERSION);
    put32((uint32_t)m_sizes.size());
    for (int s : m_sizes) put32((uint32_t)s);
    put32((uint32_t)(m_updates & 0xFFFFFFFFu));
    put32((uint32_t)m_adamT);
    for (const Layer& L : m_layers) {
        for (float f : L.w) putf(f);
        for (float f : L.b) putf(f);
        // An inference-only net has no moments; the format still carries them.
        auto moments = [&](const std::vector<float>& v, size_t n) {
            if (v.size() == n) for (float f : v) putf(f);
            else for (size_t i = 0; i < n; ++i) putf(0.0f);
        };
        moments(L.mw, L.w.size());
        moments(L.vw, L.w.size());
        moments(L.mb, L.b.size());
        moments(L.vb, L.b.size());
    }
}

size_t NeuralNet::serializedBytes() const {
    // magic, version, layer count, the sizes, updates, Adam's step; then per
    // layer w and b and their two moments each (written as zeros when absent).
    size_t n = 4 * (3 + m_sizes.size() + 2);
    for (const Layer& L : m_layers) n += 4 * 3 * (L.w.size() + L.b.size());
    return n;
}

bool NeuralNet::replicateOutputBlocks(const NeuralNet& narrow,
                                     int blockSize, int blocks) {
    if (blockSize <= 0 || blocks <= 0) return false;
    if (m_sizes.size() != narrow.m_sizes.size()) return false;
    if (m_layers.size() != narrow.m_layers.size() || m_layers.empty()) return false;
    // Everything but the output width has to match, or these are not the same
    // net with a wider head and copying rows between them means nothing.
    if (!std::equal(m_sizes.begin(), m_sizes.end() - 1, narrow.m_sizes.begin()))
        return false;
    if (narrow.m_sizes.back() != blockSize) return false;
    if (m_sizes.back() != blockSize * blocks) return false;

    // Hidden layers are shared outright; only the last one fans out.
    for (size_t l = 0; l + 1 < m_layers.size(); ++l) m_layers[l] = narrow.m_layers[l];

    Layer& dst = m_layers.back();
    const Layer& src = narrow.m_layers.back();
    if (src.in != dst.in) return false;
    for (int b = 0; b < blocks; ++b)
        for (int r = 0; r < blockSize; ++r) {
            const int to = b * blockSize + r;
            std::copy(src.w.begin() + (size_t)r * src.in,
                      src.w.begin() + (size_t)(r + 1) * src.in,
                      dst.w.begin() + (size_t)to * dst.in);
            dst.b[to] = src.b[r];
        }
    // Adam state deliberately NOT copied: the moments describe a different
    // parameter set and carrying them over would apply one output's momentum to
    // twelve others. They rebuild within a few hundred updates.
    m_updates = narrow.m_updates;
    return true;
}

bool NeuralNet::deserialize(const uint8_t* data, size_t size) {
    MemSource src(data, size);
    return deserialize(src);
}

bool NeuralNet::deserialize(ByteSource& src) {
    auto get32 = [&](uint32_t& v) -> bool {
        uint8_t b[4];
        if (!src.read(b, 4)) return false;
        v = b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t)b[3] << 24);
        return true;
    };
    auto getf = [&](float& f) -> bool {
        uint32_t v; if (!get32(v)) return false; memcpy(&f, &v, 4); return true;
    };
    uint32_t magic, ver, n;
    if (!get32(magic) || magic != NN_MAGIC) return false;
    if (!get32(ver) || ver != NN_VERSION) return false;
    if (!get32(n) || n < 2 || n > 16) return false;
    std::vector<int> sizes(n);
    for (auto& s : sizes) { uint32_t v; if (!get32(v) || v == 0 || v > 4096) return false; s = (int)v; }
    // Architecture must match what the code expects — refuse otherwise so a
    // stale model file can't silently misbehave.
    //
    // ONE exception: a policy head that has GAINED actions. Adding an action to
    // a module (a new order the AI can give) changes only the output width, and
    // refusing the file over that would throw away every hour of training in it
    // — including the economy, politics and navy heads, which did not change at
    // all. The old outputs keep their learned weights and the new ones start
    // from their Xavier initialisation, which is exactly the right prior: an
    // action nothing has ever been learned about should start neutral.
    //
    // A SECOND exception, by the same argument from the other end: a net that
    // has gained INPUTS. Adding a feature -- a fact the AI can now see --
    // widens only the first layer, and refusing the file over it would discard
    // every net in the model over a change none of them had a chance to be
    // wrong about. The difference from the output case is what the new weights
    // start at: a new ACTION should start neutral, so Xavier is right, but a
    // new FEATURE must start IGNORED, or the model's behaviour changes the
    // instant it loads. The new columns are zeroed below, which makes the
    // widened net compute exactly what the narrow one did and leaves it to
    // learn what the feature is worth.
    bool grewOutputs = false, grewInputs = false;
    if (!m_sizes.empty() && sizes != m_sizes) {
        const bool sameShape = sizes.size() == m_sizes.size();
        const bool sameExceptLast =
            sameShape && std::equal(sizes.begin(), sizes.end() - 1, m_sizes.begin());
        const bool sameExceptFirst =
            sameShape && std::equal(sizes.begin() + 1, sizes.end(), m_sizes.begin() + 1);
        if (sameExceptLast && sizes.back() < m_sizes.back())        grewOutputs = true;
        else if (sameExceptFirst && sizes.front() < m_sizes.front()) grewInputs = true;
        else return false;
    }
    const int fileOutputs = sizes.back();
    uint32_t updates, adamT;
    if (!get32(updates)) return false;
    if (!get32(adamT)) return false;

    // Build at the TARGET shape when migrating, so the extra output rows keep
    // their fresh initialisation, and read the file's (narrower) rows into it.
    const std::vector<int> target = (grewOutputs || grewInputs) ? m_sizes : sizes;
    const bool keepTanhOut = m_tanhOutput;
    *this = NeuralNet(target, 1234);
    m_tanhOutput = keepTanhOut;
    m_updates = updates;
    m_adamT = (int)adamT;
    m_fileOutputs = fileOutputs;
    m_fileInputs = sizes.front();
    for (size_t l = 0; l < m_layers.size(); ++l) {
        Layer& L = m_layers[l];
        const int fileOut = sizes[l + 1];
        const int fileIn = sizes[l];
        // Only the last layer can differ, and only in its output count.
        auto readInto = [&](std::vector<float>& dst, int rows, int cols) -> bool {
            for (int o = 0; o < rows; ++o)
                for (int i = 0; i < cols; ++i)
                    if (!getf(dst[(size_t)o * L.in + i])) return false;
            return true;
        };
        auto readVec = [&](std::vector<float>& dst, int n) -> bool {
            for (int o = 0; o < n; ++o) if (!getf(dst[o])) return false;
            return true;
        };
        // Moments a net does not keep (inference-only) are read and dropped.
        auto skip = [&](size_t n) -> bool {
            float f;
            for (size_t i = 0; i < n; ++i) if (!getf(f)) return false;
            return true;
        };
        const size_t nw = (size_t)fileOut * fileIn;
        if (!readInto(L.w,  fileOut, fileIn)) return false;
        if (!readVec (L.b,  fileOut))         return false;
        if (L.mw.empty() ? !skip(nw) : !readInto(L.mw, fileOut, fileIn)) return false;
        if (L.vw.empty() ? !skip(nw) : !readInto(L.vw, fileOut, fileIn)) return false;
        if (L.mb.empty() ? !skip(fileOut) : !readVec(L.mb, fileOut))   return false;
        if (L.vb.empty() ? !skip(fileOut) : !readVec(L.vb, fileOut))   return false;
    }
    if (grewOutputs)
        printf("[AI] Policy head widened %d -> %d actions; existing weights kept\n",
               sizes.back(), m_sizes.back());
    if (grewInputs) {
        // ZERO, not Xavier. Every weight reading a feature the file never saw
        // must contribute nothing, so the widened net reproduces the narrow
        // one's output bit for bit on its first forward pass. The Adam moments
        // go with them: a stale moment on a brand-new weight would take a large
        // first step in a direction nothing has evidence for.
        Layer& L0 = m_layers[0];
        const int oldIn = sizes.front();
        for (int o = 0; o < L0.out; ++o)
            for (int i = oldIn; i < L0.in; ++i) {
                const size_t k = (size_t)o * L0.in + i;
                L0.w[k] = 0.0f;
                if (!L0.mw.empty()) { L0.mw[k] = 0.0f; L0.vw[k] = 0.0f; }
            }
        printf("[AI] Input widened %d -> %d features; new inputs start ignored\n",
               oldIn, L0.in);
    }
    // Self-heal models poisoned by earlier NaN/inf reward bugs: a single NaN
    // weight makes every forward pass NaN (0*NaN==NaN), and a NaN Adam moment
    // re-poisons the weight on its next update. Zero non-finite values, clamp
    // the survivors — weights of magnitude 1e6+ (past-poison fallout) overflow
    // the backward pass into inf and regenerate the NaNs — and keep second
    // moments non-negative (Adam divides by sqrt(v)).
    for (Layer& L : m_layers) {
        auto scrub = [](std::vector<float>& v, float lim) {
            for (float& f : v) {
                if (!std::isfinite(f)) f = 0.0f;
                else f = std::clamp(f, -lim, lim);
            }
        };
        scrub(L.w, 50.0f);   scrub(L.b, 50.0f);
        scrub(L.mw, 1e3f);   scrub(L.mb, 1e3f);
        auto scrubVar = [](std::vector<float>& v) {
            for (float& f : v) {
                if (!std::isfinite(f) || f < 0.0f) f = 0.0f;
                else if (f > 1e6f) f = 1e6f;
            }
        };
        scrubVar(L.vw); scrubVar(L.vb);
    }
    return true;
}

bool NeuralNet::save(const std::string& path) const {
    std::vector<uint8_t> buf;
    serialize(buf);
    // Write to a temporary beside the target, then rename into place. rename()
    // is atomic, so a reader always sees either the whole previous model or the
    // whole new one. Writing in place left an 11MB window on every save during
    // which the file was truncated or half-written: quitting, crashing, or
    // starting a second instance in that window destroyed the model. With tens
    // of millions of updates invested in it, that is not an acceptable risk.
    std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    size_t w = fwrite(buf.data(), 1, buf.size(), f);
    if (fclose(f) != 0 || w != buf.size()) { std::remove(tmp.c_str()); return false; }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) { std::remove(tmp.c_str()); return false; }
    return true;
}

bool NeuralNet::load(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return false; }
    std::vector<uint8_t> buf((size_t)n);
    size_t r = fread(buf.data(), 1, buf.size(), f);
    fclose(f);
    if (r != buf.size()) return false;
    return deserialize(buf.data(), buf.size());
}
