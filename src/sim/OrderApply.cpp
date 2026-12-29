// sim::apply -- the one function an Order needs Game for. Kept out of Order.cpp
// so the codec can be tested without linking the game. See Order.h.
#include "Order.h"
#include "../Game.h"
#include "../ai/AISystem.h"

#include <cstdio>
#include <type_traits>

// Game's queues are private; this is the one struct Game names as a friend for
// them. A struct rather than befriending sim::apply itself because a friend
// FUNCTION has to be declared, with the Order variant spelled out, before
// Game.h can name it -- and Game.h should not have to include this header.
struct OrderApplier {
    /// A diplomatic action has entered the queue: the bookkeeping that the
    /// immediate path does at once, done now that it is true.
    static void noteQueued(Game& g, const PendingDiplomaticAction& da) {
        if (da.action == "call_to_arms") g.noteCallToArmsSent(da);
        else if (da.action == "declare_war" && g.m_ai) g.m_ai->noteWarDeclared(g.cidForIso(da.sourceIso));
    }
    /// A buffered diplomatic action, applied: refused if guarded and its
    /// target has reached the cap, otherwise through the game's own door. A
    /// refused declaration tries its fallbacks, in the decider's order.
    template <class Guard>
    static bool applyDiplomacy(Game& g, const PendingDiplomaticAction& da, const Guard& gd) {
        static const bool trace = OD_ENV("OD_AI_ORDER_TRACE") != nullptr;
        const bool capped = gd.cap > 0 && g.countAttackers(gd.targetIso) >= gd.cap;
        // A proposal whose door a proposal applied earlier this turn has closed.
        const int dsrc = gd.door ? g.cidForIso(da.sourceIso) : -1;
        const int dtgt = gd.door ? g.cidForIso(da.targetIso) : -1;
        const bool shut = gd.door && g.m_ai && !g.m_ai->diploDoorOpen(dsrc, dtgt);
        if (!capped && !shut && g.queueDiplomaticAction(da)) {
            if (gd.door && g.m_ai) g.m_ai->diploCloseDoor(dsrc, dtgt);
            noteQueued(g, da);
            return true;
        }
        if (trace) {
            printf("[ORD] refused %s %s->%s: %s;", da.action.c_str(), da.sourceIso.c_str(),
                   da.targetIso.c_str(), capped ? "pile-on cap" : shut ? "door closed" : "channel or limit");
            for (const sim::WarFallback& f : gd.fallbacks)
                printf(" else %s/%d(%d)", f.targetIso.c_str(), f.cap, g.countAttackers(f.targetIso));
            printf("\n");
        }
        for (const sim::WarFallback& f : gd.fallbacks) {
            if (f.cap > 0 && g.countAttackers(f.targetIso) >= f.cap) continue;
            const int src = g.cidForIso(da.sourceIso), tgt = g.cidForIso(f.targetIso);
            if (src < 0 || tgt < 0 || !g.m_ai) continue;
            PendingDiplomaticAction alt = da;
            alt.targetIso = f.targetIso;
            // What the world is told this war is for, chosen for THIS target.
            // Drawn here, and only when a fallback is actually taken, so a
            // declaration that lands as decided draws nothing extra.
            alt.statedGoal = g.m_ai->restateWarGoal(src, tgt);
            if (!g.queueDiplomaticAction(alt)) continue;
            if (trace) printf("[ORD] fallback declare_war %s->%s\n", alt.sourceIso.c_str(), alt.targetIso.c_str());
            noteQueued(g, alt);
            return true;
        }
        return false;
    }
    static void apply(Game& g, const sim::Order& o) {
        std::visit([&g](const auto& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, PendingDiplomaticAction>) g.m_pendingDiplomaticActions.push_back(x);
            else if constexpr (std::is_same_v<T, PendingUpgrade>)        g.m_pendingUpgrades.push_back(x);
            else if constexpr (std::is_same_v<T, PendingSpecialization>) g.m_pendingSpecializations.push_back(x);
            else if constexpr (std::is_same_v<T, PendingRecruitment>)    g.m_pendingRecruitments.push_back(x);
            else if constexpr (std::is_same_v<T, PendingMoveOrder>)      g.m_pendingMoveOrders.push_back(x);
            else if constexpr (std::is_same_v<T, PendingDisbandOrder>)   g.m_pendingDisbandOrders.push_back(x);
            else if constexpr (std::is_same_v<T, sim::WithdrawOrder>)    g.m_pendingWithdraws.push_back(x.provinceId);
            else if constexpr (std::is_same_v<T, PendingShipBuild>)      g.m_pendingShipBuilds.push_back(x);
            else if constexpr (std::is_same_v<T, PendingScrapShip>)      g.m_pendingScrapShips.push_back(x);
            else if constexpr (std::is_same_v<T, PendingEmbark>)         g.m_pendingEmbarkations.push_back(x);
            else if constexpr (std::is_same_v<T, PendingArtilleryOrder>) g.m_pendingArtilleryOrders.push_back(x);
            else if constexpr (std::is_same_v<T, PendingShipMoveOrder>)  g.m_pendingShipMoveOrders.push_back(x);
            else if constexpr (std::is_same_v<T, PendingShipEngageOrder>) g.m_pendingShipEngageOrders.push_back(x);
            else if constexpr (std::is_same_v<T, PendingShipBombardOrder>) g.m_pendingShipBombardOrders.push_back(x);
            else if constexpr (std::is_same_v<T, PendingShipDisembark>)  g.m_pendingShipDisembarks.push_back(x);
            else if constexpr (std::is_same_v<T, odair::Order>)          g.addAirOrder(x);
            else { static_assert(std::is_same_v<T, odair::Mission>, "unhandled Order kind");
                   g.addAirMission(x); }
        }, o);
    }
};

namespace sim {
void apply(Game& g, const Order& o) { OrderApplier::apply(g, o); }

thread_local const OrderSink* t_decisionSink = nullptr;
thread_local bool t_inSimulDecision = false;

int BufferedOrderSink::flush(Game& g) {
    // Moved out first: an apply that re-entered the sink would otherwise
    // append to the vector being walked.
    std::vector<Order> buf = std::move(m_buf);
    std::vector<Guard> guard = std::move(m_guard);
    m_buf.clear();
    m_guard.clear();
    int refused = 0;
    for (size_t i = 0; i < buf.size(); ++i) {
        if (const auto* da = std::get_if<PendingDiplomaticAction>(&buf[i])) {
            if (!OrderApplier::applyDiplomacy(g, *da, guard[i])) ++refused;
            continue;
        }
        OrderApplier::apply(g, buf[i]);
    }
    return refused;
}
} // namespace sim
