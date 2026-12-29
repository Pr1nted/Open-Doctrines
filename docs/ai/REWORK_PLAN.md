# Parrot Zero rework plan

The plan for turning Parrot Zero from a set of per-module policy nets into a
search-based engine, in the manner of a chess engine: generate candidate moves,
look ahead, and score positions with an evaluator. It also covers the network
visualiser. Both are planned for 1.3.4b.

This document is the plan. The groundwork it lists is meant to land before the
rework starts, and it must not change how the current AI plays:
`OD_DECISION_HASH` has to stay identical through every groundwork step.

## Where Parrot Zero is today

A summary. `wiki/AI-Architecture.md` is the full reference.

- **Decisions.** `AISystem::takeTurn` (`src/ai/AISystem.cpp`) runs once per
  country per turn. Four modules (economy, politics, war, navy) each pick one
  action from a small fixed menu: 12, 12, 8 and 7 actions. Legality masks gate
  the menus. A stance head picks a posture, and learned heads score war
  targets and attacks.
- **Execution.** Each chosen action expands into real orders through about
  10,000 lines of hand-written executors and reflexes (`execEconomy`,
  `execWar`, garrison, redeploy, peace, campaign...). Those write straight
  into `Game::m_pending*`.
- **Networks.** Small MLPs (`src/ai/NeuralNet.*`). A shared trunk
  (143→512→320) feeds policy, Q and value heads per module. There is also a
  neighbour-attention encoder and a MuZero-style latent dynamics net. Weights
  are in `data/ai/model.bin` (ODAZ/ODAI).
- **Search.** There is some, but it never touches the real game:
  - `mctsPolicy` is PUCT over the *latent* dynamics model. It is off by
    default.
  - `searchScores` is a 1-ply plus beam-3 2-ply search, also in latent space.
  - Both search one module of one country, and never model opponents.
- **Training.** In-repo self-play: PPO, behaviour cloning from the scripted
  book, and a league of frozen checkpoints. Parallelism is separate processes
  whose models are averaged (`tools/train_parallel.py`).

## Why it plays badly

These are the structural reasons, not the tuning ones.

1. **It never looks ahead in the real game.** Each decision is one forward
   pass on 143 summary features. It cannot see that an attack leaves its
   capital open, or that a war will draw in a guarantor.
2. **What it learns is not what happens.** The nets choose a macro action,
   and hand-written executors decide what that means in orders. The reward
   therefore credits the net for the executors' choices.
3. **Opponents are invisible.** Forty countries move at once, and every one
   of them decides as though the others will stand still.
4. **The value signal is weak.** Learned value heads over coarse features
   take the place of an evaluation of the position.

A chess engine avoids all four: it generates legal moves, plays them forward
on a copy of the position, and scores the results. Every structural blocker
below exists because Open Doctrines cannot do those three things yet.

## The target engine

```
              ┌──────────────────────────────────────────────┐
  WorldState ─┤ MoveGen: candidate order sets, per country    │
  (copyable)  │  (macro plans compiled to orders, pruned by   │
              │   a policy prior)                             │
              ├──────────────────────────────────────────────┤
              │ Search: for the acting country, over its      │
              │  candidates; opponents answer with a fast     │
              │  policy (sampled), N turns deep               │
              ├──────────────────────────────────────────────┤
              │ step(WorldState, Orders[]) → WorldState       │
              │  (the real turn resolution, deterministic)    │
              ├──────────────────────────────────────────────┤
              │ Evaluator: hand-written terms first, then a   │
              │  value net trained on search results          │
              └──────────────────────────────────────────────┘
```

- **Search algorithm.** Simultaneous moves and around 40 players rule out
  plain alpha-beta. Two options fit:
  - Sampled-opponent MCTS: the acting country is searched, and the other
    countries play their policy net's moves.
  - Best-response search at a shallow depth, 1 to 3 turns, with a small
    number of candidate order sets per country.

  Start with the second. It is cheaper, easier to debug, and it is what the
  evaluator needs first.
- **Move generation.** Candidates are *plans*, not single orders: "attack
  X with the southern front", "build 3 divisions and hold". Plans compile to
  order sets. The existing executors are the first plan compilers, so the
  10,000 lines are reused rather than thrown away.
- **Evaluator.** Start hand-written and readable: land, manpower, industry,
  frontline balance, threat from neighbours, alliance coverage. Once search
  works, replace it with a value net trained on search outcomes. That is the
  AlphaZero loop: search improves on the net, and the net learns the
  search's results.
- **Budget.** Search runs on the host only, as now. It runs inside the
  multiplayer turn timer, with a hard node and time budget. Low-end builds
  (DOS, Wii, 3DS, web) keep the depth-0 policy, which is today's behaviour.

## Groundwork, in order

Each item is behaviour-neutral. It ships with a test that the decision hash
and the save round trip are unchanged.

1. **One `Order` type.** About 15 `Pending*` structs (`src/GameStructs.h`)
   become alternatives of a single `Order` variant, with
   `apply(Game&, const Order&)` and a byte encoding. The multiplayer wire's
   order encoding is the starting point. Everything that issues orders,
   including the AI executors, goes through it.
   - *Unlocks:* move generation can emit orders, the visualiser can display
     them, and the AI's real action space becomes visible.
   - **Done (groundwork).** `sim::Order` in `src/sim/Order.h`: a variant over
     the 14 `Pending*` structs plus `WithdrawOrder` for `m_pendingWithdraws`.
     `sim::apply` (`src/sim/OrderApply.cpp`) is exactly the push into the
     matching queue, no validation. The byte encoding (`encodeOrder` /
     `decodeOrder`) is little-endian with pinned `OrderKind` tags numbered in
     the wire's key order; `orderKindName` returns the wire's keys. The
     multiplayer wire itself is JSON and is unchanged. `OrderCodecTest`
     round-trips every kind and refuses every truncation.
   - *Left:* the player's UI, `mpApplyOrders`, mods and scripts still push
     into `m_pending*` directly. They validate and charge first, so each needs
     its check kept in front of `apply`.
2. **An `AIPlayer` interface.** `decide(const WorldView&, cid) →
   std::vector<Order>` replaces direct writes into `m_pending*`. Parrot Zero
   becomes the first implementation behind it.
   - *Unlocks:* a second engine can be developed beside Parrot Zero, chosen
     per country or per difficulty, and A/B-tested with `tools/ai_ab.py`.
   - **Done (groundwork).** `AIPlayer` (`src/ai/AIPlayer.h`): `beginTurn`,
     `takeTurn(cid, sim::OrderSink&)`, `endTurn`, `decideDiplomacy`,
     `setTraceSink`. `AISystem` implements it, and the turn loop
     (`Game_TurnLogic.cpp`) calls those three through it with a
     `sim::ImmediateOrderSink`. All 25 sites in `AISystem.cpp` that push a
     new order now call `issueOrder`, which goes to the sink.
   - *Left, for 1.3.4b* (also listed beside `m_orderSink` in `AISystem.h`):
     diplomacy through `Game::queueDiplomaticAction` (it validates and answers
     whether it queued) and in-place edits of queued diplomatic actions; edits
     and removals of queued orders (move-order `pct` top-ups, the ship-move
     re-route that erases a voyage, the disembark rewrite); `orderWithdraw`;
     every read of the queues. The reads are why the sink must apply at once
     for now: the executors check the queues to avoid issuing an order twice.
   - **Reads done (Dec 2026, groundwork for parallel decisions).** Every dedup
     scan in `AISystem.cpp` and `AirBrain.cpp` goes through `pendingAny` /
     `pendingEach`, which read the queue and then the sink's unapplied orders
     (`OrderSink::buffered()`). Two game functions the AI calls while deciding
     read queues too, and found by tracing rather than by reading:
     `Game::availableManpower` (queued recruits) and `Game::projectIncome`
     (queued upgrades and hulls); they read the decision's buffer through the
     thread-local `sim::t_decisionSink`. The naval re-route's erase also
     retracts from the buffer (`OrderSink::retract`). `sim::BufferedOrderSink`
     holds orders until `flush`. **`OD_AI_BUFFERED_SINK=1` runs every country
     through one and is byte-identical to the immediate sink**: 15,908 orders
     over 60 turns (`OD_AI_ORDER_TRACE=1` diff), and the whole eval output on
     seeds 7 and 520103, 2 maps x 100 turns. Still direct, and still fine
     because they apply at once in both modes: diplomacy
     (`queueDiplomaticAction`, the ceasefire-terms writes). Truly
     cross-country: the pile-on cap's count of every country's pending
     declarations, and `decideDiplomacy`'s reads of another country's
     ceasefire terms. **The cap must NOT read a start-of-turn snapshot.** It
     counts declarations queued earlier the same turn on purpose -- that is
     the herd it stops, the ~70 countries that once all declared on one
     player in a single turn -- and a snapshot would read zero for all of
     them. The design that keeps it: diplomacy goes through the sink too, and
     the cap is applied when the buffered declarations are applied, in id
     order. `OD_AI_SIMULTANEOUS=1` (both phases single-threaded, decisions
     against the same world, applied in id order) reads the live queue for
     now, so the cap works as before. Measured on 8 fresh seeds x 120 turns
     against the sequential turn: rating 135 +/- 11 vs 143 +/- 6, land 41.4%
     vs 43.7% -- inside the noise (~31 unpaired), in the direction a lost
     same-turn view would predict.
   - **Diplomacy now goes through the sink** (Dec 2026). A buffered decision
     checks `Game::diplomacyAllowed` (the rules `queueDiplomaticAction`
     enforces, reading its own buffer too) and the order applies through
     `queueDiplomaticAction` again. An opportunistic declaration carries the
     pile-on cap and the decider's other admissible targets
     (`sim::WarFallback`): refused at apply, it falls back to the first under
     its cap. Calls to arms are split into `prepareCallToArms` and
     `noteCallToArmsSent`, so the cooldown is spent only for a call sent. Wars
     are counted when queued (`noteWarDeclared`), not when decided. Immediate
     and buffered play stay byte-identical to the baseline (seeds 7, 520103).
   - Deciding blind of each other cost more than the cap: on seed 7, 120 of
     131 declarations were refused at apply, 119 of them by countries with no
     other admissible target, and rebellion wars rose 23 -> 49. A refused war
     still spent the turn. **The claims board** fixes it:
     `AISystem::beginWarClaims` registers, in apply order, the target each
     country's deterministic rule picks; deciding, the cap counts claims of
     countries ahead in the order. Refusals 0, rebellion wars 26.
     `OD_AI_SIMUL_CLAIMS_OFF=1` turns it off.
   - Measured, same binary, same 8 seeds x 120 turns: sequential 143 +/- 6
     (land 43.74%, survival 71), simultaneous with claims 139 +/- 7 (land
     41.40%, survival 80). Inside the noise (~21 unpaired); the earlier
     135 +/- 11 was before diplomacy went through the sink.
   - **Toward threads.** A decision that can run on a thread is one whose
     orders do not depend on which decisions ran before it. Phase A now runs
     every economy before any decision, and each country draws from its own
     RNG stream (`AISystem::seedSimulDecision`: one draw of `m_rng`, mixed
     with the id; `m_rng` is put back afterwards). `OD_AI_SIMUL_ORDER=reverse`
     decides in the opposite order and applies in the usual one;
     `OD_AI_ORDER_TRACE` dumps every held order by id (`[SIMORD]`), so the two
     runs diff to the first country that moved. Seed 7: the first difference
     is turn 0, NAP requests from cids 4, 6 and 7 naming other partners. The
     partner is scored by `predictAcceptance` on the partner's own state, and
     a partner that decided first has already written to it.
   - That was not the features (snapshotting every country's features
     before the decisions, `m_simulFeatures`, left it unchanged, though it
     stays: threads need that read to be a copy). It was the diplomacy
     doors: `diploCoolDown` closes the pair's cooldown (symmetric) and gives
     the target four quiet turns, so the first proposer in the list shut the
     door on everyone after it. In a simultaneous turn the doors now close
     when the proposal is APPLIED (`diploCloseDoor`, from OrderApplier), every
     decision reads them as the turn began, and a proposal whose door an
     earlier one closed is refused at apply (`issueGuarded(..., door)`;
     "door closed" under `OD_AI_ORDER_TRACE`). Seed 7, 4 turns: forward and
     reverse held orders identical (2,172 each), 7 refused at apply. 100
     turns x 2 maps: 3 lines differ, all ceasefire payments a few gold apart
     -- a demand is a quarter of the other side's treasury, and the
     treasury-moving executors below spend during the decision. Immediate
     and buffered still match the baseline.
   - **Forward equals reverse, exactly.** The ceasefire demand read the
     other side's live treasury, which that side spends during its own
     decision. It now reads `AISystem::seenTreasury`: the decider's own live,
     everyone else's as the turn began (`m_simulTreasury`). Every direct
     treasury write in `AISystem.cpp` is to the decider's own, so that was
     the only cross read. Five seeds x 2 maps x 100 turns: forward and
     reverse byte-identical; seed 11, 30 turns: all 20,166 held orders
     identical. So a decision now depends only on the turn's start and its
     own writes -- the rule threads need: **a decision writes only its own
     country, and reads others as the turn began.**
   - **What threads would buy.** `OD_AI_SIMUL_TIME`: deciding is 1.4 s of a
     19 s eval run (43 countries, about 7%), and 64 ms a turn on 1939 (66
     countries, roughly 15-20% of a turn without loading). Resolution stays
     serial, so four threads save at most about an eighth of a turn.
   - **Per-decision state (done).** `AISystem::DecisionLocal` holds what one
     decision reads and writes and nothing else does: the RNG stream, the
     order sink, the per-country switches, the relational candidates, the
     no-op flag, and, held for the end of the phase, the stance pick, the
     decision log, the teacher counts, the stance counters and a TrainStats
     per cohort (`TrainStats::add`; a `static_assert` on its size stops a
     new field being left out). `L()` is the main thread's copy or a
     worker's. One thread or many, a simultaneous decision runs the same way
     (`decideOnWorker`) and its writes land in id order, so one thread and N
     must match exactly. Networks keep their activations and primed prefix
     in a `NeuralNet::InferState`, private per thread while a worker decides.
     `TextFormat` is per thread everywhere (`util/ThreadTextFormat.h`, shadowed
     in `i18n/Text.h` like `DrawText`). The per-country caches, `m_pending`
     and the three research maps get every decider's entry before any thread
     starts (each with the value a missing entry already meant). The income
     caches are per thread inside a decision, and a dropped snapshot reaches
     the shared map afterwards (`Game::dropIncomeSnapshot`). The default
     mode, the buffered mode and the one-thread simultaneous trace are all
     unchanged by this.
   - **Threads (`OD_AI_SIMUL_THREADS`, development only).** Built behind
     the flag and run under a ThreadSanitizer build until it reported nothing
     (3 maps x 10 turns, seed 520103, 4 threads). Measured: the decision
     phase after turn 0 went 1,657 ms -> 702 ms over 60 turns (2.4x), and
     the whole run 19.7 s -> 18.5-19.0 s, because deciding is that small a
     share of a turn. Four threads produce the same 30-turn order trace as one, byte
     for byte, and one produces the same as before threads existed. What it
     took, by kind:
     - **per-decision state** in `DecisionLocal` (stats, stance, log, teacher
       counts, the pending target/attack candidates, `declaredUnprovoked`,
       `popPick`'s answers, withdrawn ship voyages);
     - **entries made up front** for every `[cid]` write into a shared map
       (AISystem's per-country maps, research, nationalisation and ethnic
       policy -- the last two taken out again if still empty, so saves do not
       change), and lazily built caches filled before the threads start
       (coastal provinces, port anchors, trend bounds, the median army);
     - **atomic counters** for every `static long long` probe, a mutex for the
       probe maps and sums; and threads refuse to start under the probes that
       a decision also reads back (`OD_ACT_HIST`, the reattack and war-bar
       probes);
     - **copy-on-write for the two Game lists a decision appends to**:
       `enactPolicy`/`cancelPolicy` (`Game::activePolicies()`, a decision's
       own copy from its first write) and `openCampaign`/`closeCampaign`.
       Each decision sees its own changes and everyone else's as the turn
       began; the copies are merged in id order before phase B, which is the
       layout a sequential pass leaves;
     - other countries' treasuries read from the turn-start snapshot
       (`seenTreasury`).
     Still to do before it is more than a development flag: TSan over long
     runs, monuments, population actions (`populationExchange` runs inside
     a decision and moves people between TWO countries -- a cross-country
     write TSan has not caught only because it is rare),
     `payWarMaterials` and ships audited the same way, and a measured
     speedup -- which can be an eighth of a turn at most (above).
   - What the executors still write to `Game` directly, bypassing the sink
     (`AISystem.cpp`, `AirBrain.cpp`): research choice and allocation,
     pacification, `enactPolicy`/`cancelPolicy`, `setEthnicPolicyOption`,
     monuments (build, upgrade, activate), `nationalise`, `issuePopAction`,
     `populationExchange`, `payWarMaterials`, `openCampaign`, ceasefire terms,
     `m_ships` and ship move orders. Each needs an `Order` (applied in phase
     B, in id order) or a proof that no other decision reads it, before the
     reverse run can match. Then threads also need: the per-decision members
     (`m_scriptedThisCountry`, `m_leagueThisCountry`, `m_randomThisCountry`,
     `m_pendingTargetChosen`, `m_orderSink`, `m_lastMixScale`, the fog lens's
     swap of `m_stats`) moved into a per-decision context, the per-country
     maps pre-sized so no insert rehashes under a reader, and about 260
     function statics in `AISystem.cpp` made atomic, const or per-thread.
     `decide(const WorldView&, cid) -> vector<Order>` needs those reads gone,
     which needs `WorldState` (item 4). `Game::m_ai` is still an `AISystem*`
     for training, overlay and bench calls, and the diplomacy callers still
     use it directly.
3. **Deterministic randomness everywhere.** The four leftover `rand()` calls
   in turn resolution and the `srand(time)` seeding move onto `simRand()`.
   `g_simRng` becomes a member of the state instead of a file static.
   Iteration over unordered maps in resolution becomes sorted.
   - This does change the dice. It is the one item that moves the decision
     hash, so it lands alone, with a new determinism baseline.
   - **Done.** The `rand()`/`srand(time)` calls were already gone from
     resolution. `g_simRng` is now `WorldState::simRng`, reached through Game
     members (`simRand` and friends), so a copied world rolls its own dice.
     Sorted iteration was achieved at the source: `CountryMap` and `ProvinceMap`
     store their entries in `std::map`, not `unordered_map`, so every pass over
     countries or provinces -- in resolution and everywhere else -- runs in id
     order on any toolchain, with no per-loop sorting to forget. Cost: +2.8%
     turn time on `--eval-ai 2 30 7` (ordered province lookups), which buys
     toolchain-independent resolution. **New determinism baseline:**
     `17598045570029044813 over 10188 decisions` on `--eval-ai 2 30 7` with the
     shipped model (was `13447830341435898530 over 10336`).
4. **Extract `WorldState`.** Gameplay state moves out of `Game` into a plain,
   copyable struct: provinces' gameplay fields (not the raster), countries,
   armies, ships, relations, pending orders and RNG. `Game` keeps rendering,
   UI and the raster, and holds a `WorldState`.
   - This is the largest item. It can be done one field group at a time,
     behind accessors, with the save round trip test guarding each step.
   - The target size is a few MB, so a search can afford copies.
5. **A pure `step()`.** Turn resolution is split from its side effects:
   saving, loading frames, achievements and multiplayer sends.
   `step(WorldState&, const std::vector<Order>&)` must give byte-identical
   results to `processTurn` (`[DET]` hashes). The headless server build
   already proves resolution can run without drawing.
   - **Done, to the limit of this architecture.** `Game::resolveTurnCore`
     holds the whole of resolution and reads/writes only `m_world` (the orders
     it resolves are the pending-order queues item 4 moved into `WorldState`)
     plus the constant geometry a copy shares. It does no I/O: `processTurn`
     keeps the snapshot/delta/save, repaint, mail, chat, achievements, bench
     and multiplayer, and the loading frames are injected as a `progress`
     callback a headless caller leaves empty. It allocates nothing -- `m_ai` is
     a precondition the caller sets. Byte-identical to the old inline body
     (decision hash and `SaveRoundTripTest` unchanged at each step).
   - *Not yet, and deferred to the search engine (below):* a Game-FREE
     `step(WorldState&)`. Resolution still runs as Game methods that reach
     `m_world` through Game's reference aliases, so a search resolves a
     candidate by handing a scratch `Game` the copied `WorldState` and calling
     `resolveTurnCore`. Lifting it off `Game` entirely means de-Game-ifying
     every resolver, which is part of building the engine, not a precondition
     for it.
6. **Visualiser hooks.** `NeuralNet::forwardInto(Scratch&)` already keeps
   per-layer activations. Add an opt-in trace sink: when a visualiser (or a
   test) is attached, `takeTurn` records each decision's input features,
   per-layer activations, masked logits and chosen action next to the
   existing `Decision` log. When nothing is attached it costs nothing.
   - This is small and can land first. The visualiser needs nothing
     else from the AI.
   - **Done (groundwork).** `AITraceSink` (`src/ai/AITrace.h`) gets one
     `AIDecisionTrace` per module pick: features, trunk and policy-head
     activations, logits, mask, sampled distribution, chosen action, its
     source (policy, book, search, mod...) and the value estimate. It is
     attached with `AIPlayer::setTraceSink`, or with `OD_AI_TRACE=<path>`,
     which writes JSON Lines (`docs/ai/TRACE_FORMAT.md`). The record is
     rebuilt with `forwardInto` into its own scratch, so tracing cannot move
     a decision.
   - *Left:* the orders each action expanded into (a recording `OrderSink`
     can add them), and records for the stance, diplomacy, target and attack
     heads.

**Groundwork 1, 2 and 6 checked behaviour-neutral:** `OD_DECISION_HASH` on
`--eval-ai 2 30 7` with the shipped model gives `4920909173029835569 over 8512
decisions` before, after, and after with `OD_AI_TRACE` set. The eval's CSV row
is identical.

Items 1, 2 and 6 are independent and small. Items 4 and 5 were most of the
work; they are now done (item 3 with them), so the groundwork is complete and
the rework is no longer waiting on plumbing -- what remains is the engine
itself: a Game-free `step(WorldState&)`, move generation, an evaluator and the
shallow search, measured against Parrot Zero.

## The visualiser, 1.3.4b

Built on the trace sink (groundwork 6). Proposed views:

- **Network view.** Each net's layers drawn as columns. Neurons are coloured
  by activation for the selected decision, and edges by weight × activation
  (the strongest contributions only).
- **Feature attribution.** For the chosen action, which of the 143 inputs
  pushed it there: gradient × input, which the backprop code can already
  compute.
- **Decision timeline.** Per country and per turn: each module's masked
  distribution, what was picked, and the value estimate. This is the
  existing debug overlay, made browsable.
- **Map link.** Selecting a decision highlights the provinces its orders
  touched, using `m_turnOrderLog`.

It can be an in-game panel, since raylib is already there. It can also be an
HTML page that reads a trace file, which works for training runs on servers.
The trace file format should come first, so both are possible.

## Training, after the rework

- Generate self-play with search on, at a low budget. Train the policy on
  the search's visit distribution and the value net on outcomes, as
  AlphaZero does. The current PPO path stays until the new loop beats it.
- One world takes about 3 GB per process, which caps training parallelism.
  `WorldState` fixes this: many states can share one loaded map.
- Every candidate engine is measured with `--eval-ai` and `tools/ai_ab.py`
  against the current model, on fixed seeds. It ships only when it wins.

## Milestones

| Version | Content |
|---|---|
| groundwork (done) | items 1, 2 and 6: small, behaviour-neutral. Remaining direct writes listed under item 2 |
| 1.3.3b | groundwork items 1, 2 and 6 ship (no change to play) |
| 1.3.4b | the visualiser, on the trace sink; item 3 alone; `WorldState` extraction; pure `step()`; hand-written evaluator; shallow best-response search behind `AIPlayer`, A/B against Parrot Zero |
| after 1.3.4b | value net trained on search; MCTS with sampled opponents; retire executors that plans replace |
