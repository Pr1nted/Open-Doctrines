#pragma once
#include "Monuments.h"
#include "Fog.h"
#include "SaveManager.h"   // TurnDelta / MapEditDelta, used by members below
#include "util/OdEnv.h"
#include "Nationalisation.h"
#include "WorldProvenance.h"
#include "ModContent.h"
#include "ModRenderLayer.h"
#include "ModEffectLayer.h"
#include "ScriptCommands.h"
#include "CountryFields.h"
#include "Parties.h"
#include "GameStructs.h"
#include "MilitaryBudget.h"
#include "AirStructures.h"
#include "AirParts.h"
#include "AirMissions.h"
#include "ai/ExileBrain.h"   // ExileBrain::View, the exile turn handed to the AI
#include "Splash.h"
#include "MenuWeather.h"
#include "ReleaseRules.h"
#include "net/Announcements.h"
#include "achievements/Achievements.h"
#include "net/Lfg.h"
#include "net/ModDir.h"
#include "stream/ChatReader.h"
#include "stream/ChatVote.h"
#include "stream/DiscordRpc.h"
#include "stream/OverlayFeed.h"
#include "util/LoadLog.h"
#include "comms/Transmission.h"
#include "dialog/DialogBox.h"
#include "server/ServerRuntime.h"
#include "Gamepad.h"
#include "Touch.h"
#include "UiScale.h"
#include "UiTheme.h"   // the active interface skin; reads no raylib it shadows
// The interface in another language, and the two raylib calls that draw it.
// After UiScale.h and before anything that draws: both headers shadow raylib
// functions and the order they do it in is the order they are applied.
#include "i18n/Locale.h"
#include "i18n/Text.h"
#include "map/LandSeaMap.h"
#include "map/ProvinceMap.h"
#include "map/CountryMap.h"
#include "map/HistoryFile.h"
#include "sim/WorldState.h"
#include "renderer/MapRenderer.h"
#include "Feedback.h"
#include "Mail.h"
#include "llm/Advisor.h"
#include "Config.h"
#include "Audio.h"
#include "net/TurnSeal.h"
#include "net/TurnStore.h"
#include "net/HostBook.h"
#include "net/LobbyMap.h"
#include "net/NetProtocol.h"
#include "ScriptEngine.h"
#include "MapEditor.h"
#include "raymath.h"
#include <deque>
#include <set>
#include <map>
#include <memory>
#include <random>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <array>
#include <thread>
#include <atomic>
#include <mutex>
#include <condition_variable>

class AISystem;
class AIPlayer;
class AITraceRing;
struct OrderApplier;
struct NetMail;

namespace odmenu { class ThemeSet; class Runtime; struct Element; }
struct MenuEditorState;

class Game {
public:
    /**
     * Run as a dedicated server until told to stop. See Game_Server.cpp.
     *
     * Lives on Game, and not in src/server/, for the same reason
     * runHeadlessSimulation does: hosting is Game's own code path
     * (mpOpenHost, mpHostTurnUpdate, mpResolveTurn), and a server that
     * reimplemented it would be a second set of rules to keep in step with the
     * first. This drives the existing one with nobody at the keyboard.
     *
     * Returns the process exit code: 0 for a clean stop.
     */
    int runDedicatedServer(struct ServerConfig& config, class ServerConsole& console,
                           const std::string& configPath);

    /**
     * The same server, one step at a time, for a front end that draws.
     *
     * runDedicatedServer is begin + tick-until-stopped + end. A UI calls these
     * itself so it can draw a frame between ticks -- which a function owning
     * its own blocking loop cannot allow. serverBegin returns a process exit
     * code; 0 means it is running (or that --check finished, which leaves no
     * runtime behind, so serverTick would return false immediately).
     */
    int  serverBegin(struct ServerConfig& config, class ServerConsole& console,
                     const std::string& configPath);
    bool serverTick();
    void serverEnd();
    /** True while a session is up, so a front end knows there is something to draw. */
    bool serverRunning() const { return m_srv != nullptr; }

private:
    bool     srvInLobby() const;
    /** Refresh the account token every few hours, on a worker. */
    void     srvKeepSignedIn();
    /**
     * Run the configured checkpoint command (see ServerConfig::checkpointCommand).
     * `force` runs it now; otherwise only if something changed and a minute
     * has passed. `wait` blocks until it finishes, for shutdown.
     */
    void     srvCheckpoint(bool force, bool wait = false);
    bool     srvInGame() const;
    uint32_t srvPlayersHoldingCountries() const;
    uint32_t srvConnectedPlayers() const;
public:

    /**
     * Self-play training or measurement with no window. See Game_Server.cpp.
     *
     * The same runAITraining/runAIEvaluation the game binary calls -- but
     * reachable from the SERVER binary, which links no renderer, so a week of
     * self-play can run on a headless box. Until this existed every AI mode
     * went through init(), and init() is where InitWindow() lives.
     */
    struct HeadlessAIOptions {
        std::string dataDir;
        bool train = true;
        int  maps = 0, turns = 0, countries = 0, difficulty = 2;
        unsigned seed = 0;
        int  workerId = -1, workerCount = 0;
        bool vsRandom = false, scenarios = false;
        std::string vsModel;
    };
    int runHeadlessAI(const HeadlessAIOptions& options);
    /** --simulate in the server binary: runHeadlessSimulation with the
     *  server's window-less setup instead of init(). See Game_Server.cpp. */
    /** Linux on Scratch only (src/Game_ScratchScreen.cpp): the political
     *  map, date and turn onto /dev/fb0, and the stage back to the terminal. */
    void scratchScreenDraw();
    void scratchScreenRelease();
    int runServerSimulation(const std::string& dataDir, const std::string& mapPath,
                            int turns, const std::string& worldName);
    static constexpr int SPC_CID = 65533;
    static constexpr int UNC_CID = 65534;
    static constexpr int BLC_CID = 65535;

    // Hard ceiling on a single province's population. Per-turn growth is
    // multiplicative, so over the thousands of turns an AI training run plays
    // it compounds without bound — logs showed provinces at ~3e17, a few
    // orders of magnitude from overflowing long long and swamping every
    // pop-derived economy/AI signal. 10 billion is well above any plausible
    // in-game province and far below the point where the arithmetic degrades.
    static constexpr long long MAX_PROVINCE_POP = 10000000000LL;

    // Baseline population growth, in percent per turn, before research. The
    // world grew at 0.5%/turn for a long time as an undocumented side effect of
    // the default deportation policy, which reached only provinces that had a
    // minority and scaled with how many of them there were. This replaces it
    // with a rule that applies to every province once a turn, and it is set
    // lower because it now covers every province rather than a handful per
    // country. 0.25%/turn is ~2.7x over a 400-turn game before research.
    // This is the tuning knob for how fast the world (and, through
    // maxRecruit = pop/5, every army) grows.
    static constexpr float BASE_POP_GROWTH_PCT = 0.25f;
    /**
     * People per unit of cos(latitude)-weighted province area, as a ceiling.
     *
     * The world's population ran away -- 2.1 billion at load to 110 billion by
     * turn 120 -- because growth compounded against a taper aimed at a flat
     * MAX_PROVINCE_POP that nothing could ever approach. See
     * provinceCarryingCapacity(). Sized so the 1939 map tends toward roughly
     * four times its starting population: 6.1 million area units at 1,400 is a
     * ceiling near 8.5 billion.
     */
    static constexpr float POP_PER_AREA = 1400.0f;
    /** What the ground under a province will hold. See POP_PER_AREA. */
    long long provinceCarryingCapacity(int pid) const;
    /** Share-weighted ethnic-policy population effect for one province, %/turn. */
    float ethnicGrowthPctFor(int countryId, int provinceId) const;

    friend class ScriptEngine;
    friend class AISystem;
    friend class AirBrain;
    // sim::apply (src/sim/OrderApply.cpp): the one door an Order goes through
    // into the m_pending* queues. See src/sim/Order.h.
    friend struct OrderApplier;
    /**
     * The order-validation test, which drives mpApplyOrders directly.
     *
     * A friend rather than a public hook: that function is the boundary
     * between this world and bytes a stranger chose, and the one thing worth
     * testing about it is what it does with bytes no honest client would ever
     * send. Reaching it through the lobby would mean standing up a socket and
     * a session to test a pure function of its input.
     */
    friend struct OrderValidationTest;
    /// tests/troop_rules_test.cpp: sets up each troop kind's rule on a real map.
    friend struct TroopRulesTest;

    /**
     * The doctrine-rules test. A friend only so it can stand a world up: the
     * rules it checks are public, but loading a map without a window is not.
     */
    friend struct PolicyRules;
    /** The fog-of-war multiplayer test, for the same reason (tests/fog_net_test.cpp). */
    friend struct FogNetWorld;
    /** The mod-API fuzzer (tests/mod_api_fuzz_test.cpp): drives the public mod*
     *  surface with hostile input and reads private state to check invariants. */
    friend struct ModApiFuzz;

    Game();
    ~Game();

    bool init(int screenW, int screenH, const char* title);
    void run();
    void shutdown();

    // Public wrapper for loading a save file from command line
    void loadSaveAndStart(const std::string& savePath);

    /**
     * Straight into the tutorial, as the menu's "?" button does it.
     *
     * Public because the command line is the other way in: --tutorial. The
     * button is otherwise the only caller, which makes the one thing worth
     * checking -- that a tutorial world leaves no save behind -- reachable
     * only by hand.
     */
    void startTutorial();

    /**
     * Offer a piece of the interface as something the tutorial may point at.
     *
     * Called by whatever draws the element, every frame, with the rectangle
     * it just used. The register is cleared each frame for the same reason it
     * is filled there: the only code that knows where a button ended up is
     * the code that put it there, and a cached rectangle is a rectangle that
     * is wrong the first time the window is resized.
     *
     * Names are what scripts write, so they are part of the data format:
     * "tab.economy", "button.end_turn". Renaming one silently breaks a
     * script, so unresolved names are reported rather than ignored -- see
     * drawTutorialPointer.
     */
    void offerUiTarget(const std::string& name, Rectangle r);
    /// A main-menu row, offered as "menu.<index>" and "menu.<name>".
    void offerMenuItemTarget(int item, Rectangle r);

    /**
     * Cap this run at `budget` (0..1) of the machine, without persisting it.
     *
     * Backs `--resource-limit`. The same value the F10 panel and the settings
     * slider drive, applied for the length of the process only — a limit typed
     * on a command line describes this invocation, not the player's preference,
     * and writing it into config.json would cap the next ordinary game too.
     */
    void setSessionResourceLimit(float budget);


    // Headless AI self-play training (`--train-ai`): generate a procedural
    // map, play N turns with every country AI-driven, then rotate to a fresh
    // map so the model never overfits one geography. Model persists to
    // data/ai/model.bin between maps and runs.
    void runAITraining(int numMaps, int turnsPerMap, int numCountries, unsigned int baseSeed);

    /**
     * Run this process as one worker of a parallel training pool.
     *
     * `id` of 0..count-1 selects this worker's own model file
     * (data/ai/model.w<id>.bin) and the peers it periodically averages toward.
     * Without this a second --train-ai process would train against the same
     * data/ai/model.bin as the first and the two would overwrite each other
     * every minute, which is worse than not running the second one at all.
     */
    void setAIWorker(int id, int count);

    // Headless AI MEASUREMENT (`--eval-ai`). Plays the trained model over a
    // fixed set of seeded maps without learning from them, and reports what it
    // actually did: how often maps resolve, how concentrated the world ends up,
    // how much war and diplomacy per country-turn, how many amphibious
    // operations reach a shore, how many calls to arms are answered.
    //
    // Training's reward sparklines cannot answer "did it get better", because
    // the reward function itself keeps changing and a rising line may only mean
    // the yardstick moved. This is the yardstick that does not move: the model
    // is loaded read-only, sampling comes from the difficulty setting rather
    // than the training exploration schedule, and the seeds are constants — so
    // two runs against two model files are directly comparable.
    // `vsRandom` splits every map's countries into two matched cohorts: half
    // driven by the model, half picking uniformly at random from the same
    // validity masks with the same reflexes and the same restraint constants.
    // The report then answers the only question with an absolute answer — does
    // the trained policy beat a coin flip, and by how much.
    // `opponentModel` names a model file to give that control cohort instead of
    // dice. Random is a FLOOR: it never improves, so once a model clears it the
    // ratio keeps climbing without saying anything about how well the AI plays.
    // A named opponent is a rung — beat this file, then pin a better one — and
    // it is how a target like "as good as an intermediate player" becomes
    // something a run can pass or fail rather than a matter of opinion.
    // False when the run produced no measurement at all — today that means an
    // `opponentModel` that would not load. The caller must exit non-zero on it:
    // the summary is skipped, so a silent success would be a missing report
    // that looks exactly like a quiet one.
    /**
     * Would `observerCid` be able to see that this stated reason is false?
     *
     * The believability rule, and the whole of it. A lie is safe exactly when
     * the other side cannot check it against what it already knows, and this
     * game already decides what is knowable: wars and borders are on the map,
     * war weariness and intent are not. So the filter is not a table of
     * plausible excuses somebody has to maintain -- it is a question asked of
     * the same state the observer can see anyway.
     *
     * Nothing is forbidden by this. Both the AI and the player may state a
     * reason this returns true for; it simply costs them, because the other
     * side can see it is not so. What it exists for is to let the AI CHOOSE
     * well -- an opponent whose lies fall apart the moment you look at the map
     * is not a liar, it is a bug.
     */
    bool refusalIsContradicted(int observerCid, int subjectCid, int reason) const;
    /**
     * The player, having refused `toIso`, tells them why — or does not.
     *
     * The other half of the same channel the AI uses, and the reason this is a
     * mechanic rather than the AI narrating at the player: every statement in
     * the game travels this way, in both directions, and neither side can say
     * anything the other could not. What the recipient does with it is up to
     * them; today it is recorded, and it is where credibility will attach.
     */
    void tellRefusal(const std::string& toIso, int statedReason);
    /// The same, said by any country -- a remote player's refusal is heard
    /// on the host, where nobody is m_playerCountryId.
    void tellRefusal(int fromCid, const std::string& toIso, int statedReason);
    /**
     * Would `observerCid` be able to see that this stated war goal is false?
     *
     * The same question refusalIsContradicted asks, over the same public state:
     * claims, borders and the size of the map are all things anyone can look
     * at. A country announcing it is recovering land it holds no claim to has
     * said something the whole world can check.
     *
     * WAR_GOAL_CONQUEST is never contradicted, and that is the interesting
     * asymmetry: the honest goal is the one nobody can argue with. A country
     * that wants a pretext has to find one that happens to be true.
     */
    bool warGoalIsContradicted(int observerCid, int attackerCid,
                               int defenderCid, int goal) const;
    /** What `attackerIso` announced when it declared on `defenderIso`. */
    int statedWarGoal(const std::string& attackerIso,
                      const std::string& defenderIso) const;

    // ─── Credibility ────────────────────────────────────────────────────
    //
    // What `hearerIso` thinks `speakerIso`'s word is worth, from 0 to 1.
    //
    // PER PAIR, not one public reputation, and the asymmetry is the reason: the
    // evidence that breaks a claim is public, but the CLAIM is not. Only the
    // country a thing was said to knows it was said, so only that country can
    // put the two halves together. It also makes lying a decision with a shape
    // -- you can mislead an enemy and stay straight with an ally, and the cost
    // lands where you told the story.
    //
    // SOFT, never a gate. It leans on a diplomacy answer through the same logit
    // bias the NAP willingness and the call reluctance already use; no request
    // is ever refused because of it, and nothing is hidden or disabled. A
    // country nobody believes can still ask, and can still be told yes.
    float credibility(const std::string& speakerIso,
                      const std::string& hearerIso) const;
    /** Knock `speakerIso`'s word down with `hearerIso`. Clamped at zero. */
    void  loseCredibility(const std::string& speakerIso,
                          const std::string& hearerIso, float amount);
    /** Remember a claim conduct may yet disprove. See SpokenClaim. */
    void  recordSpokenClaim(const std::string& speakerIso,
                            const std::string& hearerIso, int kind,
                            const std::string& aboutIso = std::string());
    /**
     * Called when `speakerIso` declares war: anyone it recently told it was too
     * exhausted to fight has just watched it start one.
     */
    void  claimsBrokenByDeclaration(const std::string& speakerIso);
    /**
     * Called when a province changes hands: a war announced as recovering what
     * is ours, taking ground we never claimed, is the pretext coming apart.
     */
    void  claimsBrokenByConquest(int winnerCid, int loserCid, int provinceId);
    /** Age out claims nobody can reasonably be held to any longer, and forgive. */
    void  ageCredibility();
    /**
     * One statement, judged once, wherever it came from.
     *
     * Both sides route through here so neither gets a rule of its own: a claim
     * the hearer can already disprove costs immediately, and one only conduct
     * can disprove is written down and watched. The player's word is worth
     * exactly what an AI's is, and is spent the same way.
     */
    void  noteRefusalStatement(const std::string& speakerIso,
                               const std::string& hearerIso, int statedReason);
    void  noteWarGoalStatement(const std::string& attackerIso,
                               const std::string& defenderIso, int statedGoal);

    // `scenarios` measures on the maps data/STDmaps ships — the worlds a player
    // opens — instead of generated archetypes. Opt-in and never mixed with
    // generated maps in one run: a mean over both describes neither, and every
    // previously stored result was taken on generated worlds.
    bool runAIEvaluation(int numMaps, int turnsPerMap, unsigned int baseSeed,
                         int difficulty, bool vsRandom,
                         const std::string& opponentModel = std::string(),
                         bool scenarios = false);

    /**
     * The seat to play for an absolute benchmark run, as "map:ISO" -- e.g.
     * "1939:USA". See m_benchSeatIso.
     */
    /**
     * Start a PERSON on a benchmark seat: same map, same country and the same
     * frozen scripted opposition the model faces. See startBenchSeat.
     */
    void startBenchSeat(const std::string& spec, int untilTurn);

    /**
     * Play a benchmark seat BY HAND, one turn per call. See the definition.
     *
     * Stateless on purpose: it loads the save, applies the choices, resolves a
     * turn and exits, so a caller with no session of its own can play a whole
     * seat by invoking it repeatedly. `doList` is "e:1,w:2" -- module letter,
     * action index, from the menu the previous call printed.
     */
    bool runBenchAgent(const std::string& seatSpec, const std::string& pipePath,
                       unsigned int seed, int untilTurn);

    // ── ONE SEAT, PLAYED FROM OUTSIDE, A TURN AT A TIME ──
    //
    // The rules an outside player plays a seat under -- the legal menus, the
    // model's per-module budget, a module ending when it picks 0 -- live in
    // these, once. runBenchAgent speaks them over a FIFO; the browser build
    // (src/web/AgentWeb.cpp) calls them directly. See Game_Agent.cpp.
    struct AgentPosition;
    struct AgentMove { std::string token, outcome, detail; };
    struct AgentColor { int cid; unsigned char r, g, b; std::string iso; };
    /** Point the game at a data folder the caller already has (the browser build's /data/). */
    bool agentUseDataDir(const std::string& dir);
    /** Load the seat ("map:ISO[:world]", map by name or by .odmap path) and seed it. */
    bool agentBegin(const std::string& seatSpec, unsigned int seed, int untilTurn);
    AgentPosition agentPosition();
    /** The position as the FIFO protocol prints it, ending "[AGENT] waiting". */
    std::string agentPositionText();
    /** The same position as JSON; `withMap` adds province owners and colours. */
    std::string agentPositionJson(bool withMap);
    std::string agentOwners(std::vector<AgentColor>& colors);
    /** Apply one turn's "e:1,w:2" choices under the budget rules. */
    std::vector<AgentMove> agentPlay(const std::string& tokens);
    /** Resolve the turn. False once the seat has played its last turn. */
    bool agentEndTurn();
    bool agentOver() const { return m_turnNumber >= m_agentUntilTurn; }
    unsigned int agentMapSeed() const { return m_agentMapSeed; }
    float agentBenchShare() const { return m_benchScoreShare; }
    /** Constructs trade offers a neighbour could make to one AI country and
     *  asks decideDiplomacy directly: a gift, a robbery, a fair sale, a small
     *  loss. Verifies the trade RULES (journal 35f), which no eval exercises
     *  because nobody in an eval ever proposes a trade. Prints [PROBE] lines
     *  and PROBE_OK / PROBE_FAIL. */
    bool runTradeProbe(const std::string& seatSpec, unsigned int seed);
    /** Scope a benchmark rush to the seat's neighbours. See m_benchRushNeighbours. */
    void setBenchRushNeighbours(int howMany) { m_benchRushNeighbours = howMany; }
    void setBenchSeat(const std::string& spec) {
        const size_t colon = spec.find(':');
        if (colon == std::string::npos) { m_benchSeatIso = spec; return; }
        m_benchSeatMap = spec.substr(0, colon);
        m_benchSeatIso = spec.substr(colon + 1);
    }

    // Unattended self-play on a REAL scenario (`--simulate`). Loads a shipped
    // .odmap through the ordinary menu pipeline, creates the .odsv the menu
    // would have created, plays `turns` turns with every country AI-driven,
    // and leaves the save behind with its full turn history intact.
    //
    // Two callers wanted the same thing for different reasons and this is the
    // overlap: --export-timelapse needs a save that HAS a history (a fresh
    // world has one turn and nothing to animate), and the per-platform smoke
    // test needs one command that proves a build can load a map, resolve turns
    // and write a save without a human driving it. Training cannot serve
    // either -- it generates its own maps and deliberately never writes a save.
    /// Measure a batch of strings per language; see --measure-text.
    bool measureTextJobs(const std::string& inPath, const std::string& outPath);

    bool runHeadlessSimulation(const std::string& mapPath, int turns,
                               const std::string& worldName);

    // Scripted screenshot tour (`--screenshots <dir> [save.odsv]`). Walks the
    // game through a fixed list of screens and writes a PNG of each.
    //
    // The alternative was a human with a screenshot key, and that is exactly
    // what makes documentation rot: the shots are taken once, the UI moves, and
    // nobody re-takes twelve pictures by hand. This can be re-run after any
    // change, which is the only reason the README's images can be trusted to
    // still be the game.
    void beginScreenshotTour(const std::string& outDir, const std::string& savePath);
    void beginOjhFps(double seconds, const std::string& savePath, int turns);

    /**
     * "opendoctrines://join/<code>" from a stream link.
     *
     * Public because a cold start receives it as argv, before anything
     * else has happened. Returns false for anything that is not exactly
     * that shape -- a scheme handler is input from outside the game.
     */
    bool handleJoinUrl(const std::string& url);

    // Hand-run diagnostic (`--llm-letter`): sends a real letter through the
    // interface's own send path and reports whether it reached the four hooks
    // the AI reads. See src/Game_LlmLetter.cpp for why it is a mode.
    void beginLlmLetterWalk(const std::string& savePath,
                            const std::string& correspondent);
    bool tickLlmLetterWalk();
    void reportLlmState(int cid, const char* when);
    int  llmInFlight() const;
    /// True while any advisor is still writing. For the turn barrier.
    bool llmSettling() const;
    /// Wait (bounded) for outstanding advisor requests. See Game_Llm.cpp.
    void waitForAdvisors(double seconds,
                         const std::function<void(float)>& onWait = {});
    bool llmLetterPassed() const { return m_llmLetterPass; }

    // ─── Lobby chat ───────────────────────────────────────────────────────
    //
    // The transport for this has existed since the protocol was written and
    // nothing ever read the events: a Chat frame arrived, was decoded into a
    // NetSessionEvent, and fell out of the switch. See drawMpChat.
    struct ChatLine {
        std::string who;      ///< resolved when it arrives; the roster changes
        std::string text;
        bool        system = false;   ///< from the server, not from a player
    };
    void pushChatLine(const std::string& who, const std::string& text,
                      bool system = false);
    void drawMpChat(int x, int y, int w, int h, Vector2 mouse, bool click);
    void updateMpChat();
    std::string chatNameOf(uint16_t peerId) const;

    std::vector<ChatLine> m_chatLog;
    std::string m_chatDraft;
    bool        m_chatFocus = false;
    int         m_chatScroll = 0;
    /// Per-player, local, persisted: someone who does not want a chat window.
    bool        m_chatShown = true;
    void setLlmLetterShot(const std::string& p) { m_llmLetterShot = p; }

    bool        m_llmLetter = false;
    int         m_llmLetterPhase = 0;
    int         m_llmLetterFrame = 0;
    int         m_llmLetterTarget = 0;
    bool        m_llmLetterPass = false;
    double      m_llmLetterStart = 0.0;
    int         m_llmLetterSaidAt = -1;
    int         m_llmLetterCountdown = 120;
    std::string m_llmLetterSave;
    std::string m_llmLetterWho;
    std::string m_llmLetterShot;

    /**
     * --tutorial-walk: play every route of the tutorial, page by page, and
     * report every page that points at nothing, waits on a condition that
     * never comes true, or offers a choice that opens a script which is not
     * there. See Game_TutorialWalk.cpp. Needs a window: the pointer check asks
     * whether the game DREW the thing, which only a real frame can answer.
     */
    void beginTutorialWalk();
    /// How many problems the walk found. Non-zero fails the run.
    int tutorialWalkProblems() const { return (int)m_walkProblems.size(); }

private:
    // Advances the tour by one frame. Returns false when there is nothing left
    // to shoot, which is the signal for run() to exit.
    bool tickScreenshotTour();
    bool tickOjhFps();
    void applyLanguageForShot(const char* code);
    /// Advances the walk by one frame. False when every route has been walked.
    bool tickTutorialWalk();
    /// Drives the game into the state a page's `until=` is waiting for.
    void walkSatisfy(const std::string& cond);
    void walkTakeProvince(int pid);
    void walkSelect(int pid);
    int  walkProvinceOf(const std::string& iso) const;
    std::string walkDiploTarget() const;
    bool walkAtWarWith(const std::string& iso) const;
    void walkProblem(const std::string& what);
    /// Acts on a choice the moment it is made. See Game_Comms.cpp.
    bool consumePickedChoice();
    void walkPointerVerdict();
    void walkCheckPage(const dlg::Page& page);
    void walkCheckReachable(const dlg::Page& page);
    /// Every option on every menu, taken for real. False when it is finished.
    bool tickBranchDrill();
    /// The last-resort exit, exercised end to end. False when it is finished.
    bool tickEscapeDrill();
    void walkDismissPopup();
    bool walkScriptExists(const std::string& name) const;
    enum ScreenState {
        SCREEN_SPLASH,         // startup "Pr1nted presents" fade, shown before the main menu
        SCREEN_MENU,
        SCREEN_SINGLEPLAYER,   // submenu: New World / Load World
        SCREEN_CAMPAIGNS,      // challenging scenarios (empty for now)
        SCREEN_FILE_BROWSER,
        SCREEN_MAP_SELECT,
        SCREEN_COUNTRY_SELECT, // pick a country to play (after loading)
        SCREEN_PLAYING,
        SCREEN_LOADING,
        SCREEN_CREDITS,
        SCREEN_COMMUNITY,
        SCREEN_MAP_EDITOR,
        SCREEN_MODS,
        SCREEN_ACCOUNT,
        SCREEN_MULTIPLAYER,
        SCREEN_ACHIEVEMENTS,   // the collection; see Game_Achievements.cpp
        SCREEN_DOCS            // Pledges & Information; see Game_Docs.cpp
    };
    ScreenState m_currentScreen = SCREEN_MENU;
    /// The screen the left button was last PRESSED on. A release handler must
    /// check this before acting: a press that changed the screen would
    /// otherwise deliver its release to the new one. See Game::run().
    ScreenState m_pressScreen = SCREEN_MENU;

    /// A left-button RELEASE whose press happened on the screen now showing.
    ///
    /// The one guard every menu-family button activation goes through, so a
    /// press that changed the screen -- a back button on one screen that
    /// transitions on press, the release then landing on whatever the next
    /// screen draws under the cursor -- cannot activate anything on the screen
    /// it arrived at. This is a NO-OP for an ordinary in-screen click (press
    /// and release are the same screen), so it only ever suppresses the
    /// cross-screen click-through, never a real click. Leaving the mod menu
    /// started the tutorial, and opening the multiplayer country picker shut it
    /// again, both for want of this. See m_pressScreen and Game::run().
    bool clickReleasedHere() const {
        return IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && m_pressScreen == m_currentScreen;
    }

    // ── Achievements (Game_Achievements.cpp; the rules are src/achievements/) ──
    //
    // achNote() counts something the player DID, at the place it happens.
    // achTurnSnapshot() measures state once a turn and diffs it with the last
    // turn's, which catches every writer of that state at once. Both are no-ops
    // unless achievementsLive(): a person is playing, not a bench or a tour.
    bool achievementsLive() const;
    void achInit();
    void achNote(const char* stat, double n = 1);
    void achNoteSet(const char* stat, const std::string& member);
    void achNoteWarDeclared(const std::string& targetIso);
    void achNoteArtillery(const std::string& ammo, int targetPid);
    void achPlayerChose(int countryId);
    void achWorldStarted(bool fromTurnZero);
    void achTurnSnapshot(bool multiplayerTurn);
    void achFrame();
    void achDrawIcon(int tile, bool unlocked, int x, int y, int size);
    void drawAchievementToast();
    void openAchievements(ScreenState back);
    void updateAchievements();
    void drawAchievements();
    struct AchSnapshot {
        bool valid = false;
        std::unordered_set<int> provinces;
        std::unordered_set<int> alive;
        std::set<std::string> wars, allies, naps, guarantees;
    };
    AchSnapshot m_achSnap;
    std::set<std::string> m_achDeclaredOn;   // wars the player started this turn
    int  m_achWarStreak = 0;
    bool m_achWorldFromZero = false;
    bool m_achEverAtWar = false;
    bool m_achDirty = false;
    bool m_achSessionNoted = false;
    float m_achPlaySeconds = 0;       // play time not yet added to the tracker   // the once-per-run notes, made on the first live frame
    bool m_achToastActive = false;
    float m_achToastT = 0;
    odach::Toast m_achToast;
    Texture2D m_achAtlas{};
    bool m_achAtlasLoaded = false;
    ScreenState m_achBack = SCREEN_MENU;
    float m_achScroll = 0, m_achScrollMax = 0;
    int m_achFilter = 0;
    std::vector<Rectangle> m_achChipRects;

    // Startup splash ("Pr1nted presents" fade before the main menu)
    void updateSplashScreen(float dt);
    void drawSplashScreen();
    // The splash's pieces (Game_Splash.cpp), placed by a theme's "splash" screen.
    void drawSplashPresents(Rectangle r, float t, float total);   // native:splash_presents
    void drawSplashOD(Rectangle r, float t, float total);         // native:splash_od
    /** How long the splash plays: the theme's splash "duration", else 3 s. */
    float splashTotal() const;
    float m_splashTimer = 0.0f;
    // Main-menu intro: 0 -> 1 slides/fades the UI in after the splash so the
    // menu eases in instead of popping. 1 = finished (normal drawing).
    // Input is suppressed while it plays, so the drawn positions and the
    // click rects in updateMainMenu() can never disagree mid-slide.
    float m_menuIntro = 1.0f;

    // Loading screen
    void drawLoadingScreen();
    /** The theme's "turn" or "loading" screen, without ending the frame. */
    void drawLoadingContents();
    // Its parts (Game_MenuTheme.cpp).
    void drawLoadingThrobber(Rectangle r, Color c) const;                  // native:loading_throbber
    void drawLoadingBar(Rectangle r, Color track, Color fill) const;       // native:loading_bar
    /** native:loading_world -- the map as it stood when the turn began, or the
     *  map of the world being opened, covering the rectangle. */
    void drawLoadingWorld(Rectangle r);
    float loadingShown() const { return m_menuEditorOpen ? 0.62f : m_loadingProgress; }
    Texture2D m_loadingWorldTex{};
    /** The world's date in the player's calendar and language, or "". */
    std::string shownMapDate() const;
    bool m_shotLoading = false;   // the screenshot tour wants the loading screen over this frame
    std::string m_loadingWorldTexOf;
    void setLoadingProgress(float progress, const std::string& status);
    void showLoadingScreen();
    void hideLoadingScreen();
    bool m_showLoadingScreen = false;
    float m_loadingProgress = 0.0f;
    std::string m_loadingStatus;
    std::vector<std::string> m_loadingTips;
    int m_currentTipIndex = 0;
    float m_tipTimer = 0;
    
    // Async loading state machine (runs one step per frame in the game loop)
    enum LoadingPhase {
        LOAD_NONE = 0,
        LOAD_ODM_SAVE,       // extract .odmap from .odsv into temp file
        LOAD_ODM,            // loadFromODM or loadFromFiles
        LOAD_GAME_DATA_RESOURCES,  // loadGameData step 1: resources.json + fortification
        LOAD_GAME_DATA_OTHER,      // loadGameData step 2: relations + claims + ports + armies + ships
        LOAD_INIT_RENDERER,  // new MapRenderer, computeBorderTexture, setPoliticalTexture
        LOAD_BUILD_POP,      // buildPopulationLookups
        LOAD_GEN_RESOURCE_TEXTURES,  // generate resource buffers
        LOAD_GEN_ICONS,      // generateIcons
        LOAD_BUILD_PROV_DATA, // buildProvinceData + country centers
        LOAD_COMPUTE_LABELS, // computeCountryLabels + setCountryLabels + rebuildFlags
        LOAD_CREATE_SAVE,
        LOAD_SAVE_FINALIZE,
        LOAD_FINALIZE,
        LOAD_DONE
    };
    LoadingPhase m_loadingPhase = LOAD_NONE;
    std::string m_loadingOdmPath;
    std::string m_loadingSavePath;
    std::string m_loadingTempOdm;
    int m_loadingResIdx = 0;
    bool m_loadingShouldCreateSave = false;
    bool m_loadingFailed = false;
    /**
     * The save's state.json could not be read.
     *
     * Kept apart from m_loadingFailed because it is set deep inside
     * loadStateJson, which has no business deciding whether the whole load is
     * over. LOAD_SAVE_FINALIZE reads it and makes that call.
     */
    bool m_stateJsonBad = false;
    /**
     * Why the last load failed, in words a player can act on.
     *
     * A failed load sends the player back to the main menu and, until this
     * existed, said nothing at all: they picked a scenario, the loading screen
     * flickered, and they were back where they started. That is reported as
     * "scenarios do not load", and it is indistinguishable from a broken
     * scenario list, a corrupt download or a missing data folder -- which need
     * completely different fixes. The reasons were written to LoadLog(), which
     * on a Windows GUI build goes nowhere at all.
     *
     * Cleared when a load starts, drawn on the menu while it is set.
     */
    std::string m_loadError;
    double m_lastLoadingWork = 0.0;  // for work throttling
    std::string m_loadingWorldName;
    void startLoading(const std::string& odmPath);
    void startLoadingSave(const std::string& savePath);
    void updateLoading();

    bool loadFromODM(const std::string& odmPath);
    bool loadFromFiles();
    void loadGameData();           // Load all non-map game data (resources, ships, etc.)
    bool loadGameDataStep1();      // Load only resources.json (resources + industry + fortification)
    bool loadGameDataStep2();      // Load remaining data (relations, claims, ports, armies, ships)
    void unloadGameData();         // Free all loaded game data
    bool loadMapPack(const std::string& odmPath);  // Load .odmap and init renderer
    bool loadSaveFile(const std::string& savePath); // Load .odsv, extract .odmap, replay
    bool replaySaveTurns(const std::string& savePath); // Replay turn deltas from a save
    // One turn's changes, from a save or from a host. See the definition.
    //
    // `playerScalars` is whether the delta's research trailer -- the budget
    // sliders and research groups of whoever RESOLVED the turn -- is copied
    // into this machine's own player globals. True for a save, where that was
    // this player. False for a multiplayer client, where it was the host: a
    // dedicated server's are its defaults, a client-host's are its own
    // country's, and neither is the client's.
    void applyTurnDelta(const struct TurnDelta& delta, bool playerScalars = true);
    void rebuildOwnershipPixels();
    void startNewGame(const std::string& mapName);
    void startNewGameWithName(const std::string& mapName, const std::string& worldName);

    // Enter gameplay as a country: unlocks the techs its built level implies,
    // stamps the save, hands the map back to the player and sets SCREEN_PLAYING.
    // Shared by the country-select popup and Quick Start.
    void commitPlayerCountry(int countryId);

    // Quick Start: main menu straight to a turn, no scenario or country asked
    // for. See the block comment in Game_Menus.cpp.
    void startQuickStart();
    // Which country Quick Start hands over. Valid only once a map is loaded --
    // it reads m_playableCountryIds. Returns 0 if there is nothing playable.
    int pickQuickStartCountry() const;
    // Set by startQuickStart, read and cleared by LOAD_FINALIZE.
    bool m_quickStartPending = false;

    void startLoadedGame(const std::string& saveName);
    void scanDirectory(const std::string& dir, const std::string& ext, std::vector<std::string>& out);

    void update(float dt);
    void draw();
    void drawInner();   // inner rendering body (no Begin/EndDrawing); used by draw() and popup overlay path
    void handlePauseMenu();
    void reloadBorders();
    void generateIcons();
    void drawBottomPanel();
    void computeCountryLabels();
    void flyToProvince(int provinceId);
    void buildCountryProvinceList(int countryId);
    void cycleProvince(int direction);
    void drawPauseMenu();
    void drawMenuList(const std::vector<std::string>& items, int selectedIndex);
    void drawCountryPanel();
    void drawSidebarButtons();
    // Touch-only: the pause menu has no other entrance without an Escape key.
    void drawTouchMenuButton();
    void drawEconomy();
    void updateEconomy();
    void drawEconomyGlobal(int centerX, int startY);
    void drawEconomyLocal(int centerX, int startY);
    void drawEconomySectors(int centerX, int startY, int maxW = 980);
    // ── In-game screens as solid sheets (Game_Sheet.cpp) ──
    struct GameSheet { Rectangle content{}; int tab = -1; bool closed = false; };
    bool sheetsOn() const;
    const char* toggleOutboundSetting(const char* label);
    // A government's new flag, designed by the shared generator (flag/FlagGen.h)
    // as rebel flags are. Game_Policies.cpp.
    void designIdentityFlags(Country& c, int quadrant, int intensity);  // both settings screens; Game_Menus.cpp
    bool sheetOpen() const {
        return (m_inEconomy || m_inPolitics || m_inResearch || m_inArmyPanel || m_inClaims ||
                m_inMonuments || m_inCeasefireScreen || m_inCountryProfile) && sheetsOn();
    }
    /** The sheet's ground, header, tabs and close button; what was clicked. */
    GameSheet drawGameSheet(const char* title, const std::vector<const char*>& tabs, int active);
    bool sidebarClickedPastSheet();
    void closeEconomy();
    void drawEconomySheet();
    void sheetScroll(Rectangle list, float contentH, int& scroll, float step = 72);
    bool sheetButton(Rectangle r, const char* label, bool enabled = true, bool on = false, int fs = 17,
                     const Rectangle* within = nullptr);   // the scrolled list it is in
    int  m_sheetScroll[4] = {};          ///< the lists of whichever sheet is open
    /** A map in a sheet: where it looks. Zoom 1 is the width of the world. */
    struct SheetMap {
        float x = 0, y = 0, zoom = 1;    ///< the map pixel at the top left
        int   fitKey = -1;               ///< what it was last fitted to
        bool  panning = false;
        Vector2 from{}, press{-1, -1};
    };
    struct SheetMapHit { const Province* under = nullptr; bool over = false, clicked = false; float scale = 0; };
    /** Fits it to `fit` when `key` changes (filling `fill` of it), pans, zooms,
     *  and says what is under the pointer. `leftPans`: a left drag pans too,
     *  and a left click that did not move is `clicked`. */
    SheetMapHit sheetMapInput(Rectangle map, SheetMap& v, int key, const std::vector<int>& fit, float fill, bool leftPans);
    void sheetMapDraw(Rectangle map, const SheetMap& v, float dim);   ///< how far the rest steps back
    void sheetMapGoTo(Rectangle map, SheetMap& v, int pid);
    /** What the overlay over a sheet's map shows on one province. */
    struct ProvincePaint {
        Color fill{}, stripe{};
        int   band = 0;                  ///< the stripes' width in overlay pixels; 0 for none
        bool operator==(const ProvincePaint& o) const {
            auto k = [](Color c) { return c.r << 24 | c.g << 16 | c.b << 8 | c.a; };
            return k(fill) == k(o.fill) && band == o.band && (!band || k(stripe) == k(o.stripe));
        }
    };
    using SheetPaint = std::unordered_map<int, ProvincePaint>;
    /** Both lots of ground, unless together they go round the world: then `small`. */
    std::vector<int> sheetMapFit(const std::vector<int>& all, const std::vector<int>& small, float& fill) const;
    /** The country under the pointer shows its provinces, and the one it is on. */
    void paintUnderPointer(SheetPaint& want, const SheetMapHit& hit) const;
    void paintSheetOverlay(SheetPaint want);   ///< repaints only the provinces that differ
    static int stripeBand(float scale);        ///< for stripes of about the same width at any zoom
    std::vector<Color> m_sheetOverlayBuf;
    SheetPaint m_sheetPainted;           ///< what is in it now; one sheet is open at a time
    Texture2D m_sheetOverlayTex{};       ///< the whole map, DISTRICT_OVERLAY_DIV smaller
    SheetMap  m_districtMap, m_claimsMap, m_dealMap;
    // A country's profile (Game_SheetProfile.cpp)
    void closeCountryProfile();
    void drawProfileSheet();
    void drawProfileOverview(Rectangle c);
    void drawProfileDistricts(Rectangle area);
    void drawProfilePublished(Rectangle c);
    struct DisclosureRow { unsigned bit; const char* label; };
    std::vector<DisclosureRow> disclosureRows() const;            ///< what can be published here
    std::string disclosureValue(int cid, unsigned bit) const;     ///< the figure itself
    std::vector<std::string> doctrinesInForce(int cid) const;     ///< by name, in order
    int m_profileTab = 0;
    SheetMap m_profileMap;
    // Monuments, and the province panel's air and monument pages (Game_SheetGround.cpp)
    bool sheetAction(Rectangle r, const char* label, const std::string& price, bool enabled, bool primary, const char* why);
    void goToProvince(int pid);          ///< selects it and flies there
    void drawProvinceFacts(Rectangle body, int pid, int cid);   ///< Game_SheetProvince.cpp
    void drawProvinceGarrison(Rectangle body, int pid);
    int  m_provinceListScroll = 0;
    void drawAirProvince(Rectangle body, int pid);
    void drawMonumentProvince(Rectangle body, int pid);
    std::string monumentWorthText(const odmon::Holding& h) const;
    bool monumentMoveButton(Rectangle r, const odmon::Holding& h);
    void closeMonuments();
    void drawMonumentsSheet();
    int  m_monumentTab = 0, m_monumentSel = 0, m_monumentListScroll = 0;
    // Claims and the trade or peace offer (Game_SheetTerritory.cpp)
    void openClaims();
    void closeClaims();
    void drawClaimsSheet();
    void toggleClaim(int pid);           ///< staked or dropped when the turn is processed
    std::vector<std::string> claimantsOnPlayer() const;
    void openDeal(const std::string& iso, bool trade);
    void closeDeal();
    void sendDeal();
    void drawDealSheet();
    /** `mode` as m_ceasefireSelectMode. False when that province is no such term. */
    bool toggleDealProvince(int mode, int pid);
    int  m_dealTab = 0;                  ///< what a click on the map means: land, claims, nations
    bool m_dealRegionsReady = false;
    std::vector<ReleaseCandidate> m_dealRegions[2];   ///< what each side could free
    // Research (Game_SheetResearch.cpp)
    void closeResearch();
    void drawResearchSheet();
    void drawResearchTree(Rectangle area, const char* category);
    void drawResearchRail(Rectangle rail);
    void startResearchNode(int idx);
    void toggleResearchAuto(int group);
    std::string researchGroupLockReason(int group) const;
    int  m_researchFitKey = -1;          ///< the tree and width the view was last fitted to
    int  m_researchShareDrag = -1;
    Vector2 m_researchPress{-1, -1};     ///< where a press on the tree began
    // Politics (Game_SheetPolitics.cpp)
    void closePolitics();
    void drawPoliticsSheet();
    void drawDoctrinesSheet(Rectangle c);
    void drawAnalysisSheet(Rectangle c);
    void drawPeoplesSheet(Rectangle c);
    void drawDistrictsSheet(Rectangle area);
    void drawSheetCompass(Rectangle r, const Policy* p, int cid = 0);   ///< 0: the player's
    float sheetPacification(float x, float y, float w);
    int  m_doctrineFolder = 0;           ///< 0 all, else one of the six folders
    std::string m_peopleSel;             ///< the people whose policies are open
    int  m_analysisGoTo = 0;             ///< a province asked for; updatePoliciesTab goes there
    int  m_districtShareDrag = -1;
    bool m_districtPainting = false;
    bool policySearchTyping();           ///< takes typed keys into the search; true if it changed
    /** A province of the player's likely to rebel, and the larger of its reasons. */
    struct PoliticalHotspot { int pid; float chance; bool ethnic, political; };
    std::vector<PoliticalHotspot> politicalHotspots(float& averageUnrest) const;
    /** A people living in the player's country, all its provinces together. */
    struct PeopleRow { std::string name; float totalPct; long long pop; Color color; };
    std::vector<PeopleRow> playerPeoples() const;
    void addDistrict();
    void removeDistrict(int index);
    void paintDistrict(int pid);
    // Army (Game_SheetArmy.cpp)
    void closeArmyPanel();
    void drawArmySheet();
    void drawArmyBudgetSheet(Rectangle c);
    void drawAirDesignSheet(Rectangle c);
    void drawAirProductionSheet(Rectangle c);
    void sheetFunding(float x, float y, float w, int branch, const char* label);
    void drawEconomyRanking(Rectangle c);
    void drawEconomyBooks(Rectangle c);
    int m_economySort = 0;   // the ranking's column: gross, expenses, net
    /// Goods tab: the four goods, their cover in turns, and what each feeds.
    /// Shown only in a goods world (m_goodsEconomy).
    void drawEconomyGoods(int centerX, int startY, int maxW = 980);
    int drawBreakdownRow(int x, int y, int valX, const char* label, const char* value, Color col, bool highlight);
    void recordIncomeSnapshot();

#ifdef __EMSCRIPTEN__
    // Canvas backing store, CSS box and raylib's screen size, all set to the
    // browser viewport. Called at startup and whenever the window changes: if
    // any two of them disagree the browser scales one onto the other and every
    // mouse coordinate is wrong by that factor. See Game::init().
    void odFitCanvasToWindow();
    int m_odCanvasCheck = 0;   // frames until the next size re-check

    // The frame painted while an account request blocks the frame thread.
    // A STATIC MEMBER rather than a free function so it can still be handed
    // over as a plain function pointer while reading the player's accent
    // colour out of m_config. See NetWaitHook in net/HttpClient.h.
    static void odAccountWaitFrame(double elapsedMs);
#endif

    // The "Play as X?" popup on the country-select screen. Returned as one
    // layout rather than recomputed in both places: draw and update each had
    // their own copy of popW/popH/btnY, so a change to the box size moved the
    // buttons on screen without moving where a click counted.
    struct CountryConfirmLayout {
        Rectangle box{}, flag{}, yes{}, no{};
        float questionY = 0;
    };
    CountryConfirmLayout countryConfirmLayout() const;

    // Main menu
    void drawMainMenu();
    void updateMainMenu();

    // .odstate: the whole of the player's data/ in one file, and the way back
    // in. Every build has it. See OdState.h.
    //
    // Nothing here acts on a single click. Saving asks for a name first, and
    // loading asks which file and -- if the archive carries mods -- whether the
    // player really wants executable content put back. A one-click restore that
    // silently reinstates mods is the version of this feature not to build.
    enum OdStatePrompt {
        ODP_NONE = 0,
        ODP_SAVE_NAME,     // typing the filename to write
        ODP_PICK_FILE,     // desktop: choosing among exports/*.odstate
        ODP_MODS_WARNING,  // confirming an archive that contains mods
    };
    void openOdStateSave();
    void openOdStateLoad();
    void drawOdStatePrompt();
    void updateOdStatePrompt();
    void applyOdStateLoad(const std::string& path, bool modsAccepted);
    void setOdStateMsg(const std::string& msg, bool bad);

    OdStatePrompt m_odStatePrompt = ODP_NONE;
    std::string m_odStateName;                  // edited in ODP_SAVE_NAME
    std::vector<std::string> m_odStateFiles;    // listed in ODP_PICK_FILE
    int m_odStatePick = 0;
    std::string m_odStatePending;               // archive awaiting the mods answer
    int m_odStatePendingMods = 0;
    std::string m_odStateMsg;                   // shown under the menu buttons
    float m_odStateMsgTimer = 0.0f;             // seconds left; <= 0 means hidden
    bool m_odStateMsgBad = false;               // colours it as a failure
#ifdef __EMSCRIPTEN__
    // The browser hands a chosen file back asynchronously, so the menu asks
    // once a frame whether one has arrived.
    void pollOdStateImport();
#endif
    // The "!" beside the version in the main menu, and the panel it opens.
    // Returns the clickable rect so update and draw cannot disagree about
    // where the badge is.
    Rectangle updateBadgeRect() const;
    void drawUpdatePanel();
    bool updatePanelClick(Vector2 mouse);
    void drawSingleplayerMenu();
    void updateSingleplayerMenu();
    void drawCountrySelect();
    void updateCountrySelect();
    void drawSettingsFromMenu();
    void updateSettingsFromMenu();
    void drawMenuBackground(bool dimmed = false);
    void updateMenuBackground();
    void drawDebugOverlay();
    int m_menuIndex = 0;
    std::string m_menuFeedback;
    float m_menuFeedbackTimer = 0;

    // Credits
    void loadCredits();
    void updateCredits();
    void drawCredits();
    void updateCommunityMenu();
    void drawCommunityMenu();

    // Campaigns (challenging scenarios). Empty for now -- the screen exists so
    // the entry point and the save plumbing (flame badge) are in place.
    void drawCampaignsMenu();
    void updateCampaignsMenu();

    // --- account screen (src/Game_Account.cpp) --------------------------------
    void openAccountMenu();
    void updateAccountMenu();
    /** Run the account client's posted results; every frame, from run(). */
    void pumpAccount();

    // ── MENU THEMES (.odmenu; src/menu/, docs/design/odmenu-plan.md) ──
    //
    // The themes in data/menus/ and the runtime that draws the current one.
    // Actions, displays, conditions and native widgets are the game's side of
    // the contract: Game_MenuTheme.cpp. Pointers so Game.h does not pull the
    // whole menu engine into every file that includes it.
    std::unique_ptr<odmenu::ThemeSet> m_menuThemes;
    std::unique_ptr<odmenu::Runtime> m_menuRt;
    std::vector<std::string> m_menuThemeProblems;   ///< why the last load failed, for the drawer
    void initMenuThemes();
    /** Load and apply a theme by name; false (and the old one kept) if it does not load. */
    bool applyMenuTheme(const std::string& name);
    /** Every action a theme's button may name, by name. False if unknown. */
    bool runMenuAction(const std::string& action);
    bool menuActionEnabled(const std::string& action) const;
    bool menuDisplay(const std::string& key, std::string& out) const;
    bool menuCondition(const std::string& cond) const;
    /** OD_MENU_PREVIEW=<screen>: draw that screen of the current theme over the
     *  main menu. A Phase 1 development aid; see Game_MenuTheme.cpp. */
    bool menuPreviewFrame();
    /** Live reload: about once a second, reload the theme if any of its files
     *  (or its bases') changed on disk. Hand-editing a folder theme shows at
     *  once. A theme that stops parsing keeps the last good one on screen. */
    void menuThemeTick(float dt);
    long long m_menuThemeStamp = 0;
    float m_menuThemeCheck = 0.0f;

    // The Menu style button and its drawer (Game_MenuDrawer.cpp): the one
    // control no theme can move or hide.
    Rectangle menuStyleButtonRect() const;
    /** The main menu's Tutorial button, bottom right (Game_Menus.cpp). */
    Rectangle tutorialButtonRect() const;

    // ── THE MAIN MENU AS PARTS (Phase 3 of the .odmenu plan) ──
    //
    // Each part is a native widget a theme places: Classic puts every one over
    // the whole window, which is exactly the old main menu; another theme can
    // move, resize or hide any of them. A part draws as if the rectangle it is
    // given were the screen. Input reads the rectangle each part was LAST
    // drawn in, so a moved list is clicked where it is drawn, and a hidden
    // part takes no input at all.
    enum MainMenuPart : unsigned {
        MMP_BACKDROP = 1u << 0, MMP_HEADER = 1u << 1, MMP_BOARD = 1u << 2, MMP_ITEMS = 1u << 3,
        MMP_ODSTATE = 1u << 4, MMP_ICONS = 1u << 5, MMP_TUTORIAL = 1u << 6, MMP_VERSION = 1u << 7,
        MMP_LOAD_ERROR = 1u << 8, MMP_UPDATE = 1u << 9, MMP_FEEDBACK = 1u << 10, MMP_ALL = 0x7FFu
    };
    struct MainMenuLayout {
        int fontSize = 30, itemH = 50, count = 0, startY = 0, centerX = 0;
        int groupGap = 0;   // the air between groups of buttons (mainMenuGroup)
        int itemW = 0;   // every button's width, when the theme draws them as buttons
        std::vector<int> items;   // row -> index into MAIN_MENU_ITEMS (mainMenuRows)
    };
    /** The main menu's list drawn as BUTTONS, from the style a theme gives the
     *  main.items element (Game_MenuTheme.cpp). Off -- Classic -- is the list
     *  as it has always been: words, an underline under the selected one. */
    struct MainItemSkin {
        bool on = false;
        Color fill{}, fillHover{}, fillSel{}, border{}, borderHover{}, text{}, textHover{}, shadow{};
        float radius = 0.2f, borderW = 1.0f, shadowOff = 0.0f;
        int fontSize = 22, pad = 12, gap = 10, minW = 300;
        int align = 0;   // 0 centre, 1 left, 2 right (before right-to-left mirroring)
    };
    MainItemSkin m_mainItemSkin;
    /** Near-black or white, whichever reads on `c`: text on a solid selection. */
    static Color inkOn(Color c) {
        return 0.299f * c.r + 0.587f * c.g + 0.114f * c.b > 140.0f ? Color{10, 12, 16, 255} : WHITE;
    }
    static constexpr int kSkinMargin = 48;   // from a side panel's edge to its buttons
    /** The rows the main menu shows, as indices into MAIN_MENU_ITEMS: Admin
     *  only for developers, and Account only when the theme has no Account
     *  button of its own on the screen (m_themeAccountConds). */
    std::vector<int> mainMenuRows() const;
    static int mainMenuGroup(int item);
    std::vector<std::string> m_themeAccountConds;   // "visible" of each open:account button on main
    /** pause.body's style: the pause list as the same buttons (Game.cpp). */
    MainItemSkin m_pauseItemSkin;
    /** A list element's style as a MainItemSkin; off when the theme gives it none. */
    MainItemSkin itemSkinFor(const char* screen, const char* id) const;
    /** One skinned list button: fill, border, the selected bar, the label. */
    void drawSkinnedItem(const MainItemSkin& k, Rectangle r, const char* label, int fontSize,
                         bool sel, bool hov, float alpha = 1.0f) const;
    /** native:settings_tabs -- the settings' categories as a column of
     *  buttons. Where a theme places it, the panel drops its own tab bar. */
    void drawSettingsTabs(Rectangle r, const odmenu::Element& e);
    MainItemSkin m_settingsTabSkin;
    bool m_settingsTabsOutside[2] = {false, false};   // "settings", "settings_ingame"
    bool settingsTabsOutside() const;
    void selectSettingsTab(int t);
    void openLoadWorld();
    /** Real flags, not the censored ones: the player's preference, unless
     *  stream-safe mode overrides it. The one place that decides. */
    bool showsActualFlags() const { return m_config.showActualFlags && !m_config.streamSafe; }
    /** "2026-11-30T19:36:12" as "2026-11-30 19:36"; anything else unchanged. */
    static std::string prettyPlayedAt(const std::string& iso);
    int m_worldHover = -1;            // the saves-list row under the pointer (drawWorldBrowserBody)
    int m_worldPreview = -1, m_worldPreviewSel = -1;   // the row the preview shows; the selection it last saw
    /** native:world_preview -- the save under the pointer (or the selected
     *  one) as a card with its map: click to play it. */
    void drawWorldPreview(Rectangle r, const odmenu::Element& e);
    /** The card drawWorldPreview and the main menu's Continue share. True
     *  when it was clicked. */
    bool drawWorldCard(Rectangle r, const odmenu::Element& e, const Texture2D& thumb, const char* kicker,
                       const std::string& name, int turn, const std::string& when, bool live);
    std::map<std::string, Texture2D> m_saveThumbs;   // save file -> its map's thumbnail
    // ── SAVE HEADERS, READ ONCE ──
    // Reading every save's metadata opens every zip: 0.6 s for 800 saves,
    // which Load World paid on each click and the Continue card every 5 s.
    // Kept by file and checked against its time and size, so a save written
    // since is read again; filled a few ms a frame while the main menu idles.
    struct CachedSaveMeta { long long mtime = 0; unsigned long long size = 0; SaveMetadata meta; };
    std::unordered_map<std::string, CachedSaveMeta> m_saveMetaCache;
    std::vector<std::string> m_saveMetaQueue;     // saves still to read, newest first
    double m_saveMetaQueuedAt = -1e9;
    /** A save's metadata, from the cache when the file has not changed. */
    const SaveMetadata& saveMeta(const std::string& file);
    /** Read queued saves into the cache for up to `budgetMs`. */
    void warmSaveMetaCache(double budgetMs);
    /** Settings rows as a ledger -- full-width rows, the name on one side and
     *  the value on the other -- when the theme lists the tabs in a column. */
    bool settingsLedger() const { return settingsTabsOutside(); }
    /** Row i's rectangle, and its reset button's, for drawing and clicking
     *  alike. `tw` is the label's width at 30pt (only the centred list uses it). */
    Rectangle settingsRowRect(int i, int y, int tw, int itemH) const;
    Rectangle settingsResetRect(int i, int y, int tw) const;
    MainItemSkin settingsRowSkin() const;
    void drawSettingsLedgerRow(int i, int y, int itemH, const std::string& label, bool sel, bool hov,
                               bool editing, bool reset, bool resetHov, bool slider);
    /** Pause item i's rectangle, for drawing and for clicking alike. */
    Rectangle pauseItemRect(int i) const;
    /** The title block (main.header) as a theme styles it: its size, and set
     *  to one side rather than centred. Off is Classic's centred 60pt title. */
    struct MainHeaderSkin { bool on = false; int titleSize = 60; int align = 0; int pad = 32; };
    MainHeaderSkin m_mainHeaderSkin;
    // ── Main-menu cards a theme can place (Game_MenuTheme.cpp) ──
    /** native:main_continue -- the most recently played world, one click to
     *  carry on. Draws nothing when there is no save. */
    void drawContinueCard(Rectangle r, const odmenu::Element& e);
    /** native:main_news -- the announcement board, filling the rectangle. */
    void drawNewsCard(Rectangle r);
    /** main_continue with no save to continue: a New World card instead. */
    void drawFirstWorldCard(Rectangle r, const odmenu::Element& e);
    struct ContinueInfo { bool has = false; std::string file, name, when; int turn = 0; };
    ContinueInfo m_continue;
    double m_continueScanAt = -1e9;
    Texture2D m_continueThumb{};      // that world's map, from the map inside the save
    std::string m_continueThumbOf;    // the save it was read from
    Texture2D m_firstWorldThumb{};    // the standard map's, for the card with no save
    std::string m_firstWorldThumbOf;
    void applyMainItemSkin();
    /** Item i's rectangle, for drawing and for clicking alike. */
    Rectangle mainMenuItemRect(const MainMenuLayout& L, int i) const;
    /** The theme is laid out mirrored: a right-to-left language. */
    bool menuMirrored() const;
    /** The item list's geometry for the current (or scoped) screen size: the
     *  one computation the drawing and the clicking both use. */
    MainMenuLayout mainMenuLayout() const;
    void drawMainMenuParts(Rectangle area, unsigned parts);
    std::unordered_map<unsigned, Rectangle> m_mainMenuPartArea;   ///< part -> where it was last drawn
    bool m_mainMenuInputLive = false;    ///< updateMainMenu reached the list this frame
    /** The part's last area, as the screen, for input; false if it was not drawn. */
    bool mainMenuPartArea(unsigned part, Rectangle& out) const;

    /** For the length of a scope, the screen IS this rectangle: the menus
     *  were written against m_screenW/m_screenH, and a theme gives each part
     *  its own rectangle. Size only -- the origin is the matrix's (drawing)
     *  or m_inputOrigin's (input). */
    struct ScreenScope {
        int& w; int& h; const int ow, oh;
        ScreenScope(Game* g, Rectangle a) : w(g->m_screenW), h(g->m_screenH), ow(g->m_screenW), oh(g->m_screenH) {
            w = (int)a.width; h = (int)a.height;
        }
        ~ScreenScope() { w = ow; h = oh; }
    };
    /** A screen body is being drawn into a theme's panel narrower than the
     *  window: the panel is its ground, so it does not dim itself. */
    bool m_bodyInPanel = false;

    // ── THEMED SCREENS (Phase 3): a screen the theme describes, whose body is
    // the game's own drawing placed where the theme says. ──
    /** Draw `id` from the theme if it has it (true), else do nothing (false). */
    bool drawThemedScreen(const std::string& id);
    /** A screen body native: "singleplayer_body", "credits_body", ... */
    void drawMenuScreenNative(const std::string& name, Rectangle r);
    std::unordered_map<std::string, Rectangle> m_menuBodyArea;   ///< body native -> where it was drawn
    /** While a themed screen's body takes its input: the screen is the body's
     *  rectangle and the pointer is relative to it. `live` is false when the
     *  theme hid the body, so its input is skipped. */
    struct MenuInputScope {
        Game* g;
        bool live = true, moved = false;
        Vector2 oldOrigin{};
        int ow = 0, oh = 0;
        float oldTextScale = 1.0f;   // the screen's textScale applies to its clicks too
        MenuInputScope(Game* game, const std::string& screenId, const std::string& body);
        ~MenuInputScope();
    };
    void drawSingleplayerBody();
    void drawCampaignsBody();
    void drawCommunityBody();
    void drawCreditsBody();
    void drawPauseBody();
    void drawMainMenuOverlays();
    // The in-game HUD as theme layers (.odmenu phase 5; Game_Render.cpp).
    bool drawHudLayer(const std::string& id);
    void forgetNativeAreas(const std::string& screenId);
    void applyMenuChrome();
    void drawHudBulk();
    void drawHudCountryPanel();
    void drawTurnControls();
    void drawHudTabPanel();
    void drawHudCountryProfile();
    void drawHudCeasefire();
    void drawWorldBrowserBody();
    // Menu screens and their dialogs in the sheets' look (Game_SheetMenus.cpp).
    // Drawing only: each screen's update still answers its clicks, with the
    // same rectangles.
    enum class MenuBtn { Plain, Primary, Danger, Warn };
    bool menuButton(Rectangle r, const char* label, MenuBtn kind = MenuBtn::Plain, bool enabled = true, int fs = 18);
    void menuDialog(Rectangle box, const char* title, Color titleInk = Color{232, 237, 243, 255});
    void menuField(Rectangle r, const std::string& text);
    void menuHeading(const char* title, float x, float y);
    void menuScrollbar(Rectangle track, int first, int shown, int total);
    void drawWorldBrowserSheet();
    bool drawMapBrowserSheet();          ///< true when a dialog took the screen
    void drawMapListSheet(const std::vector<int>& visible, bool showImport, bool showGd5, bool showUnciv);
    void drawFileBrowserSheet();
    int  mapTabStartX() const;
    std::string saveSortText() const;   ///< "Sort: Last played"
    void drawFileBrowserBody();
    void drawMapBrowserBody();
    void drawCountrySelectBody();
    void drawAchievementsBody();
    void drawAchievementsLedger();   // New Age's look (Game_Achievements.cpp)
    void drawModsMenuBody();
    void drawMultiplayerMenuBody();
    void drawAccountMenuBody();
    void drawSettingsBody();
    void  drawMenuStyleButton();
    bool  updateMenuStyleButton();
    void  openMenuDrawer();
    void  menuDrawerNote(const std::string& msg, bool bad);
    Rectangle menuDrawerRect() const;
    void  drawMenuDrawer();
    bool  updateMenuDrawer();
    bool  m_menuDrawerOpen = false;
    float m_menuDrawerT = 0.0f;            ///< 0 shut .. 1 open, for the slide
    float m_menuDrawerScroll = 0.0f;
    float m_menuDrawerListTop = 88.0f;      ///< where the list starts, as last drawn
    std::string m_menuDrawerConfirmDelete;  ///< the theme whose Delete was clicked once
    bool  m_menuDrawerNaming = false;
    std::string m_menuDrawerName;
    std::string m_menuDrawerMsg;
    bool  m_menuDrawerMsgBad = false;
    float m_menuDrawerMsgT = 0.0f;

    // The visual editor (Game_MenuEditor.cpp). Its state is private to that file.
    std::unique_ptr<MenuEditorState> m_menuEd;
    bool  m_menuEditorOpen = false;
    void  openMenuEditor();
    void  closeMenuEditor();
    void  drawMenuEditor();
    bool  updateMenuEditor();
    bool  menuEditorSave();
    void  menuEditorSnapshot();
    void  menuEditorStep(int dir);
    void  menuEditorNote(const std::string& m, bool bad);
    void drawAccountMenu();
    void drawAccountField(int x, int y, int w, int h);
    void drawAccountProviders(int centerX, int y, const struct AccountInfo& info);

    std::string m_accountNote;
    float m_accountNoteTimer = 0.0f;
    // The account id is revealed on request rather than always shown: it is
    // not a credential, but it is a stable identifier and this screen gets
    // streamed.
    bool m_accountShowId = false;

    std::string m_accountNickField;
    bool m_accountFieldFocused = false;
    // The stored token is checked once per launch. Retrying on every visit
    // would hammer the service when it is down, and the state already held is
    // the right answer in the meantime.
    bool m_accountRestoreTried = false;

    // --- multiplayer (src/Game_Multiplayer.cpp) ------------------------------
    //
    // One screen with a handful of pages rather than a screen each: the whole
    // flow is hub -> host/join -> lobby, and back always means "the previous
    // page", which a single screen expresses and separate ones would not.
    //
    // Board and Post came later, for the looking-for-a-game board, and they
    // belong here for the same reason: a player who finds a game on the board
    // goes straight to Join, and a host who has just opened a lobby goes
    // straight to Post. Both are steps in this flow, not destinations.
    enum class MpPage : uint8_t { Hub = 0, Join, HostSetup, Lobby, Board, Post };

    void openMultiplayerMenu();
    void updateMultiplayerMenu();
    void drawMultiplayerMenu();
    void drawMpHub(Vector2 mouse, bool click);
    void drawMpJoin(Vector2 mouse, bool click);
    void drawMpHostSetup(Vector2 mouse, bool click);
    void drawMpLobby(Vector2 mouse, bool click);
    void drawMpBoard(Vector2 mouse, bool click);
    void drawMpPost(Vector2 mouse, bool click);
    /** The store the host has selected, as a kind rather than an index. */
    TurnStoreKind mpStoreKind() const;
    void mpStartHosting();
    /** Data directory probe for headless modes. See Game_Server.cpp. */
    /** Data directory probe without a window. Public because the headless
     *  bench-agent door in ServerMain needs it before runBenchAgent, exactly
     *  as runHeadlessAI does. */
public:
    bool srvResolveDataDir(const std::string& override);
private:
    void mpOpenHost();

    // --- the lobby -> game bridge ---
    //
    // Loading a world is asynchronous and shared with singleplayer, so the
    // multiplayer paths set a PURPOSE before starting a load and pick it up in
    // mpOnWorldLoaded() when the loader finishes. Without it the loader would
    // drop a host into the singleplayer country-select screen, which is not
    // where either side of a network game belongs.
    enum class MpLoad : uint8_t { None = 0, HostOpen, JoinApply };
    MpLoad      m_mpLoad = MpLoad::None;
    int         m_mpMapIndex = 0;
    std::string m_mpMapId;                    // portable map identity, not a path
    /**
     * Encoded ModAttestation of the `both`-side mods a client must match.
     *
     * Set before mpOpenHost(), which hands it to NetHost::Config::requiredMods.
     * Empty means "no requirement", which is what an ordinary in-game host
     * still does. See ModAttest.h -- this is an integrity check, not an
     * anti-tamper one, and the header is emphatic about the difference.
     */
    std::string m_mpRequiredMods;

    /** Live dedicated-server state; null when no server is running. */
    std::unique_ptr<ServerRuntime> m_srv;
    std::vector<uint8_t> m_mpPendingSnapshot; // held while the world loads
    uint16_t    m_mpMyCountry = 0;

    /** Map id -> a path on THIS machine. False when the map is not installed. */
    bool mpResolveMap(const std::string& id, std::string& pathOut, std::string& nameOut);
    /** Tell joiners what this world contains. Host only. */
    void mpPublishCountries();
    /** The world as a small political map for the lobby picker. */
    LobbyMap mpBuildLobbyMap() const;
    /** The picker's map: the host's own, or the one a host sent us. */
    LobbyMap  m_mpLobbyMap;
    Texture2D m_mpLobbyMapTex{};
    bool      m_mpLobbyMapDirty = false;
    /** Typed into the country picker's search box. */
    std::string m_mpCountrySearch;
    bool      m_mpCountrySearchFocus = false;
    /** The country under the cursor on the lobby map, for the hover label. */
    uint16_t  m_mpMapHover = 0;
    /** What the picker's map texture was last drawn for; rebuilt when it changes. */
    std::string m_mpLobbyMapTexKey;
    /** The host is choosing for this peer rather than for itself. 0: itself. */
    uint16_t  m_mpAssignTarget = 0;
    // ── GETTING BACK IN AFTER THE CONNECTION DROPS ──
    //
    // A client whose connection died used to sit in its game with nothing on
    // screen saying so, the End Turn button quietly turned back into a
    // singleplayer "Process Turn", and its world drifted away from the host's.
    // Rejoining needed the lobby's Leave button, which is not on the map.
    struct MpRejoin {
        bool   active = false;
        int    attempt = 0;
        double nextAt = 0.0;   // GetTime() seconds
        double since = 0.0;
        std::string why;
    } m_mpRejoin;
    std::vector<std::string> m_mpLastJoinCandidates;
    std::string m_mpLastJoinCode;
    /** This session was welcomed at least once: a drop is a drop, not a refusal. */
    bool m_mpWelcomedOnce = false;
    /** Joined from a saved server: the name its row has, so the row is updated. */
    std::string m_mpJoinEntryName;
    bool mpRejoining() const { return m_mpRejoin.active; }
    /** Open a session to these addresses with this code; false with a note. */
    bool mpStartSession(const std::vector<std::string>& candidates, const std::string& code);
    void mpUpdateRejoin();
    /** Publish through a Tor onion service rather than the default tunnel. */
    bool m_mpUseTor = false;
    /** The in-game host tools, opened from the turn panel. */
    bool m_mpHostConsoleOpen = false;
    /** The banner across the top of the map while reconnecting. */
    void drawMpRejoinBanner();
    /** Join a saved server straight away when nothing more is needed. */
    void mpJoinSaved(size_t index);
    /** The country picker: a search box, a list and the host's map. Modal. */
    void drawMpCountryPicker(Vector2 mouse, bool click);
    /** Claim (or, for the host in assign mode, hand out) a country. */
    void mpPickCountry(uint16_t countryId);
    /** Re-draw the picker map texture for what is hovered, held and taken. */
    void mpRefreshLobbyMapTexture(uint16_t hover, uint16_t mine,
                                  const std::vector<uint16_t>& taken);
    /** Called by the loader when a multiplayer load finishes. */
    void mpOnWorldLoaded();
    /** Build the whole-world payload. Host only. */
    std::vector<uint8_t> mpBuildSnapshot();
    // ── WHAT A DELTA DOES NOT CARRY (NetMsg::TurnState) ──
    // The host writes it after every turn and after every snapshot; a client
    // applies it once its world is at that turn, holding it until then.
    std::vector<uint8_t> mpTurnStatePayload();
    void mpSendTurnStateTo(uint16_t peerId);
    /// Add one seat's unanswered requests to a TurnState payload.
    void mpWithInbox(std::vector<uint8_t>& payload, int countryId) const;
    void mpApplyTurnState(uint32_t turnNumber, const std::vector<uint8_t>& payload);
    void mpApplyHeldTurnState();
    uint32_t m_mpHeldTurnStateTurn = 0;
    std::vector<uint8_t> m_mpHeldTurnState;
    /**
     * The world as it stands, for somebody who has just arrived in a game that
     * is already running.
     *
     * A REJOIN USED TO GET NOTHING. The world was sent from the "Start game"
     * button and nowhere else, so a player who lost their connection came back
     * to a welcome, a lobby roster, and no world at all -- and then applied the
     * next turn's delta to it. Late joiners arrived the same way.
     *
     * Cached per turn because it is expensive and several people can arrive
     * between two turns.
     */
    const std::vector<uint8_t>& mpSnapshotForJoiner();

    /**
     * Did the host actually take the orders we sent?
     *
     * Sending was fire-and-forget: one frame, no acknowledgement, no retry. A
     * frame dropped by the host's rate limiter -- which a chatty mod can
     * exhaust on a player's behalf -- or lost on a connection that was closing
     * left the player reading "Orders sent. Waiting for the other players..."
     * while the turn resolved without them and the AI played their country.
     *
     * The lobby already says who has submitted, so the answer is in the roster:
     * this watches for our own flag and, failing that, sends them once more
     * before telling the player plainly.
     */
    void mpCheckOrdersAcked();

    /**
     * What to do with a turn that has arrived from the host.
     *
     * A client used to apply whatever it was handed: any turn number, in any
     * order, any number of times, and `m_turnNumber` was ASSIGNED from the
     * message rather than checked against it. So a turn dropped while a joiner
     * was still loading its world left that client applying the next one to a
     * world one turn behind -- a different game from everybody else's, with
     * nothing on screen to say so. The other two delta paths (the turn store
     * and the manual one) have always checked; this one was the outlier.
     */
    enum class DeltaStep { Apply, Ignore, Queue, Resync };
    static DeltaStep mpDeltaStep(bool worldLoading, bool haveWorld,
                                 uint32_t arrived, int currentTurn);
    /** Turns that arrived while the world was still being loaded. */
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> m_mpQueuedDeltas;
    /** So one confused client does not ask the host for the world every frame. */
    double m_mpLastResyncAsk = 0.0;
    void mpDrainQueuedDeltas();
    /** What to do about orders the host has not acknowledged yet. */
    enum class OrdersAck { Settled, Waiting, Resend, GiveUp };
    static OrdersAck mpOrdersAckStep(bool submitted, bool alreadyResent, long long waitedMs);
    std::vector<uint8_t> m_mpSentOrders;
    uint32_t  m_mpSentOrdersTurn = 0;
    long long m_mpSentOrdersAtMs = 0;
    bool      m_mpResentOrders = false;
    std::vector<uint8_t> m_mpSnapshotCache;
    int m_mpSnapshotTurn = -1;
    /** Load the world a snapshot describes. Client only. */
    void mpApplySnapshot(const std::vector<uint8_t>& payload);
    /** Enter the game as `countryId`. */
    void mpEnterGame(uint16_t countryId);

    // --- the turn loop ---
    //
    // In a network game the HOST resolves turns and nobody else does. A client
    // that ran processTurn() locally would produce its own answer to what
    // happened, and two machines would quietly disagree about the world. So a
    // client submits orders and waits for the delta the host actually produced.

    /** True while a network game is running and this machine is not the host. */
    bool mpIsClient() const;
    /** True while this machine is the authority for a running network game. */
    bool mpIsHost() const;

    /** This country's pending orders, for submission. */
    std::vector<uint8_t> mpSerializeOrders(int countryId) const;

    /**
     * Merge a peer's submitted orders into this world.
     *
     * Every order is checked against what `countryId` actually owns and dropped
     * otherwise. This is where "the server is authoritative" stops being a
     * design note: a client can ask for anything, and only orders over its own
     * provinces and ships survive.
     */
    void mpApplyOrders(int countryId, const std::vector<uint8_t>& payload);

    /** Drive the host's turn: collect, resolve when due, broadcast. */
    void mpHostTurnUpdate();
    /** Resolve now: apply everyone's orders, process, send the delta. */
    void mpResolveTurn();
    /** Apply a delta the host produced. Client only. */
    void mpApplyDelta(uint32_t turnNumber, const std::vector<uint8_t>& payload);
    /** Called instead of processTurn() when this machine is a client. */
    void mpSubmitTurn();

    // ── THE CHOICES THAT ARE NOT ORDERS (Game_MpChoices.cpp) ──
    //
    // Orders used to carry what a player does to the MAP: builds, recruits,
    // moves, ships. Everything a player decides about their COUNTRY -- the
    // research budget and what it buys, doctrines, the diplomacy they start,
    // what they publish, minority law, districts, claims -- was set on the
    // client's screen and never left it. While the AI played every seat on a
    // dedicated server nobody noticed, because the AI made those choices
    // instead; once it stopped acting for human seats (m_mpHumanCids), they
    // were made by nobody at all.
    //
    // These are new keys in the same JSON, so an older host ignores them and
    // an older client sends none. THE RULE: a key that is absent leaves the
    // host's state unchanged. It never means "clear".
    void mpSerializeChoices(int countryId, nlohmann::json& j) const;
    void mpApplyChoices(int countryId, const nlohmann::json& j, size_t maxEntries);

    /// The two budget caps the sliders enforce, shared with the host so a
    /// client cannot be given more room over the wire than its screen showed.
    static float researchAllocationCap(const CountryIncomeSnapshot& cs, float pacAlloc);
    static float pacificationAllocationCap(const CountryIncomeSnapshot& cs, float researchAlloc);

    /**
     * A remote human's research plan, beyond what m_countryResearchActive and
     * m_countryResearchExtra already hold: each group's share of the points,
     * whether it walks its branch, and where it last finished.
     *
     * The AI has no shares -- progressCountryResearch splits evenly and fills
     * idle groups with the cheapest node -- and a player who set 80/20 must
     * not be split 50/50 by somebody else's rule. Present only for countries a
     * remote player has driven, so a single-player save is unchanged.
     */
    struct MpResearchPlan {
        std::array<int, 3>  share{{100, 0, 0}};
        std::array<bool, 3> autoAdvance{{false, false, false}};
        std::array<int, 3>  lastNode{{-1, -1, -1}};
    };
    std::unordered_map<int, MpResearchPlan> m_countryResearchPlan;
    /// researchAutoNext for any country, from a given finished node.
    int researchAutoNextFor(int lastNode, int countryId) const;

    /**
     * A doctrine enacted or repealed on a client, waiting to be sent.
     *
     * Recorded at the moment of the click (enactPolicy / cancelPolicy) because
     * the click is the only thing that knows it happened: the local list it
     * changes is replaced wholesale by the next TurnState, so a diff against it
     * would find nothing to send.
     */
    struct MpPolicyOp { bool enact = true; std::string id; int province = -1; std::string minority; };
    std::vector<MpPolicyOp> m_mpPolicyOps;
    /** Designer and production actions taken on a client this turn, for the host. */
    struct MpAirOp {
        std::string op;            // "design" | "delete_design" | "order" | "cancel" | "rebase" | "scrap"
        odair::Design design;      // "design"
        int id = 0;                // design id ("delete_design", "order") or order id ("cancel")
        int qty = 0, pid = 0;      // "order", "rebase", "scrap"
        int from = 0;              // "rebase": the airfield they leave
        int order = 0;             // "order"/"mission": the id it got HERE, so a same-turn cancel can drop it
        odair::Mission mission;    // "mission"
    };
    std::vector<MpAirOp> m_mpAirOps;

    /**
     * A diplomatic request aimed at a REMOTE human, waiting for their answer.
     *
     * The AI used to answer these for them, because every "is this the player"
     * test in processDiplomaticRequests named m_playerCountryId and a remote
     * seat is never that. Now they are held here, sent with that seat's
     * TurnState, and settled by the answer in its next orders -- or, if none
     * comes within one turn, declined without prejudice.
     */
    struct MpInboxItem {
        uint32_t    seq = 0;
        std::string action, sourceIso, targetIso, subjectIso;
        int         goal = WAR_GOAL_NONE;
        bool        hasTerms = false;
        CeasefireTerms terms;
        int         turn = 0;     ///< m_turnNumber when it was raised
    };
    static nlohmann::json mpInboxItemJson(const MpInboxItem& it);
    static bool mpInboxItemFromJson(const nlohmann::json& e, MpInboxItem& it);
    std::unordered_map<int, std::vector<MpInboxItem>> m_mpInbox;   ///< host, by target cid
    uint32_t m_mpInboxSeq = 0;
    /// Host: settle one request on behalf of `answerer`. `timedOut` is the
    /// neutral decline -- nothing said, and a call to arms keeps the alliance.
    void applyDiplomaticAnswer(int answerer, const MpInboxItem& item, bool accept,
                               int statedReason, bool timedOut = false);
    /// Host: what a seat has been asked and not yet answered, for its TurnState.
    nlohmann::json mpInboxJsonFor(int countryId) const;
    /// Host: requests nobody answered in time. After orders, before processTurn.
    void mpExpireInbox(const std::unordered_map<int, bool>& aiPlays);
    /// Client: a request the host forwarded, as the popup a local player gets.
    void mpTakeInbox(const nlohmann::json& inbox);
    /// The popup half of processDiplomaticRequests' request-to-player branch,
    /// shared with the client. `seq` is 0 for a local request.
    void pushDiplomaticRequestPopup(const PendingDiplomaticAction& da,
                                    const CeasefireTerms& terms, uint32_t seq);
    struct MpDiploAnswer { uint32_t seq = 0; bool accept = false; int reason = 0; };
    std::vector<MpDiploAnswer> m_mpDiploAnswers;     ///< client, sent with the next orders
    std::unordered_set<uint32_t> m_mpInboxShown;     ///< client, already a popup

    /**
     * Whether `src` may start `action` with `tgt` -- the rules the diplomacy
     * panel draws its buttons from, as one function, so the host refuses over
     * the wire exactly what the panel would not have offered.
     */
    std::vector<std::string> diploActionsOffered(int src, int tgt) const;
    bool diploActionAllowed(int src, int tgt, const std::string& action, std::string* why) const;

    /**
     * Client: copy the host's rows for MY country into my player globals --
     * budgets, research groups, points. The host is the one that resolves, so
     * whatever it decided (a bankruptcy cutting the budget, a node finishing)
     * has to reach the sliders the player is looking at.
     */
    void mpMirrorOwnCountryRows(const nlohmann::json& state);
    /// The turn the mirror last ran for: a second TurnState for the same turn
    /// (a resync) must not wipe choices the player has made since.
    int m_mpMirroredTurn = -1;
    /// Client: forget what was sent once the turn it was for has resolved.
    void mpClearSentChoices();
    /// The parts of the above a save has to keep: the research plans and the
    /// extra groups of the countries remote players drive, and the unanswered
    /// requests. Written into state.json; see mpTurnStatePayload for which of
    /// them a TurnState leaves out.
    void mpWriteChoiceState(nlohmann::json& j) const;
    void mpReadChoiceState(const nlohmann::json& j);

    class TurnRunner* m_mpTurns = nullptr;
    /** Set once this client's orders are in; cleared when a delta lands. */
    bool m_mpWaitingForTurn = false;

    // ------------------------------------------------------- long form ----
    //
    // A long-form game moves its turns through a store rather than over the
    // connection, because the host is expected to be OFFLINE between turns --
    // for days. Players connect straight to the host, so when it is away there
    // is no lobby to reach and the store is the only thing both sides share.

    /** Pump the store: publish what is due, collect what has arrived. */
    void mpStoreUpdate();
    /** Take one finished store request. */
    void mpHandleStoreResult(const struct TurnStoreResult& result);
    /** Point the runner at this session. Host and client both call it. */
    void mpConfigureStore();
    /** True when this game moves turns through a store at all. */
    bool mpLongForm() const;

    /** Publish a resolved turn. Host only; a no-op outside long-form. */
    void mpPublishTurn(uint32_t turnNumber, const std::vector<uint8_t>& packed);
    /** Seal and publish this client's orders. */
    bool mpPublishOrders(uint32_t turnNumber, const std::vector<uint8_t>& orders);
    /** Ask the store for anything this machine is waiting on. */
    void mpPollStore();

    /**
     * Remember a long-form game this machine JOINED, beside its save.
     *
     * Players connect straight to the host, so once the host closes there is no
     * lobby left to ask -- and the store details and key arrived only over that
     * connection. Without this, a player who joined on Monday and reopened the
     * game on Thursday would have a world, a country, and no way to submit
     * anything or to discover the turns that were played meanwhile.
     *
     * `<save>.odjoin`, and it holds the session key, so it is written with the
     * same care as the host's `.odkey`: never in a file anybody is encouraged
     * to pass around.
     */
    void mpSaveJoinedSession() const;
    /** Read it back. False when there is none, which is the normal case. */
    bool mpLoadJoinedSession(const std::string& savePath);
    static std::string mpJoinedSessionPath(const std::string& savePath);

    // ----------------------------------------------------------- manual ----
    //
    // No infrastructure at all: the game shows a block of text and takes one
    // back, and the players carry it between themselves however they like.
    // Everything else about a long-form turn is unchanged -- orders are still
    // sealed, a turn bundle is still the same bytes -- so this is a transport
    // swap and not a second set of rules.

    /** Put a resolved turn on screen for the host to copy out. */
    void mpManualOfferTurn(uint32_t turnNumber, const std::vector<uint8_t>& packed);
    /** Put this player's sealed orders on screen to copy out. */
    void mpManualOfferOrders(uint32_t turnNumber, const std::vector<uint8_t>& sealed);
    /** Read whatever is in the paste box and route it. Says what happened. */
    void mpManualApplyPasted();
    void mpDrawManualExchange(int screenW, int screenH);

    /** The block to copy out. Empty when there is nothing waiting. */
    std::string m_mpManualOut;
    /** What was pasted in, waiting to be applied. */
    std::string m_mpManualIn;
    /** Whether the exchange panel is showing. */
    bool m_mpManualOpen = false;

    /** Named apart from `m_mpStore`, which is the setup screen's picker index. */
    class TurnStoreRunner* m_mpStoreRunner = nullptr;

    /**
     * The key that seals orders. Host: minted or loaded beside the save.
     * Client: handed over by the host on the authenticated connection.
     */
    TurnSealKey   m_mpSealKey;
    TurnStoreKind m_mpStoreKind = TurnStoreKind::DurableObject;
    std::string   m_mpSessionCode;

    /**
     * This machine's own pseudonym on this server.
     *
     * Needed to address its orders and to seal them -- the psid is bound in as
     * associated data, so orders sealed under the wrong one open as nothing.
     */
    std::string m_mpMyPsid;

    /** Turn whose orders the host is currently collecting from the store. */
    uint32_t m_mpStorePollTurn = 0;
    /** Psids already asked for this turn, so a poll does not queue twice. */
    std::unordered_set<std::string> m_mpStoreAsked;
    /** Seconds on the clock at the last poll; the store is not free. */
    double m_mpStoreNextPoll = 0.0;
    void mpJoinBridge(const std::string& localUrl);   // Game_CrossPlay.cpp
    void mpOpenCrossPlay(bool host);
    void mpBeginJoin(const std::string& address, const std::string& code);
    void mpLeave();
    /** Tear multiplayer down at exit. Defined where the types are complete. */
    void mpShutdown();
    void mpDrainEvents();
    void mpNote(const std::string& text, bool error = false);

    // ─── Announcement board (main menu) ───────────────────────────────────
    //
    // Fetched once per run from the account service. Empty means no board, and
    // that is what a player with no internet sees. What an announcement may
    // CONTAIN is decided in src/net/Announcements.h, which is the sealed part.
    void pumpAnnouncements();
    /**
     * Ask the board again, though it has already been asked this run.
     *
     * pumpAnnouncements() fetches ONCE per run on purpose -- a menu that polls
     * is a menu talking to a server for as long as it is left open. But that
     * makes the one person who changes the board the one person who cannot see
     * the change: post an announcement from the Admin screen, go back to the
     * menu, and it shows whatever the board held when the game started.
     */
    void announcementBoardChanged();
    std::vector<odnews::Item> liveAnnouncements() const;
    void runAnnouncementAction(const odnews::Button& b);
    void drawAnnouncementBoard(int x, int y, int w, int h, Vector2 mouse, bool click);
    std::vector<odnews::Item> m_announcements;
    int         m_announcementScroll = 0;
    std::string m_pendingJoinCode;

    // ─── Looking for a game (src/Game_Lfg.cpp) ────────────────────────────
    //
    // The same board as #looking-for-a-game on Discord, drawn in the game.
    // What a listing may CONTAIN is decided in src/net/Lfg.h; this is the
    // part that asks, holds and draws. No service and no internet both mean
    // an empty board, which is not an error worth showing anybody.
    // ── the mod directory, in the mod menu ──
    // Lists what has been published so a player can find a mod at all. It
    // never fetches a mod: every row offers a page to open. See net/ModDir.h.
    void modDirOpen();
    void modDirRefresh(bool force);
    void pumpModDir();
    void drawModDirectory(Vector2 mouse, bool click);

    void lfgOpenBoard();
    /** Ask the service, at most once every few seconds. `force` ignores that. */
    void lfgRefresh(bool force);
    void pumpLfg();
    /** Fill the draft from the lobby this player is hosting, if they are. */
    void lfgDraftFromLobby();
    void lfgSubmitDraft();
    void lfgCloseMine();
    void lfgSendReport(const std::string& id, const std::string& note);
    void lfgJoin(const odlfg::Listing& listing);
    void drawLfgCallToAction(int x, int y, int w, Vector2 mouse, bool click);

    /**
     * The one invitation to play with people, offered after a solo game.
     *
     * A sibling of the rating prompt and answered on the same terms: asked
     * once, "not now" means never, and nothing is asked of somebody who has
     * only just opened the game. See Game_Lfg.cpp for why this moment and no
     * other.
     */
    void offerMultiplayerAfterGame();
    void drawMpInvite();
    /** @return true when the pointer is over the invitation. */
    bool updateMpInvite();
    Rectangle mpInviteRect() const;
    Rectangle mpInviteGoRect() const;
    Rectangle mpInviteDismissRect() const;
    bool m_mpInviteOpen = false;

    std::vector<odlfg::Listing> m_lfgListings;
    odlfg::Draft m_lfgDraft;
    /// My own open listing's id, so the board offers to take it down.
    std::string m_lfgMineId;
    int         m_lfgScroll = 0;
    /// Posting came from the lobby, so go back there rather than to the board.
    bool        m_lfgPostFromLobby = false;
    /// Which tag the board is showing. See odlfg::Filter.
    odlfg::Filter m_lfgFilter = odlfg::Filter::All;
    /// Which row's report box is open, by id. Empty means none.
    std::string m_lfgReporting;
    std::string m_lfgReportNote;
    bool        m_lfgBusy = false;

    std::vector<odmoddir::Listing> m_modDirListings;
    bool        m_modDirPage = false;   ///< the mod menu is showing the directory
    bool        m_modDirBusy = false;
    int         m_modDirScroll = 0;
    std::string m_modDirNote;

    MpPage      m_mpPage = MpPage::Hub;
    std::string m_mpNote;
    bool        m_mpNoteError = false;
    float       m_mpNoteTimer = 0.0f;

    // Which text box has the keyboard. -1 is none.
    int         m_mpFocus = -1;
    std::string m_mpAddressField;
    std::string m_mpCodeField;
    std::string m_mpNameField;
    std::string m_mpPortField;
    /**
     * Seconds per turn, as typed.
     *
     * A text box rather than a preset list: on a live server the right interval
     * is whatever that group actually plays at -- 45 seconds for a quick game,
     * 20 minutes for a slow one -- and a fixed set of choices is always missing
     * the one somebody wants. Empty or 0 means long-form (no timer at all).
     */
    std::string m_mpTurnField;

    int         m_mpSelected = -1;      // index into the server book
    bool        m_mpBindAll = false;
    bool        m_mpListed = false;
    bool        m_mpFog = false;     // host screen: the new world has fog of war
    bool        m_mpAtrocities = false;   // host screen: the new world allows mass killing
    int         m_mpMaxPlayers = 8;

    /**
     * Seconds per turn, read from the text box.
     *
     * Derived rather than cached, because a cached copy is only as fresh as the
     * last time the tab holding that box happened to be drawn -- and a host who
     * never opened it would run the game on a stale value.
     */
    int mpTurnSeconds() const;
    /**
     * How the turn clock should be set for the game being hosted.
     *
     * Its own function so a test can ask what the host WOULD configure without
     * standing up a session: the `absent` half of it was never assigned at all,
     * so the AI played for missing players in every game while the lobby, the
     * welcome and every client's screen said their country would sit idle.
     */
    struct TurnRunnerConfig { uint32_t turnSeconds; int absentIsIdle; };
    TurnRunnerConfig mpTurnRunnerConfig() const;

    // --- what the host can configure ---
    int  m_mpAssignment = 1;    // NetAssignment: 0 host-assigns, 1 players pick
    int  m_mpLateJoin  = 1;     // NetLateJoin:  0 refuse, 1 spectate
    int  m_mpAbsent    = 0;     // NetAbsent:    0 AI plays, 1 idle
    /**
     * Whether players may talk to each other in this game. The HOST's switch.
     *
     * Not on the wire -- see LobbySettings::chat for why appending to
     * NetLobbyState would break every older client rather than be ignored by
     * them. A host with this off simply drops what arrives and tells that one
     * sender why.
     */
    bool m_mpChat      = true;
    int  m_mpStore     = 0;     // TurnStoreKind index; see mpStoreKind()
    bool m_mpAnonymous = false;
    bool m_mpDedicated = false;
    /// Host through the account service's relay rather than listening. Off by
    /// default on desktop (game traffic stays off Cloudflare unless the host
    /// asks; see docs/multiplayer-hosting.md), always on in a browser, which
    /// cannot listen. A dedicated server takes its config's `relay`.
#ifdef __EMSCRIPTEN__
    bool m_mpViaRelay = true;
#else
    bool m_mpViaRelay = false;
#endif
    /** Which page of host settings is showing: 0 basics, 1 rules, 2 turns. */
    int  m_mpSetupTab = 0;

    /**
     * The join screen makes the player acknowledge that the host will see
     * their IP. Reset per join, never remembered: it is the one thing about
     * joining that cannot be undone afterwards.
     */
    bool m_mpIpWarningAccepted = false;
    // Joined through the Mygrant bridge (cross-play), not an account: see Game_CrossPlay.
    bool m_mpBridgeJoin = false;

    /** Lobby has a Players tab showing who is human and who the AI plays. */
    bool m_mpPlayersTab = false;

    /** The country picker is open, covering the lobby. */
    bool m_mpPickingCountry = false;
    int  m_mpCountryScroll = 0;

    /**
     * Whether anyone outside this network can actually reach the game.
     *
     * A host cannot tell by looking. "It works on my machine" is exactly what a
     * LAN-only bind looks like from the host's chair, and the failure lands on
     * the players instead -- so the game checks rather than leaving them to
     * find out.
     */
    enum class MpReach : uint8_t { Unknown = 0, Testing, Reachable, Unreachable };
    MpReach     m_mpReach = MpReach::Unknown;
    std::string m_mpReachNote;
    float       m_mpReachTimer = 0.0f;
    class WebSocket* m_mpReachProbe = nullptr;

    /** What a host hands to players, as one block of text. */
    std::string mpInviteText() const;
    void mpBeginReachTest();
    void mpUpdateReachTest();

    /**
     * Start a tunnel automatically when hosting, if one is installed.
     *
     * On by default when a provider is available: the tunnel is the recommended
     * way to host, and a host who has already installed cloudflared has plainly
     * opted into it. It never installs or downloads anything -- see Tunnel.h.
     */
    /**
     * Continue a saved campaign instead of starting a new world.
     *
     * A network game played over weeks is the case the whole turn-delta design
     * was for, and it was unreachable until now: hosting could only ever begin
     * a fresh world from a map.
     */
    /** Start hosting was pressed with no turn timer; awaiting a second press. */
    /**
     * The player has agreed to the terms and privacy policy.
     *
     * Asked once, before the first sign-in, and remembered -- agreeing is a
     * decision about the service, not about this launch of the game.
     */
    bool m_accountAgreed = false;
    bool m_mpConfirmSlow = false;
    /** Start game was pressed while somebody was still choosing. */
    bool m_mpConfirmStart = false;
    /** Scroll offset for the lobby roster. */
    int  m_mpRosterScroll = 0;
    /** Console: scroll, and which row is armed for a kick/ban. */
    int  m_mpConsoleScroll = 0;
    std::string m_mpArmedBan;
    /** Which spectator and which free country the console is offering. */
    int m_mpSeatWho = 0;
    int m_mpSeatWhich = 0;
    /**
     * Everyone goes back to the lobby once this turn resolves.
     *
     * Set during a turn, acted on after it -- stopping mid-turn would throw
     * away orders people had already given.
     */
    bool m_mpReturnAfterTurn = false;
    bool m_mpResume = false;
    /** Search box for the map list, and scroll offsets for both lists. */
    std::string m_mpMapSearch;
    int m_mpMapScroll = 0;
    int m_mpSaveScroll = 0;
    /** Index of the save awaiting a confirmed delete, or -1. */
    int m_mpSaveDeleting = -1;
    int  m_mpSaveIndex = 0;
    std::vector<std::string> m_mpSavePaths;   // full paths, saves/multiplayer
    std::vector<std::string> m_mpSaveNames;   // what the host sees
    void mpRefreshSaves();
    /** Write the current seating beside the save, for the next session. */
    void mpSaveSeats();

    // ── A CAMPAIGN THAT OUTLIVES THE PROCESS ──
    //
    // Everything below is what a host needs to stop and start again without
    // the players noticing more than a reconnect. See HostBook.h for what is
    // written, and TurnClock.h for why the deadline is wall-clock time.

    /** The open turn's deadline, Unix epoch ms. 0 when none is open or untimed. */
    int64_t  m_mpTurnDeadlineEpochMs = 0;
    /** A deadline read back from the book, used once by the turn it belongs to. */
    int64_t  m_mpResumeDeadlineMs = 0;
    uint32_t m_mpResumeTurn = 0;
    /** Submissions read back from `.odorders`, applied once that turn opens. */
    std::unique_ptr<PendingOrdersBook> m_mpResumeOrders;
    /** Resolve on a daily grid: minutes after midnight UTC, or -1 for none. */
    int      m_mpTurnAnchor = -1;
    /** How long a turn that ran out while the host was down gets on resume. */
    int64_t  m_mpResumeGraceMs = 120000;
    /** The code this campaign had, to ask the account service for it again. */
    std::string m_mpReopenCode;
    /**
     * Load map rasters straight into compact form (ProvinceMap::compact,
     * LandSeaMap mask only). Set by the dedicated server, which never draws;
     * NOT by training, whose screenshots read the full image.
     */
    bool     m_compactRaster = false;
    /** Something worth backing up changed since the last checkpoint. */
    bool     m_mpCheckpointDirty = false;
    /** The world is already loaded (a dedicated server loads its own). */
    bool     m_mpWorldPreloaded = false;
    /** Restarting mid-game goes straight back into the game, not the lobby. */
    bool     m_mpResumeIntoGame = false;
    /** A voice or community link the host offers players; empty for none. */
    std::string m_mpVoiceLink;
    /** What the clients were last told about the voice link. */
    std::string m_mpVoiceLinkSent;
    /** Restore seats, bans and settings from the book; then, maybe, the game. */
    void mpHostWorldReady();

    // ── Mail across the network (Game_Mail.cpp, "The post, in multiplayer") ──
    /** Host: tell players the voice link, and whether the host's model answers. */
    void mpRefreshSessionInfo();
    std::string m_mpSessionInfoSent;
    /** Host: a player's letter arrived; file it under the seat they hold. */
    void mpHostTakeMail(uint16_t peerId, const NetMail& m);
    /** Host: a player's country's whole correspondence, after a snapshot. */
    void mpSendMailHistory(uint16_t peerId);
    /** Host: letters that arrived on `turn` for countries people hold, to them. */
    void mpPostMailToPlayers(int turn);
    /** Client: tell the host about a letter of ours (NetMail::Op as int). */
    void mpClientMail(int op, const mail::Message& m);
    /** Client: a letter the host sent us. */
    void mpClientTakeMail(const NetMail& m);
    /** Countries a person holds in this game, the local player's included. */
    std::set<int> mpHumanCountries() const;
    /**
     * Host: "<psid>\x1f<their id>" -> the id of that letter in the host's box.
     * A player names their letters by their own ids; the host keeps its own,
     * so an edit or a tear-up finds the right one and nobody else's.
     */
    std::unordered_map<std::string, int> m_mpMailIds;
    /// Host: the reverse, so a history sent back uses the ids the player knows.
    std::unordered_map<int, int> m_mpMailTheirId;
    /// Client: whether the host's language model answers, and its mail policy.
    bool    m_mpHostLlm = false;
    uint8_t m_mpHostMailPolicy = 3;
    /// Server: when finished advisor replies were last gathered mid-turn.
    double  m_llmCollectedAt = 0.0;
    /**
     * Host: the post, in its own file beside the save (<save>.odmail).
     *
     * state.json is written once a turn, BEFORE that turn's letters are
     * delivered and answered, and a server's clean stop does not rewrite it --
     * so every letter written, delivered or answered since the last turn was
     * in memory only, and a restart (which a free host does whenever it likes)
     * emptied every mailbox. Written within seconds of any change and on
     * shutdown; read back on resume, over what state.json had.
     */
    void mpSaveMailIfChanged(bool now = false);
    void mpLoadMail();
    std::string m_mpMailWritten;
    double      m_mpMailSavedAt = 0.0;
    /** Start the game and send everybody the world. */
    bool mpHostStartGame(bool force, std::string& why);
    /** Write the open turn's submissions beside the save. */
    void mpSavePendingOrders();
    /**
     * The host declaring its own orders finished.
     *
     * The host plays too, and its orders are already in this world -- but the
     * lobby did not know that, so the host sat in missingSubmissions forever
     * and a game with no turn timer could never resolve at all.
     */
    void mpHostReady();
    /**
     * Each player's own deadline for this turn, host-side.
     *
     * Not one shared clock: somebody who joins mid-turn has not had the same
     * time as everyone else, and treating them as late the moment they arrive
     * is how a latecomer loses a turn they never got to play. Kept off the
     * wire -- the host is the only machine that decides anything from it.
     */
    std::unordered_map<uint16_t, long long> m_mpDeadlineMs;
    /** Milliseconds this player has left, or -1 when there is no timer. */
    long long mpDeadlineLeft(uint16_t peerId, long long nowMs) const;
    /**
     * When this turn runs out, on a CLIENT's own clock.
     *
     * The host sends how long is left, not a wall-clock time: the two machines
     * do not agree on what time it is, and a shared absolute instant would be
     * wrong by whatever their clocks differ by. Anchored on arrival instead.
     * 0 means no timer.
     */
    long long m_mpTurnEndsAtMs = 0;
    /** Take back "ready". Works for host and client alike. */
    void mpUnready();
    /** Whether this player has already declared for this turn. */
    bool mpAmReady() const;
    /** Resolve now, without waiting for the stragglers. Host only. */
    void mpForceResolve();
    /** Who the turn is waiting on, drawn above the Ready button. */
    void drawMpTurnPanel(int x, int bottomY);
    /** The host's server console: what this server is, and who is on it. */
    void drawMpHostConsole(int x, int top);

    bool m_mpUseTunnel = true;
    int  m_mpTunnelChoice = 0;      // index into the available providers
    class Tunnel* m_mpTunnel = nullptr;
    /** Fetches cloudflared on request. See the safeguards in Tunnel.h. */
    class TunnelInstaller* m_mpTunnelInstaller = nullptr;
    std::string mpToolsDir() const;

    class NetHost*    m_netHost = nullptr;
    class NetSession* m_netSession = nullptr;

    /**
     * Mod messages waiting to be read, across every mod.
     *
     * One queue rather than one per mod: a mod that is loaded but never calls
     * net_recv would otherwise own a queue nothing drains, and this way the
     * bound is on the game, not on however many mods are installed.
     */
    std::deque<NetModMsg> m_mpModInbox;
    class ServerBook* m_serverBook = nullptr;

    // Registering a server credential is one blocking HTTPS call, so it runs
    // off the render thread. Doing it inline froze the game for as long as the
    // request took -- on the click that is supposed to start the game.
    enum class MpRegister : uint8_t { Idle = 0, Working, Done, Failed };
    std::thread              m_mpRegisterThread;
    /// Said once per host attempt: an open that failed after open() returned.
    bool                     m_mpOpenFailed = false;
    std::atomic<MpRegister>  m_mpRegisterState{MpRegister::Idle};
    std::string              m_mpRegisterResult;   // guarded by m_mpRegisterMutex
    std::string              m_mpRegisterError;
    std::mutex               m_mpRegisterMutex;
    bool                     m_mpHostAfterRegister = false;

    // --- Mods (Gearbox). See src/Game_Mods.cpp and docs/modding.md ---
    void initModSystem();
    void updateModsMenu();
    void drawModsMenu();
    void drawModAdvanced();
    void drawModDeleteConfirm();
    void drawModAiWarning();
    void drawModReloadingOverlay();
    void drawModPanels();
    void clearModThumbnails();

    // Backing for the GameState.Read capability. Kept as plain accessors so the
    // mod layer never sees a game header. Public because the bridge that
    // implements ModGameAccess lives outside the class.
public:
    int         modTurnNumber() const;

    // ── Gearbox 1.1 backing ──────────────────────────────────────────────────
    //
    // Same rule as the block below: plain accessors, so the mod layer never
    // sees a game header and a mod never holds a pointer into game state.
    // Ship and army handles are indices into the live containers, checked on
    // every call, because a mod that cached a NavyShip* would be reading freed
    // memory the turn something sank.
    int         modShipCount() const;
    bool        modShipExists(int sid) const;
    int         modShipOwner(int sid) const;
    std::string modShipType(int sid) const;
    double      modShipLon(int sid) const;
    double      modShipLat(int sid) const;
    int         modShipHealth(int sid) const;
    int         modShipCrew(int sid) const;
    double      modShipRange(int sid) const;
    int         modArmyStackCount(int pid) const;
    int         modArmyStackOwner(int pid, int index) const;
    long long   modArmyStackSize(int pid, int index) const;
    long long   modCountryArmy(int cid) const;
    int         modProvinceFortification(int pid) const;
    int         modProvincePortLevel(int pid) const;
    bool        modOrderArmyMove(int fromPid, int toPid, int pct);
    bool        modOrderShipMove(int sid, double lon, double lat);
    bool        modOrderShipEngage(int sid, int targetSid);
    bool        modOrderShipBombard(int sid, int pid, const std::string& ammo);
    int         modResearchNodeCount() const;
    std::string modResearchNodeId(int index) const;
    std::string modResearchNodeName(int index) const;
    std::string modResearchNodeCategory(int index) const;
    int         modResearchNodeCost(int index) const;
    bool        modCountryHasResearched(int cid, const std::string& nodeId) const;
    double      modCountryResearchFunding(int cid) const;
    bool        modSetCountryResearchFunding(int cid, double value);
    double      modCountryCompassEcon(int cid) const;
    double      modCountryCompassSocial(int cid) const;
    double      modProvinceUnrest(int pid) const;
    int         modPolicyCount() const;
    std::string modPolicyId(int index) const;
    std::string modPolicyName(int index) const;
    bool        modCountryHasPolicy(int cid, const std::string& policyId) const;
    bool        modSetCountryPolicy(int cid, const std::string& policyId, bool on);

    // ── mapeditor (ABI 1.1) ──────────────────────────────────────────────────
    // Null anywhere but the editor screen. The gate every modEditor* call uses.
    class MapEditor* modEditorOrNull() const;
    const struct MapEditor::EditorProvinceData* modEditorProv(int pid) const;
    struct MapEditor::EditorProvinceData* modEditorProvMut(int pid);
    bool        modEditorActive() const;
    int         modEditorProvinceCount() const;
    int         modEditorProvinceAt(int index) const;
    long long   modEditorProvincePopulation(int pid) const;
    int         modEditorProvinceIndustryLevel(int pid) const;
    int         modEditorProvinceFortification(int pid) const;
    int         modEditorProvincePortLevel(int pid) const;
    double      modEditorProvinceResource(int pid, const std::string& which) const;
    double      modEditorProvinceCompassEcon(int pid) const;
    double      modEditorProvinceCompassSocial(int pid) const;
    bool        modEditorSetProvincePopulation(int pid, long long v);
    bool        modEditorSetProvinceIndustryLevel(int pid, int v);
    bool        modEditorSetProvinceFortification(int pid, int v);
    bool        modEditorSetProvincePortLevel(int pid, int v);
    bool        modEditorSetProvinceResource(int pid, const std::string& which, double v);
    bool        modEditorSetProvinceCompass(int pid, double econ, double social);
    std::string modEditorMapName() const;
    bool        modEditorSetMapName(const std::string& n);
    bool        modEditorSetAuthor(const std::string& a);
    bool        modEditorSetLicense(const std::string& l);

    // ── net (ABI 1.1) ────────────────────────────────────────────────────────
    /** Push the current network role into ModHostContext and ModManager. */
    void        syncModNetContext();
    bool        modNetIsMultiplayer() const;
    bool        modNetIsAuthoritative() const;
    int         modNetPeerAt(int index) const;
    std::string modNetPeerName(int index) const;
    int         modNetMaxMessageBytes() const;

    // ── neural (ABI 1.1) ─────────────────────────────────────────────────────
    int         modNeuralModuleCount() const;
    std::string modNeuralModuleName(int m) const;
    int         modNeuralActionCount(int m) const;
    std::string modNeuralActionName(int m, int a) const;
    bool        modNeuralCountryIsAI(int cid) const;
    long long   modNeuralUpdateCount() const;
    bool        modNeuralModelLoaded() const;
    std::string modAiVersion() const;
    int         modAiArch() const;
    int         modCountryStance(int cid) const;
    std::string modStanceName(int index) const;
    int         modStanceCount() const;
    int         modProvinceMinorityCount(int pid) const;
    std::string modProvinceMinorityName(int pid, int index) const;
    double      modProvinceMinorityShare(int pid, int index) const;
    // ── ABI 1.3: who governs ──
    //
    // Every one of these answers 0 / empty / -1 when the party rules are off,
    // which is the default. That is a real answer and not an error: a mod is
    // told "this world has no party politics" and can say so, rather than
    // being handed a plausible-looking legislature that does not exist.
    int         modCountryPartyCount(int cid) const;
    std::string modCountryPartyName(int cid, int index) const;
    std::string modCountryPartyShortName(int cid, int index) const;
    double      modCountryPartySupport(int cid, int index) const;
    double      modCountryPartyCompassEcon(int cid, int index) const;
    double      modCountryPartyCompassSocial(int cid, int index) const;
    int         modCountryPartyIsHistorical(int cid, int index) const;
    int         modCountryRulingParty(int cid) const;
    double      modCountryIncomeGross(int cid) const;
    double      modCountryIncomeNet(int cid) const;
    double      modCountryArmyUpkeep(int cid) const;
    double      modCountryNavyUpkeep(int cid) const;
    bool        modCountryIsBankrupt(int cid) const;
    int         modProvinceIndustryLevel(int pid) const;
    std::string modProvinceIndustrySpecialization(int pid) const;
    double      modProvinceResource(int pid, const std::string& which) const;
    bool        modSetProvinceIndustryLevel(int pid, int level);
    // ── ABI 1.2: districts, publication, the books, the army by kind ──
    /// Bounds-checked district lookup shared by the ABI 1.2 readers.
    const District* modDistrictAt(int cid, int index);
    int         modCountryDistrictCount(int cid);
    std::string modCountryDistrictName(int cid, int index);
    int         modCountryDistrictShare(int cid, int index);
    int         modCountryDistrictProvinceCount(int cid, int index);
    int         modCountryDistrictProvince(int cid, int index, int n);
    int         modCountryDistrictLawCount(int cid, int index);
    std::string modCountryDistrictLaw(int cid, int index, int n);
    int         modDistrictLawCount() const;
    std::string modDistrictLawId(int index) const;
    std::string modDistrictLawName(int index) const;
    bool        modCountryDiscloses(int cid, int field) const;
    bool        modSetCountryDistrictShare(int cid, int index, int pct);
    bool        modSetCountryDistrictLaw(int cid, int index, const std::string& lawId, bool on);
    bool        modSetCountryDisclosure(int cid, int field, bool on);
    double      modCountryExpenses(int cid) const;
    double      modCountryNationalValue(int cid) const;
    long long   modCountryPopulation(int cid) const;
    int         modTroopTypeCount() const;
    std::string modTroopTypeId(int index) const;
    long long   modCountryArmyOfType(int cid, const std::string& type) const;
    long long   modProvinceTroopsOfType(int pid, int cid, const std::string& type) const;
    int         modCountryResearchGroups(int cid) const;
    bool        modSetCountryResearchGroups(int cid, int groups);
    bool        modProvinceIsCoastal(int pid) const;
    bool        modSeaRouteExists(double lon1, double lat1, double lon2, double lat2) const;
    bool        modPointIsLand(double lon, double lat) const;

    const std::vector<int>& modCountryIds() const;
    bool        modCountryExists(int cid) const;
    std::string modCountryName(int cid) const;
    double      modCountryTreasury(int cid) const;
    int         modCountryProvinceCount(int cid) const;
    long long   modProvincePopulation(int pid) const;
    int         modProvinceOwner(int pid) const;
    // Monuments, for the same reason and through the same door: the mod layer
    // never sees a game header, so these forward to the accessors in
    // src/Game_Monuments.cpp rather than exposing m_monuments.
    int         modProvinceMonument(int pid) const;
    int         modProvinceMonumentLevel(int pid) const;
    bool        modProvinceMonumentActive(int pid) const;
    // Fog of war, same door again (src/Game_Fog.cpp answers). Every read
    // reports "visible" in a world without fog, because the accessors below
    // already do -- so a mod written for fog needs no branch for its absence.
    bool        modFogEnabled() const;
    bool        modFogCountrySees(int cid) const;
    bool        modFogProvinceVisible(int cid, int pid) const;
    int         modFogProvinceSeenTurn(int cid, int pid) const;
    int         modFogKnownOwner(int cid, int pid) const;
    bool        modFogPointVisible(int cid, double x, double y) const;
    bool        modFogShipVisible(int cid, int ship) const;
    long long   modFogIntelGarrison(int cid, int pid) const;
    long long   modFogIntelPopulation(int cid, int pid) const;
    int         modFogIntelIndustry(int cid, int pid) const;
    int         modFogIntelFort(int cid, int pid) const;
    int         modFogIntelPort(int cid, int pid) const;
    int         modFogGrantCount(int cid) const;
    bool        modFogAddSight(int cid, double x, double y, double radius);
    bool        modFogRevealProvince(int cid, int pid);
    int         modFogClearGrants(int cid);

    // ── ABI 1.4: monuments, sector taxes, goods, directed factories,
    // nationalisation, battles ──
    //
    // EVERY WRITE HERE CALLS THE RULE THE PLAYER'S OWN CLICK CALLS --
    // buildMonument, setSpecTaxPct, setProvinceOutput, nationalise -- and takes
    // the country explicitly. Several of those rules read "-1" as "the local
    // player"; these refuse any id that is not a real country first, so a mod
    // can never act as whoever happens to be sitting at this machine.
    bool        modCanBuildMonument(int cid, int pid, int kind) const;
    int         modCountryMonumentSlotsUsed(int cid) const;
    double      modCountryMonumentUpkeep(int cid) const;
    double      modCountryMonumentNextSlotCost(int cid) const;
    bool        modBuildMonument(int cid, int pid, int kind);
    bool        modUpgradeMonument(int cid, int pid);
    bool        modDismantleMonument(int cid, int pid);
    bool        modSetMonumentActive(int cid, int pid, bool on);
    bool        modMoveMonument(int cid, int fromPid, int toPid);
    double      modCountrySectorTax(int cid, const std::string& res) const;
    double      modCountrySectorTaxTarget(int cid, const std::string& res) const;
    double      modCountrySectorTaxRoom(int cid) const;
    double      modCountrySectorSubsidyRoom(int cid) const;
    bool        modSetCountrySectorTax(int cid, const std::string& res, double pct);
    bool        modGoodsEconomyOn() const;
    double      modCountryGoodStock(int cid, int good) const;
    double      modCountryRawStock(int cid, int raw) const;
    double      modCountryGoodDemand(int cid, int good) const;
    double      modCountryGoodShortfall(int cid, int good) const;
    double      modCountryLivingStandards(int cid) const;
    int         modProvinceOutput(int pid) const;
    bool        modProvinceOutputDirected(int pid) const;
    int         modCountryDirectableFactories(int cid) const;
    int         modCountryDirectedFactories(int cid) const;
    int         modCountryAutoSellPct(int cid) const;
    bool        modSetProvinceOutput(int cid, int pid, int good);
    bool        modCountryNationalised(int cid, const std::string& res) const;
    int         modCountryNationalisationCap(int cid) const;
    bool        modSetCountryNationalised(int cid, const std::string& res, bool on);
    long long   modProvinceCombatWidth(int pid) const;
    int         modProvinceBattleAttacker(int pid) const;

    // Backing for the Map capability. Geometry only, and read-only: adjacency
    // and centres are already computed at load (m_provinceNeighbors,
    // m_provinceCenters), so none of this costs anything to expose.
    int         modMapWidth() const;
    int         modMapHeight() const;
    const std::vector<int>& modProvinceIds() const;
    std::string modProvinceName(int pid) const;
    bool        modProvinceExists(int pid) const;
    float       modProvinceCenterX(int pid) const;
    float       modProvinceCenterY(int pid) const;
    bool        modProvinceIsLand(int pid) const;
    int         modProvinceNeighborCount(int pid) const;
    int         modProvinceNeighborAt(int pid, int index) const;

    // Backing for the Diplomacy capability. Relations are stored by isoA3, so
    // these take country ids and do the lookup, keeping the mod layer free of
    // the game's keying.
    bool        modAtWar(int a, int b) const;
    bool        modAllied(int a, int b) const;
    bool        modNonAggression(int a, int b) const;
    bool        modGuaranteed(int a, int b) const;
    // Proposes, rather than performs: routed through declareWar so guarantee
    // chains and every other consequence happen exactly as they would for any
    // other actor. Returns false when the game refuses it.
    bool        modProposeWar(int attacker, int defender);
    bool        modProposeTreaty(int a, int b, const std::string& action);
    bool        modProposeDeal(int a, int b, bool trade, const std::string& termsJson);
    bool        modCountryClaimsProvince(int cid, int pid) const;
    bool        modSetCountryClaim(int cid, int pid, bool on);
    bool        modOrderWithdraw(int cid, int pid);

    // ABI 1.7, Military: the budget, hull wear, and the air force. Each write
    // goes through the function the player's own control calls, so it is
    // validated, priced and (on a multiplayer client) sent to the host the
    // same way. Branches are odmil::Branch, kinds odair::Kind, roles
    // odair::Role, missions odair::MissionType -- the abi.json enums mirror them.
    int         modCountryMilitaryBudget(int cid, int branch) const;   // per-mille, 0 = unknown
    double      modCountryMilitaryBill(int cid, int branch) const;
    bool        modSetCountryMilitaryBudget(int cid, int branch, int permille);
    int         modShipWear(int sid) const;
    int         modProvinceAirStructure(int pid) const;
    int         modProvinceAirLevel(int pid) const;
    int         modProvinceAirDamage(int pid) const;                   // per-mille
    int         modProvinceAircraft(int pid) const;
    long long   modCountryAircraft(int cid) const;
    bool        modBuildAirStructure(int cid, int pid, int kind);
    int         modOrderAircraft(int cid, int role, int pid, int qty); // order id, 0 = refused
    int         modOrderAirMission(int cid, int type, int basePid, int targetPid); // mission id, 0 = refused
    // ABI 1.8
    bool        modOrderRecruit(int cid, int pid, const std::string& type, int count);
    int         modCountryTerritoryLost(int cid) const;   // per-mille
    // ABI 1.8, the army changes of Dec 2026: kinds' stats and unlocks, a move
    // of one kind, the attack forecast, and last turn's battles.
    double      modTroopTypeStat(const std::string& type, int stat) const;
    bool        modCountryTroopTypeUnlocked(int cid, const std::string& type) const;
    bool        modOrderArmyMoveKind(int fromPid, int toPid, int pct, const std::string& type);
    long long   modForecastAssault(int cid, int fromPid, int toPid, int pct, int what) const;
    int         modBattleCount() const;
    long long   modBattleField(int index, int field) const;

    // Backing for GameState.Write. Every one of these goes through the same
    // code the game itself uses, so a mod cannot reach a state the game could
    // not; each validates and returns false rather than trapping.
    void        installModBridges();
    /** Move arrived mod messages into m_mpModInbox, for the Net module. */
    void        mpDrainModMessages();
    /** Free sounds a mod started; empty id means every mod's. */
    void        unloadModSounds(const std::string& modId = std::string());
    /** Once a frame: refresh the mixer's gains and reap finished voices. */
    void        pumpModAudio();
    bool        modSetCountryTreasury(int cid, double value);
    bool        modAddCountryTreasury(int cid, double delta);
    bool        modSetProvinceOwner(int pid, int toCid);
    bool        modSetProvincePopulation(int pid, long long value);
    // Map.Write: a mod reshapes the map through the SAME engine ops the script
    // verbs use, so there is one implementation behind both. Return pixels moved.
    int         modMorphProvince(int pid, const std::string& svgPath, int mode);
    int         modTerrainEdit(const std::string& svgPath, bool toLand);

    // Backing for the Neural capability. OBSERVE ONLY: there is deliberately
    // no path here that can write to the model or to training state.
    int         modNeuralFeatureCount() const;
    int         modNeuralFeatures(int cid, float* out, int cap) const;
    int         modNeuralRewardCount() const;
    double      modNeuralRewardMean(int index) const;
private:
    const std::string* modIsoFor(int cid) const;
    bool        modRelationFlag(int a, int b, int which) const;
public:
private:
    // Dense, stable id list for the Map capability, built on demand because
    // m_provinces is an unordered_map and a mod needs a fixed iteration order.
    mutable std::vector<int> m_modProvinceIds;
public:

    int   m_modIndex = 0;
    int   m_modScroll = 0;
    int   m_modAdvancedFor = -1;      // index whose Advanced panel is open
    // Reset when the mod menu is left, so each visit checks for updates
    // once rather than every frame.
    bool  m_modUpdatesAsked = false;
    bool  m_updatePanel = false;      // the game-update panel is open
    bool  m_noSoundPanel = false;     // "no sound system could be loaded" is open
    bool  m_noSoundAsked = false;     // checked once per session
    void  drawNoSoundPanel();
    bool  noSoundPanelClick(Vector2 mouse);
    bool  m_gameUpdateAsked = false;  // the check has been started this session
    int   m_modDeleteFor = -1;
    int   m_modAiWarnFor = -1;        // index awaiting the AI-learning interlock
    bool  m_modReloading = false;
    int   m_modReloadFrames = 0;
    std::string m_modFeedback;
    float m_modFeedbackTimer = 0.0f;
    std::unordered_map<std::string, Texture2D> m_modThumbs;

    // Caches for the read capability, rebuilt when the turn changes.
    mutable std::vector<int> m_modCountryIds;
    mutable int m_modCountryIdsTurn = -1;
    mutable std::unordered_map<int, int> m_modProvCounts;
    std::vector<CreditEntry> m_credits;
    float m_creditsScroll = 0.0f;
    float m_creditsSpeed = 60.0f;
    bool m_creditsLoaded = false;

    // Save / unsaved changes
    std::string m_currentSavePath;
    int m_turnCount = 0;
    bool m_unsavedChanges = false;
    bool m_showUnsavedWarning = false;
    bool m_quitSaveFailed = false;       // that dialog's save did not work: say so, stay in the game
    int m_unsavedChoice = 0;  // 0=Save&Quit, 1=Quit anyway, 2=Cancel
    bool m_autoCreatedSave = false;
    std::string m_saveFeedback;
    float m_saveFeedbackTimer = 0;

    bool trySaveGame();
    void trackChange();
    void drawUnsavedWarning();

    std::vector<MapEntry> m_mapEntries;
    int m_mapTabIndex = 0;        // 0=Standard, 1=Custom
    int m_mapIndex = 0;
    int m_mapScroll = 0;
    bool m_showMapDeleteConfirm = false;
    int m_mapDeleteIndex = -1;
    // Map info popup
    bool m_showMapInfoPopup = false;
    int m_mapInfoIndex = -1;

    // ─── Greater Diplomacy translation layer (Experimental) ───
    //
    // Three dialogs in sequence, and the order is the point: the warning is
    // never skipped, and nothing is written until after a destination has been
    // chosen. See Game_Gdtl.h and drawGdtlDialogs().
    enum class GdtlStage { None, Warning, Destination, Result };
    GdtlStage m_gdtlStage = GdtlStage::None;
    int m_gdtlMapIndex = -1;              // which map is being translated
    // Installations found by the last search. Empty and m_gdtlSearched false
    // means no search has been run -- the game has not looked at the disk.
    std::vector<std::string> m_gdtlFound;
    bool m_gdtlSearched = false;
    bool m_gdtlOk = false;
    std::string m_gdtlMessage;
    std::vector<std::string> m_gdtlNotes;
    int m_gdtlNotesScroll = 0;

    void drawGdtlDialogs();               // returns via m_gdtlStage
    void gdtlTranslateTo(const std::string& destDir);
    void gdtlDownloadInBrowser();
    void gdtlImportFromGd5();

    // The Unciv crossing. A separate pair rather than a flag on the GD5 ones:
    // a Unciv map is one FILE where a GD5 map is a directory, so the
    // "something is already there" check, the chooser and the destination all
    // differ, and threading a target enum through the GD5 path would have made
    // every one of them conditional.
    void gdtlTranslateToUnciv();
    void gdtlImportFromUnciv();
    std::vector<Notification> m_notifications;
    void addNotification(const std::string& msg, Color color = WHITE, float duration = 6.0f);
    void updateNotifications();
    /// Economy, politics, research, claims or monuments covering the map.
    /// Notifications wait while one is open; see updateNotifications.
    bool fullScreenViewOpen() const;

    std::vector<PopupEntry> m_popupQueue;
    // Ceasefire popup: whether the itemised terms panel is expanded. Reset
    // whenever a popup is dismissed so the next one starts collapsed.
    bool m_popupShowTerms = false;
    /**
     * The reason the player will give if they reject the popup in front of them.
     *
     * Cycled with the button on the popup, reset when a popup is dismissed.
     * REFUSE_NONE — say nothing — is the default and the first option, because
     * declining to explain yourself is a move rather than an omission, and it
     * is the one a player who does not care about this system will use without
     * noticing it exists.
     *
     * The player picks from the WHOLE list, exactly as the AI does. Nothing is
     * hidden and nothing is greyed out: you may claim to be at war while at
     * peace, and the country you say it to can look at the map. See
     * Game::refusalIsContradicted, which is what the AI uses to avoid doing
     * that to itself.
     */
    int m_popupRefusalReason = REFUSE_NONE;
    /**
     * What the player will announce if they declare war on whoever's panel is
     * open. Cycled on the diplomacy panel; WAR_GOAL_NONE by default.
     *
     * Sticky rather than reset per target on purpose -- a player running a
     * campaign of "border security" wars should set it once, and one who never
     * touches it declares in silence forever, which is exactly what the game
     * did before this existed.
     */
    int m_declareWarGoal = WAR_GOAL_NONE;
    void pushPopup(PopupType type, const std::string& title, const std::string& message,
                    int countryId = 0, const std::string& action = "",
                    const std::string& sourceIso = "", const std::string& targetIso = "");
    void drawPopup();
    void updatePopup();

    // Plays the open sound for the popup that has just reached the FRONT of the
    // queue, which is the only one on screen. Queueing used to play it, so a
    // turn that produced several popups played them all at once and then showed
    // each one silently. See PopupEntry::id.
    void announceFrontPopup();
    unsigned long long m_popupNextId = 0;      // stamps each queued popup
    unsigned long long m_popupAnnouncedId = 0; // the one already chimed for

    // License popup
    bool m_showLicensePopup = false;
    int m_licenseEntryIndex = -1;
    int m_licenseScroll = 0;
    std::string m_cachedLicenseText;

    // Scripts detection from loaded .odmap
    bool m_loadedMapHasScripts = false;

    // Map import state
    std::string m_importPath;
    std::string m_importName;
    bool m_showImportNameDialog = false;
    void executeMapImport();

    // New world name dialog
    std::string m_newWorldName;
    std::string m_newWorldMapPath;
    bool m_showNewWorldDialog = false;
    // Fog of war for the world the name dialog is about to create. Handed to
    // m_newWorldFog only when Start is pressed, so a cancelled dialog arms nothing.
    bool m_newWorldDialogFog = false;

    // World rename dialog
    std::string m_renameWorldOldName;
    std::string m_renameWorldNewName;
    int m_renameWorldIndex = -1;
    bool m_showRenameDialog = false;

    void loadMapEntries();
    void clearThumbCache();
    Texture2D getThumbTexture(const std::string& path);
    Texture2D getThumbTextureFromODM(const std::string& odmPath);
    std::unordered_map<std::string, Texture2D> m_thumbCache;
    void drawMapBrowser();
    void updateMapBrowser();

    // File browser (save world browsing + .odmap import)
    int m_fileIndex = 0;
    int m_fileScroll = 0;
    std::vector<std::string> m_fileItems;
    bool m_browsingSaves = false;
    void drawFileBrowser();
    void updateFileBrowser();

    std::vector<SaveWorldInfo> m_worldInfos;
    bool m_showDeleteConfirm = false;
    int m_deleteWorldIndex = -1;
    bool m_showWorldSettings = false;
    int m_worldSettingsIndex = -1;
    void drawWorldBrowser();
    void updateWorldBrowser();
    /// Order m_worldInfos for the Load World browser: pinned first, then by
    /// m_config.saveSortMode. Keeps m_fileIndex on the same file across a
    /// re-sort by matching on filename.
    void sortWorldInfos();
    /// Flip the pinned state of a save and persist it to config.
    void toggleWorldPinned(int index);
    /// A small stylised flame, centred on (cx, cy), roughly `size` px tall.
    /// Marks campaign saves in the browser and the Campaigns screen title.
    void drawFlameIcon(float cx, float cy, float size);

    /**
     * Where the pointer is, whoever is holding it.
     *
     * The single place the game asks -- which is why the controller's virtual
     * cursor is injected here rather than in nineteen screens. odPad::active()
     * is false the moment a real mouse moves, so a desktop player never notices
     * this exists.
     */
    Vector2 getMouse() const {
        // Touch first: on Android raylib's own mouse follows the finger, so
        // asking it would return the contact point rather than the cursor the
        // player is actually aiming with. See Touch.h.
        // Divided by the UI scale: the pointer arrives in PHYSICAL pixels and
        // every screen now hit-tests in the LOGICAL space odUi magnifies from.
        // Without this the cursor lands 1.5x away from whatever it is over.
        const float u = odUi::scale();
        Vector2 p = odTouch::active() ? odPointerIn(odTouch::cursor(), m_dpiScale, u)
                  : odPad::active()   ? odPointerIn(odPad::cursor(), m_dpiScale, u)
                                      : odPointerIn(GetMousePosition(), m_dpiScale, u);
        // Relative to the menu part whose input is running, if a theme moved
        // it (MenuInputScope); the window's origin otherwise.
        p.x -= m_inputOrigin.x;
        p.y -= m_inputOrigin.y;
        return p;
    }
    /** Set by MenuInputScope while a moved menu part takes its input. */
    Vector2 m_inputOrigin{0, 0};

    // REWORK_PLAN.md item 4: the extracted gameplay state. Declared first so the
    // reference-alias members that forward into it (below, and more over time)
    // are initialised after it. See src/sim/WorldState.h.
    sim::WorldState m_world;
    LandSeaMap m_landSea;
    ProvinceMap m_provinces;
    // Moved into m_world (REWORK_PLAN item 4); reference-alias, call sites unchanged.
    CountryMap& m_countries = m_world.countries;
    MapRenderer* m_renderer = nullptr;
    Texture2D m_politicalTex{};
    // A source rectangle in MAP pixels, scaled to m_politicalTex's own pixels.
    // The political texture is sized to the province index, which is halved
    // whenever the GL texture cap is below the map width (always on web, on
    // low-end mobile GPUs). Panels that crop it with map-pixel rectangles then
    // sample past the edge, and since the texture repeats, the world restarts
    // mid-panel with a hard vertical seam. Every panel crop goes through this.
    Rectangle polSrc(Rectangle mapPx) const {
        const int mw = m_provinces.getWidth();
        const float k = (mw > 0 && m_politicalTex.width > 0)
                            ? (float)m_politicalTex.width / (float)mw : 1.0f;
        return {mapPx.x * k, mapPx.y * k, mapPx.width * k, mapPx.height * k};
    }
    int m_screenW = 1600;
    int m_screenH = 900;
    /**
     * How many DRAWING units there are per unit the pointer reports.
     *
     * NOT the display's content scale, which is what this used to be set from
     * and what makes it wrong the moment high-DPI rendering is switched on. On
     * macOS the cursor arrives in the same logical space the game draws in --
     * raylib's GLFW backend skips its own mouse scaling there on purpose, with
     * the comment "system should manage window/input scaling" -- so the ratio
     * is one, and it is one whether the framebuffer is 1x or 2x. Reading the
     * content scale instead would return 2.0 on a Retina panel and put every
     * click twice as far from whatever it was over.
     *
     * Elsewhere the old reading is kept exactly as it was, so no platform this
     * was tuned against changes behaviour.
     */
    static float pointerScale() {
        // HIGH-DPI ON MEANS RAYLIB HAS ALREADY DONE THIS, on every platform.
        // Off Apple it calls SetMouseScale(screen/framebuffer) itself when the
        // flag is set (rcore_desktop_glfw.c), so the cursor arrives in logical
        // units; on Apple the system never took it out of them. Multiplying by
        // the content scale on top of either is a SECOND correction, and on a
        // 150% Windows display that puts every click half a screen from what it
        // was over. This is the case the machine here cannot test -- it reports
        // a scale of 1.00 -- so it is reasoned from raylib's source and written
        // down rather than left to be discovered on somebody's monitor.
        if (IsWindowState(FLAG_WINDOW_HIGHDPI)) return 1.0f;
#if defined(PLATFORM_WEB) || defined(__EMSCRIPTEN__)
        // On web the canvas backing store IS device pixels (patch_raylib_web_dpi
        // / odFitCanvasJS) and GLFW-emscripten already scales the cursor into
        // it, so there is nothing left to undo. This branch must not depend on
        // the HIGHDPI flag: cddb83e2 stopped setting it on web (scissor fix),
        // which made this fall through to GetWindowScaleDPI() = devicePixelRatio
        // and put every click at 1/dpr of where the cursor was (Windows 125%/150%
        // displays, browser zoom: dead menu, wrong country under the cursor).
        return 1.0f;
#elif defined(OD_DESKTOP_SDL)
        // On the SDL backend the pointer, the window and the framebuffer are
        // all physical pixels (see Game::init), so there is nothing to undo.
        // GetWindowScaleDPI() would be wrong here, not just redundant: under
        // SDL3 it reports the display's content scale, 1.5 on a 150% Windows
        // panel, while the pointer is already in the framebuffer's pixels.
        return 1.0f;
#elif defined(PLATFORM_ANDROID)
        // Touch arrives in surface pixels, which is what the screen is. This
        // was 1 through the flag test above until Android stopped setting the
        // flag (Game::init, the scissor fix); without this line it would fall
        // to GetWindowScaleDPI() and land every tap ~3x from the finger.
        return 1.0f;
#elif defined(__APPLE__)
        // And with the flag off it is still one here: macOS hands back logical
        // coordinates whatever the framebuffer is doing.
        return 1.0f;
#else
        // Unchanged from before the flag existed, so no platform that was
        // tuned against the old behaviour moves.
        return GetWindowScaleDPI().x;
#endif
    }
    float m_dpiScale = 1.0f;
    float m_uiScaleBase = 1.0f;         // what the PLATFORM insists on, before the player's factor
    bool m_running = false;
    std::string m_dataDir;

    std::unordered_map<int, Vector2> m_provinceCenters;
    std::unordered_map<int, float> m_provinceRadius;
    std::unordered_map<int, Vector2> m_countryCenters;
    std::vector<CountryLabel> m_countryLabels;
    bool m_labelsDirty = false; // set by rebellions/ceasefires; labels rebuilt once per turn
    int m_lastSelectedProvince = 0;
    std::vector<int> m_countryProvinceIds;
    int m_countryProvinceIndex = -1;

    std::unordered_map<int, Texture2D> m_countryFlags;
    void rebuildFlags();

    bool m_paused = false;
    bool m_inSettings = false;
    int m_settingsTab = 0;
    int m_settingsIndex = 0;
    bool m_editingValue = false;
    std::string m_editBuffer;
    Config m_config;
    std::string m_configPath;
    bool m_draggingFpsSlider = false;
    bool m_draggingResourceSlider = false;
    bool m_waitingForKey = false;
    int m_rebindingAction = -1;
    int m_settingsScroll = 0;

    /**
     * Tells the audio layer where the game currently is, and ages the toast.
     * Called once per frame from run().
     */
    void updateMusic(float dt);

    /**
     * Reads the game state as a point in mood space (see Mood in Audio.h).
     *
     * Recomputed a few times a second rather than every frame: it walks every
     * province, and nothing it reads moves faster than a turn.
     */
    Mood currentMood();

    /**
     * How much map atmosphere the current view calls for, 0..1.
     *
     * Driven by the camera, not by the screen: fully zoomed out is 1, and it
     * falls to 0 as the view closes in, so a map examined province-by-province
     * sounds like the menus and the whole world sounds like a room. Menus
     * return 0 outright.
     */
    float mapAtmosphereIntensity() const;

    /**
     * The now-playing toast. Drawn by endFrame() so it lands on top of every
     * screen, including menus and the popup overlay.
     */
    void drawNowPlayingToast();
    /** Raises the toast for whatever is playing right now, if anything. */
    void showNowPlayingToast();
    /** EndDrawing, plus everything that must sit above all other drawing. */
    void endFrame();

    /** The controller's virtual cursor, drawn over everything endFrame() covers. */
    void drawPadCursor();

    TrackInfo m_toast;              // what the toast is announcing
    float m_toastTimer = 0.0f;      // seconds left; <= 0 means not shown
    Mood  m_mood;                   // cached, refreshed on m_moodStamp
    double m_moodStamp = -1.0;
    // Province count the player held when this country was first seen, which is
    // what "gaining" and "losing" are measured against. Keyed by country id so
    // loading a save or picking a new country re-baselines with no extra hook.
    int m_moodBaseline = -1;
    int m_moodBaselineCid = -1;
    // Turn the player was last at war. "Rebuilding" is peace shortly after a
    // war, which cannot be read from a snapshot -- peace looks identical either
    // side of it — so it has to be remembered.
    int m_moodLastWarTurn = -1;

    // Main-menu row the pointer was last on, so the hover sound fires once on
    // entering a row instead of once per frame it rests there. -1 = no row.
    int m_lastMenuHover = -1;

    // ─── Settings > Audio ────────────────────────
    //
    // The volume rows are dragged, not typed, so they need geometry that the
    // rest of the table-driven settings list has no concept of. There is one
    // draw path for settings (drawPauseMenu, which drawSettingsFromMenu reuses)
    // but two input paths -- the in-game one and the main-menu one -- and both
    // call updateVolumeSliders. Sharing it is what stops the two screens from
    // growing two subtly different volume controls.
    Rectangle sliderBarRect(int y, int centerX) const;

    // Every settings slider is this one. `steps` is 0 for a continuous value
    // (the volumes) and the number of stops for a stepped one (the frame cap):
    // that is the only difference between them, and it used to be the excuse
    // for two separate widgets with different geometry, different hit areas
    // and a thumb that did not sit on its own tick marks.
    void drawSliderWidget(Rectangle bar, float t, bool active, int steps) const;
    // Drives one slider for a frame and makes its noises. `t` is normalised and
    // updated in place; `owns` is the caller's drag flag. Returns true if the
    // value changed.
    bool sliderInteract(Rectangle bar, int steps, float& t, bool& owns);
    /**
     * Runs drag and hover for the three volume rows.
     *
     * Returns true when the pointer is on a slider, which tells the caller to
     * leave the click alone: without that the same press would drag the slider
     * AND "activate" the row under it.
     */
    bool updateVolumeSliders(int startY, int itemH, int centerX, int effScroll);
    /**
     * Steps a Display row that cycles a list of values, in whichever settings
     * screen asked.
     *
     * There are two settings screens -- the main menu's and the one behind the
     * pause menu -- and they each grew their own copy of the row handling. The
     * in-game copy stopped at row 7, so UI Scale and Colourblind Colours drew
     * their values, took the click, and did nothing with it: a player could
     * only change them from the main menu, and only by mouse. Rows added here
     * work in both screens or in neither.
     *
     * `dir` is +1 or -1. Returns true when the row was handled.
     */
    bool stepDisplayValueRow(int index, int dir);
    /** Puts a row handled by stepDisplayValueRow back to its default. */
    bool resetDisplayValueRow(int index);
    /// Settings -> Accessibility: toggles or cycles the row named `label` when
    /// the Accessibility tab is open. False for any other row, so both settings
    /// screens can ask it first and fall through to their own chains.
    bool activateAccessibilityRow(const char* label);
    /// Push the accessibility settings into Theme.h and Access.h.
    void applyAccessibility();
    /** Draws one volume row's bar. Called from the settings item-draw loop. */
    void drawVolumeSlider(int index, int y, int centerX, bool selected);
    /** Nudges a volume row by delta and applies it. Used by LEFT/RIGHT and R. */
    void cycleAudioOutput(bool device);   // Settings -> Audio, Game.cpp
    void adjustVolume(int index, float delta);

    // ─── Resource limiter ────────────────────────
    //
    // Not a settings row: it is driven from the runtime panel (F10 / Ctrl+L),
    // where the CPU graph is right next to the slider.
    /** Slider position (0..1) for a budget, and the inverse. */
    static float resourceBudgetSliderT(float budget);
    static float resourceBudgetFromSliderT(float t);
    /** Pushes the config value into the limiter and re-paces the frame cap. */
    void applyResourceBudget();
    // ─── Runtime resource panel (F10) ────────────
    //
    // The Settings row is fine for setting a policy before you start, but the
    // moment you actually want to throttle something is while it is running --
    // a training session you need to share the machine with, a big map that
    // turned the fans on. This is the same budget, adjustable in place, with a
    // graph of what the machine actually did so the setting can be judged
    // against a measurement rather than a guess.
    struct PerfSample {
        float cpuShare;   // process CPU time / wall time, 0..N cores
        float budget;     // the limit in force when this sample was taken
        float turnMs;     // last turn's processing time, 0 outside a game
    };
    bool m_showResourcePanel = false;
    std::deque<PerfSample> m_perfHistory;
    double m_perfLastWall = 0.0;   // wall clock at the last sample
    double m_perfLastCpu  = 0.0;   // process CPU seconds at the last sample
    float  m_lastTurnMs = 0.0f;
    // How long the archive rewrite took, separately from the rest of the
    // turn. It is the phase that grows with the length of the game, so it
    // is the one worth being able to see on its own.
    float  m_lastSaveMs = 0.0f;
    // Rolling window the CPU-share throttle measures against. Short enough to
    // react within a couple of seconds of a slider move, long enough that a
    // single expensive turn does not swing it.
    static constexpr double BUDGET_WINDOW_SECONDS = 4.0;
    double m_budgetEpochWall = 0.0;   // 0 = window not started
    double m_budgetEpochCpu  = 0.0;
    bool m_draggingPanelSlider = false;
    /** Total CPU seconds this process has burned, or -1 where unsupported. */
    static double processCpuSeconds();
    /** Called once per frame; appends to m_perfHistory a few times a second. */
    void samplePerformance();
    // ~4 samples a second, 200 of them: a rolling 50 seconds, which is long
    // enough to see a limit change take effect and short enough to stay live.
    static constexpr double PERF_SAMPLE_SECONDS = 0.25;
    static constexpr size_t PERF_HISTORY = 200;
    Rectangle resourcePanelRect() const;
    /** Height the Core.Protected rows need, or 0 when no mod has used it. */
    int  protectedRowsHeight() const;
    /** What each mod has asked about the process. See the definition. */
    void drawProtectedRows(float x, float y, float w) const;
    /** Draws the panel. Safe to call with the panel hidden (does nothing). */
    void drawResourcePanel();
    /** Handles F10 and the panel's slider. Returns true if it ate the click. */
    bool updateResourcePanel();

    /**
     * Duty-cycles the turn loop to the configured budget.
     *
     * The simulation is single-threaded and runs as hard as it can, so capping
     * the frame rate does nothing for it -- during self-play it is the whole
     * CPU cost. Sleeping for a share of the work just done is what actually
     * hands the machine back. `workSeconds` is how long the turn took;
     * `maxSleepSeconds` bounds the pause so an interactive end-turn cannot look
     * like a hang (self-play raises it, since nothing is waiting on it).
     */
    void throttleForBudget(double workSeconds, double maxSleepSeconds = 1.0);

    int m_draggingVolume = -1;        // volume row being dragged, -1 when none
    double m_lastVolumePreview = 0.0; // rate-limits the click played while dragging
    double m_lastSliderTick = 0.0;    // shared by every slider, so a drag ticks once
    // Which button the pointer was over last frame, as a cheap hash of its
    // rect. Buttons are drawn immediate-mode with no identity of their own, so
    // this is what makes "the pointer arrived" distinguishable from "the
    // pointer is still here" -- without it every hovered button would scream
    // once a frame.
    int m_lastHoverBtn = 0;
    // Set immediately before a drawActBtn call to give that one button its own
    // click sound; the lambda consumes and clears it. Declaring war and asking
    // for an alliance are not generic clicks, and playing both the specific
    // sound and the generic one on top of each other just muddies them.
    const char* m_btnSfxOverride = nullptr;
    // The value the live drag last reported. Compared against instead of the
    // caller's stored value, which is rounded (volumes), clamped (research and
    // pacification) or snapped (the frame cap) -- so it almost never equalled
    // the raw mouse position and every held frame counted as a move.
    float m_sliderDragT = -1.0f;
    int  m_lastResearchHover = -1;      // edge-detects the node the pointer is on
    bool m_draggingResearchAlloc = false;
    bool m_draggingPacification = false;

    // ─── Debug/Advanced settings ─────────────────
    struct ConsoleBuf : std::streambuf {
        Game* game;
        std::string buf;
        ConsoleBuf(Game* g) : game(g) {}
    protected:
        int overflow(int c) override {
            if (c == '\n') { flushLine(); }
            else if (c != '\r') { buf += (char)c; }
            return c;
        }
        std::streamsize xsputn(const char* s, std::streamsize n) override {
            for (std::streamsize i = 0; i < n; ++i) {
                if (s[i] == '\n') { flushLine(); }
                else if (s[i] != '\r') { buf += s[i]; }
            }
            return n;
        }
        void flushLine() {
            if (!buf.empty()) { 
                game->addConsoleLine(buf); 
                // Also write to original stdout for debugging
                if (game && game->m_origCout) {
                    std::ostream origOut(game->m_origCout);
                    origOut << buf << '\n';
                }
                buf.clear(); 
            }
        }
    };
    struct ConsoleWindow {
        Rectangle rect{100, 100, 600, 300};
        bool dragging = false;
        Vector2 dragOffset{0, 0};
        bool resizing = false;
        int resizeEdge = 0;
        std::vector<std::string> lines;
        std::mutex mutex;
        int scrollOffset = 0;
    };
    ConsoleWindow m_console;
    ConsoleBuf* m_consoleBuf = nullptr;
    std::streambuf* m_origCout = nullptr;
    std::streambuf* m_origCerr = nullptr;
    void addConsoleLine(const std::string& line);
    void drawConsoleWindow();
    void drawNotifications();
    bool isMouseOverConsole();
    int m_windowedX = 0;
    int m_windowedY = 0;
    int m_windowedW = 1600;
    int m_windowedH = 900;
    int m_activeViewTab = 0;
    Font m_gameFont{};        // Fallback font for non-ASCII characters (Unifont)
    Font m_defaultFont{};     // Cached default raylib font

    // ── the communication window ──
    // A speaker over a video link, coloured entirely from the player's accent
    // (see src/comms/Transmission.h). Opened lazily on first use: it needs a
    // GL context for its buffer and its filter, so it cannot be built in the
    // constructor. update() renders into its own target and therefore runs in
    // Game::update(), never inside a BeginDrawing block.
    /**
     * The link holds TWO people, not one.
     *
     * A conversation between Pr1nted and Mia was one window swapping between
     * them, which reads as two separate calls rather than as the two of them
     * talking to each other -- and the player loses track of who just said
     * what. Both stay on screen; whoever is speaking is lit, the other sits
     * there listening on a quieter signal.
     *
     * A speaker takes a free slot, keeps it while they are in the
     * conversation, and gives it up on act=tune_out. One speaker uses one
     * slot and looks exactly as it did before.
     */
    comms::Transmission m_comms;
    comms::Transmission m_comms2;
    std::string m_commsSlot[2];      ///< who is in each slot, empty if free
    int m_commsActive = 0;           ///< the slot that is talking
    /// Where each window is actually drawn, eased toward commsBounds(slot).
    Rectangle m_commsRect[2]{};
    bool m_commsRectOn[2]{false, false};
    comms::Transmission& commsAt(int slot) { return slot ? m_comms2 : m_comms; }
    const comms::Transmission& commsAt(int slot) const { return slot ? m_comms2 : m_comms; }
    /// Where slot `i` is drawn. One on the link gets the whole stage; two
    /// share it side by side.
    Rectangle commsBounds(int slot) const;
    int commsSlots() const;          ///< how many are on the link right now
    void commsHangUp();              ///< the speaker leaves; the listener stays
    bool m_commsOpen = false;
    bool m_commsBuilt = false;
    void toggleComms();
    Rectangle commsBounds() const;
    void updateComms(float dt);
    void drawComms();

    // ── the tutorial ──
    // A scripted conversation: the words in the textbox, the speaker in the
    // communication window. `m_tutorialPending` is set by the menu and read
    // once the world it asked for is actually on screen -- the same shape as
    // m_quickStartPending, because it rides on the same loader.
    dlg::Box m_dialog;

    // Characters a MAP brought with it, merged over the base cast while that
    // map is loaded and dropped when it unloads. Scoped that way on purpose:
    // a map's cast is the map's, and must not leak into the next one or into
    // the tutorial's.
    std::vector<std::string> m_mapCastNames;
    void loadMapCast();
    /// Builds the communication window if it is not built yet. Needs a GL context.
    bool ensureCommsBuilt();
    /// Runs a dialogue the MAP carries (dialog/<name>.oddlg inside the .odmap).
    bool beginMapDialogue(const std::string& name);
    bool m_dialogOpen = false;
    bool m_tutorialPending = false;

    /**
     * The tutorial's world is not the player's.
     *
     * It exists to be practised on and thrown away, so it must never appear
     * in Load World and must never be written to disk. That is one flag and
     * two consequences: no save file is created at load, and trySaveGame
     * refuses rather than quietly writing an "AutoSave" the player did not
     * ask for and will not recognise a week later.
     */
    bool m_tutorialMode = false;
    /// The opening conversation is running on the menu; the world loads when
    /// it ends. Separate from m_tutorialPending, which arms the LESSON.
    bool m_introRunning = false;
    /// Where the "Stop the tutorial" button was drawn, so the click handler
    /// can find it. Zeroed on any frame that does not draw it.
    Rectangle m_tutorialStopRect{0, 0, 0, 0};
    void stopTutorial();
    /// What the player picked in the intro ("basics" / "specifics"), kept so
    /// the lesson can open differently for someone who said they know this.
    std::string m_tutorialTrack;
    /**
     * A script to open when the current one ends.
     *
     * How the specialised tutorials come back. Each topic is its own .oddlg
     * -- there is no jump instruction in the format, and adding one to give
     * four topics a menu would be a branch table nobody else needs -- so a
     * topic simply runs to its end and this brings the menu back up.
     */
    std::string m_dialogReturnTo;
    std::string m_dialogScript;   ///< the .oddlg currently open, by name
    void startTutorialWorld();
    /**
     * The country Quick Start must hand the player, by ISO code.
     *
     * The tutorial names its country in the script -- Ashford, repeatedly --
     * so it cannot let a heuristic choose. pickQuickStartCountry falls back to
     * "largest by province count" on an unknown map, and the moment the map
     * was rebuilt with Verrick holding more ground than Ashford, the tutorial
     * put the player in charge of the country the lesson tells them to invade.
     *
     * Empty for an ordinary Quick Start, which should keep choosing.
     */
    std::string m_forcedStartIso;
    /// A campaign map's metadata: "campaign_id" (stamped on the saves made from
    /// it, which is what puts the flame in the world browser) and "player" (the
    /// country it is played as; country select is skipped). Empty on any other map.
    std::string m_mapCampaignId, m_mapPlayerIso;
    /// --simulate: nobody is at the keyboard, so a map dialogue is answered
    /// the way a headless run answers it (see beginMapDialogue).
    bool m_simulating = false;
    int m_dialogPickAt = 0;      // OD_DIALOG_PICK: questions answered so far
    /// The Campaigns screen's list: data/STDmaps/campaigns_index.json, which
    /// tools/generate_scenario.py writes for every scenario with a "campaign".
    struct CampaignEntry {
        std::string id, name, file, date, player, playerName, description, thumb;
    };
    std::vector<CampaignEntry> m_campaignEntries;
    bool m_campaignsScanned = false;
    std::string m_campaignsLang;   // the language m_campaignEntries were read in
    int m_campaignHover = -1;
    void scanCampaigns();
    void startCampaign(const CampaignEntry& e);
    /// Where card i sits on the Campaigns screen; one function, so drawing and
    /// clicking cannot disagree about it.
    Rectangle campaignCardRect(int i) const;
    int campaignCardsVisible() const;
    int m_campaignFirst = 0;          // first card shown; the list scrolls by cards

    // Where each named piece of the interface was drawn, and on which frame.
    //
    // Stamped rather than cleared: offerUiTarget is called from drawing code,
    // so a "clear at the start of the frame" has to sit at exactly the right
    // point in the draw order and quietly breaks when a panel moves. Entries
    // simply go stale, and a panel that stopped drawing itself stops being
    // pointable a frame later without anybody having to remember to say so.
    struct UiTarget { Rectangle rect; uint64_t frame; };
    std::unordered_map<std::string, UiTarget> m_uiTargets;
    uint64_t m_uiFrame = 0;
    /// Names a script asked for that nothing offered, warned about once each.
    std::set<std::string> m_uiTargetsMissing;
    float m_pointerT = 0.0f;      ///< the pointer's own animation clock

    /// The element the current page points at, if the game drew it this frame.
    bool tutorialFocus(Rectangle& out, bool& round) const;
    void drawTutorialPointer();
    /**
     * True when the tutorial is holding the player's hands.
     *
     * While a gated page is up, every click outside the ring and outside the
     * textbox is swallowed. A tutorial that says "press End Turn" and then
     * lets the player press anything at all spends most of its life
     * recovering from wherever they went instead.
     */
    bool tutorialBlocksInput(Vector2 mouse) const;
    /// True while a gated page is up at all, regardless of where the mouse is.
    bool tutorialGateActive() const;
    /**
     * May the player end the turn right now?
     *
     * False while a gated page is up that is not pointing at the button. Half
     * the lesson is "give the orders, THEN end the turn", and a player who
     * ends it early resolves a turn the script has not described yet -- the
     * armies move, the AI answers, and Mia is still explaining what a
     * province is.
     */
    bool tutorialAllowsEndTurn() const;
    /**
     * Does the gate hold the MAP still, as well as the interface?
     *
     * Not always. Some pages point at the province panel -- recruiting,
     * declaring war -- and that panel is empty until the player clicks a
     * province. Freezing the map for those makes the page impossible to
     * satisfy: it says "select one of ours" and then refuses the click.
     */
    bool tutorialGateHoldsMap() const;
    /**
     * Has the lesson introduced the Process Turn button yet?
     *
     * Until it has, the button is dead and drawn dead. A turn resolved before
     * the tutorial has explained what a turn IS moves every army, answers
     * with the AI and changes the board underneath a script that is still on
     * "this is a province" -- and the player has no way of knowing they did
     * anything wrong.
     *
     * Set by act=unlock_turn, and immediately for someone who told Pr1nted
     * they already know the basics: they never see the page that unlocks it,
     * and locking them out of the game would be an odd reward for saying so.
     */
    bool m_tutorialTurnUnlocked = false;
    /// Answer a page's `until`. Unknown conditions are reported and treated
    /// as already met, so a typo stalls the tutorial visibly once rather than
    /// wedging the player on a page forever.
    bool tutorialConditionMet(const std::string& cond);
    /// Perform a page's `act`, once, when the page arrives.
    void tutorialAct(const std::string& act);
    int  m_dialogPageTurn = 0;    ///< the turn the current page arrived on
    int  m_dialogPage = -1;
    void beginDialogue(const std::string& script);
    void endDialogue();
    void updateDialogue(float dt);
    void drawDialogue();
    Rectangle dialogueBounds() const;
    void commsSpeaker(const std::string& speaker);
    /// What the speaker feels on this page: from its pose if it names one,
    /// otherwise read off the line itself.
    float emotionFor(const dlg::Page& page) const;
    // The cast: speaker name -> how they look. Read once from
    // data/comms/cast.json, so adding a character is a data change.
    void loadCommsCast();
    std::map<std::string, comms::Profile> m_cast;
    std::map<std::string, std::string> m_castVoice;   // speaker -> sfx name
    // How the plate reads: name, role, short tag. Keyed by the script's
    // formal name, which is an id and does not move.
    struct CastLabel { std::string display, role, tag; };
    std::map<std::string, CastLabel> m_castLabel;
    bool m_castLoaded = false;

    // The speaker's blip while the typewriter runs. Rate limited: one per
    // couple of letters, or a line of dialogue becomes a buzz.
    std::string m_speakerVoice = "narrator";
    float m_voiceCooldown = 0.0f;
    int   m_voiceLetters = 0;
    int   m_lastRevealed = 0;
    // What the window is currently showing, so the link only drops out when
    // one of them actually changes.
    std::string m_commsShowing;
    std::string m_commsPose;

    /// Point raylib's DrawText default at the pixel bitmap (m_defaultFont) or
    /// the vector atlas (m_gameFont), per m_config.fontChoice. Called after
    /// every reloadFonts() and whenever the setting changes.
    void applyFontStyle();
    /// The outline face reloadFonts merges with Unifont: the validated imported
    /// font for m_config.fontChoice: Atkinson Hyperlegible for "hyperlegible",
    /// DejaVuSans for "pixel"/"readable"/invalid.
    std::string fontOutlinePath() const;
    /// Font setting choices: "pixel", "readable", "hyperlegible", then every validated file in
    /// data/fonts/custom/. Scanned fresh each call.
    std::vector<std::string> availableFonts() const;
    /// Switch language, rebuild the atlas and remember the choice.
    bool applyLanguage(const std::string& code);

    // ─── The language picker (Game_Language.cpp) ───
    /// The national flag beside a language, rendered once and kept.
    Texture2D languageFlag(const char* iso);
    void unloadLanguageFlags();
    Rectangle languagePickerBounds() const;
    /// The picker's Back button; touch devices have no Escape key.
    Rectangle languageBackButton() const;
    Rectangle settingsLanguageArea() const;
    /// The list itself, drawn into whatever area the caller owns.
    void drawLanguageList(Rectangle area, bool withHeading);
    /// How many rows the language list occupies, so the two surfaces that draw
    /// it and the disclaimer beneath it cannot disagree about its height.
    int languageListRows() const;
    bool updateLanguageList(Rectangle area, bool withHeading);
    void drawLanguageDisclaimer(Rectangle area);
    /// The main menu's modal version of the same list.
    void drawLanguagePicker();
    void updateLanguagePicker();
    std::unordered_map<std::string, Texture2D> m_langFlags;
    bool m_languageOpen = false;   ///< the menu overlay is up
    /// Rebuild the text atlas for the active language. See Game.cpp.
    void reloadFonts();

    /// Push m_config.uiScale into odUi and re-read the logical canvas.
    ///
    /// The player's factor MULTIPLIES the platform's own minimum rather than
    /// replacing it, so a phone that needs 1.2x to be legible still gets it.
    /// m_screenW/H come from the SHADOWED GetScreenWidth, which reports the
    /// logical size, so they have to be re-read after the scale moves or every
    /// panel lays itself out against the old canvas.
    void applyUiScale();

    /// Build the resource / claims overlay the first time one is actually
    /// wanted. Each is a map-sized buffer and a map-sized texture -- 256 MB
    /// the pair at 8192x4096 -- and neither is needed until its view is
    /// opened. Building them during the load is what put an iPhone over its
    /// budget. Cheap and idempotent once built.
    void ensureProvincePixels();
    // The province overlays are colour tables drawn over one texture of
    // province ids (MapRenderer::setOverlayColours); see Game_Loading.cpp.
    // The id texture is built the first time any of them is shown.
    void ensureProvinceIndex();
    int provinceOwnerForTable(int pid) const;
    std::vector<Color> m_popTable;        ///< population and relations views
    void pushPopulationTable();
    void resetPopulationTable(Color landColor);
    void clearClaimsOverlay();

    /// The canvas is too narrow to spell things out.
    ///
    /// A phone held upright reports about 400 logical points across. The HUD
    /// was laid out against 1600: eight view tabs with words under them, a
    /// 360-point country panel and a 100-point sidebar, which on 400 points
    /// leaves the panel running underneath the sidebar and the tab labels
    /// smeared into one another. Below this width the same controls are drawn
    /// as icons alone and the panel is clamped, which is the difference
    /// between cramped and unusable. 700 is where the eight labels stop
    /// fitting; there is nothing else magic about it.
    bool compactHud() const { return m_screenW < 700; }

    /// How tall the row of view tabs along the bottom is.
    ///
    /// Seven places worked this out for themselves and all seven wrote 80.
    /// The moment the bar became shorter on a narrow screen, the date, the
    /// Process Turn button and two panel heights were all still reserving
    /// space for the old one -- so the button sat on top of the tabs it was
    /// supposed to sit above. One number, read by everyone who needs it.
    int bottomBarH() const { return compactHud() ? 44 : 80; }

    /// How many view tabs the bottom bar holds. ONE number, because this was
    /// two: the drawing divided the bar by 9 and the click handler by 8.
    ///
    /// Every click therefore landed one or more tabs to the LEFT of the icon
    /// under the cursor -- the slots were wider than the icons, so the error
    /// grew across the bar -- and the ninth tab, Monuments, could not be
    /// reached at all, because the handler clamped the index below 8.
    ///
    /// This is the second time the bar and its hit test have disagreed; the
    /// first was a sidebar click handler using three buttons' height for
    /// four. Both came from the geometry being computed twice. It is computed
    /// once now, here and in viewTabRect(), and a tab added to the labels in
    /// drawBottomPanel() has to change this number or it will not be drawn.
    static constexpr int kViewTabCount = 10;

    /// The sidebar column's own geometry, named once.
    ///
    /// drawSidebarButtons() spelled these as two literals inside itself, and
    /// everything else that right-aligns into the HUD aligned to the WINDOW
    /// edge -- so the date panel's right end was computed as m_screenW - 16 and
    /// the column's left edge is m_screenW - 112, and the two overlapped by
    /// ninety-six points. In English "September 1940" is short enough to stop
    /// before it; "Вересень 1940 н.е." is not, and its tail was drawn under the
    /// Settings and globe buttons.
    ///
    /// Same lesson as viewTabBarRect above: two copies of one piece of
    /// arithmetic disagree, and the disagreement shows up as a drawing bug in
    /// the one language nobody reads.
    // 84, not 100: six tabs since the Army panel, and a 100 px column of six
    // did not fit a 900-point window above the bottom bar.
    static constexpr int kSidebarBtnMax = 84;
    /// The tab buttons' size: 84 wherever the column fits, smaller on a short
    /// window. At 720 rows Find country, six tabs and the Settings row need
    /// 654 points and there are 612 above the view bar, so the column was
    /// pushed up until Find sat off the top edge, over the country plate.
    int sidebarBtnSize() const;
    /// How many tabs the column holds. drawSidebarButtons has drawn FIVE since
    /// Monuments was added, and three separate pieces of arithmetic went on
    /// sizing the column for four: the vertical centring, the clearance that
    /// keeps it off the bottom bar, and the renderer's skip-click rect. So the
    /// column ran 108 points past where every one of them thought it ended --
    /// the fifth button was drawn underneath the Settings row, the date panel
    /// was covered by a column that believed it stopped well above it, and
    /// clicks on that button and that row fell through to the map, because the
    /// rect that suppresses them was the short one. A static_assert in
    /// drawSidebarButtons ties this to the table it is counting.
    static constexpr int kSidebarTabCount = 6;
    /// The Settings/globe row under the tabs: its own height plus the gap.
    static constexpr int kSidebarFooterH = 10 + 46;
    int sidebarLeftX() const { return m_screenW - sidebarBtnSize() - 12; }
    /// The province / country panel down the left edge (Game_Update.cpp's
    /// block rect, drawProvincePanel): the tutorial's textbox stops short of it.
    static constexpr int kProvincePanelW = 360;
    /// The column's top, and the whole column including the row beneath it.
    /// Lifted out of drawSidebarButtons because the HUD around it has to be
    /// able to ASK: the column is drawn last, so anything that guesses where it
    /// is gets covered rather than pushed aside.
    int sidebarStartY() const;
    Rectangle sidebarColumnRect() const;
    /// One tab's rectangle, by its SLOT in the packed column -- the same slot
    /// drawSidebarButtons assigns, so the drawing and the hit test cannot
    /// disagree about where a button is.
    ///
    /// They did. The click handler in Game_Update.cpp kept a fifth hand-written
    /// copy of this arithmetic which centred the column on FOUR buttons and
    /// applied neither the mail nudge nor the bottom clearance, so every
    /// hitbox sat above the button it belonged to. Same fault as the view-tab
    /// bar, which is why that one answers through viewTabRect().
    Rectangle sidebarTabRect(int slot) const {
        return {(float)sidebarLeftX(),
                (float)(sidebarStartY() + slot * (sidebarBtnSize() + 8)),
                (float)sidebarBtnSize(), (float)sidebarBtnSize()};
    }
    /// How many of those tabs are on screen. The middle state shows Claims
    /// alone, and a column of one is 432 points shorter than a column of five.
    int sidebarVisibleTabs() const;

    /// The bar itself. The click handler used a hardcoded height of 80 while
    /// the drawing asked bottomBarH(), so on a compact HUD -- a narrow window
    /// or a phone -- the clickable strip was 36 points taller than the bar
    /// and swallowed presses meant for the map above it.
    Rectangle viewTabBarRect() const {
        const int w = std::min(880, m_screenW - 32);
        const int h = bottomBarH();
        return {(float)(m_screenW - w - 16), (float)(m_screenH - h - 16),
                (float)w, (float)h};
    }

    /// The i-th tab, in the same coordinates the icon is drawn at.
    Rectangle viewTabRect(int i) const {
        const Rectangle bar = viewTabBarRect();
        const float startX = bar.x + 8.0f;
        const float buttonW = (bar.width - 16.0f) / (float)kViewTabCount;
        return {startX + (float)i * buttonW, bar.y, buttonW, bar.height};
    }

    /// The top of the bottom-left stub row -- Process Turn, or Ready in a
    /// network game. The left-hand panels have to stop above it.
    ///
    /// They did not, and the arithmetic guaranteed it. drawCountryPanel() ran
    /// to m_screenH - bottomBarH() - 16; this row's bottom is
    /// m_screenH - bottomBarH() - 22. So on any window short enough that the
    /// panel was not capped at its 700 maximum, the panel covered the button
    /// entirely -- and not merely drew over it, because the panel hands its
    /// rect to the renderer as a hit-test region, so the clicks went to the
    /// panel and the button did nothing.
    ///
    /// A desktop window is tall enough for the 700 cap to hide it. A phone
    /// never is: 699 points tall, so the panel ran to the bottom every game.
    /// The Orders toggle that sits directly under Process Turn.
    ///
    /// It belongs to that button rather than to the sidebar: what it shows is
    /// the turn that just resolved, so it is an option ABOUT processing a turn,
    /// and it read as an unrelated tool while it lived in the tab column.
    ///
    /// Shorter than the button it hangs off, on purpose -- same width so the
    /// two read as one control, less height so it reads as the subordinate
    /// half. A little taller on a phone, where 22px is under the comfortable
    /// touch target and the extra four pixels cost nothing.
    int ordersStripH() const { return compactHud() ? 28 : 22; }
    /// Whether it is drawn at all: only alongside the button it belongs to.
    bool ordersStripVisible() const { return bottomLeftStubVisible(); }

    /// How wide that group is. A literal in the two places that draw and
    /// hit-test it, and now wanted by the arithmetic below too, which is one
    /// copy more than is safe to leave scattered.
    static constexpr int kBottomLeftStubW = 180;

    int bottomLeftStubTop() const {
        // The strip hangs BELOW Process Turn, so the group starts higher by
        // exactly its height. The bottom of the group is unchanged, which is
        // why this arithmetic lives here rather than in the four places that
        // would otherwise each have to know about the strip. See the note
        // above about seven places all writing 80.
        //
        // ── AND IT CLEARS THE TAB BAR ONLY WHEN THE BAR IS ACTUALLY THERE ──
        //
        // This subtracted the bar's full height on every window. The bar is
        // right-aligned and at most 880 wide, so on anything much wider than
        // 1100 it begins hundreds of points to the RIGHT of this column and
        // never comes near it -- and the group was lifted eighty points clear
        // of nothing all the same. On a 2016-wide window they are 900 points
        // apart. The lift is wanted on a window small enough for the bar to
        // reach back across to this corner, which is exactly the case where it
        // does overlap and exactly when the button has to move.
        //
        // Cleared against the bar's OWN top edge rather than by subtracting a
        // height from the window. It is the same number wherever the two meet,
        // so a small window keeps the layout it had to the pixel, and it says
        // what is being cleared.
        const Rectangle bar = viewTabBarRect();
        const bool meets = bar.x < (float)(12 + kBottomLeftStubW);
        const int floorY = meets ? (int)bar.y : (m_screenH - 16);
        return floorY - 36 - 6 - (ordersStripVisible() ? ordersStripH() + 4 : 0);
    }

    /// Whether that row is on screen at all. The panels reserve space for it
    /// only when it is, so a screen without it keeps the height it had.
    bool bottomLeftStubVisible() const {
        return (!m_mapDate.empty() || m_playerCountryId == SPC_CID) &&
               m_turnState == TURN_NORMAL;
    }

    /// How far down a left-hand panel may run, given all of the above.
    int leftPanelBottom() const {
        const int barLimit = m_screenH - bottomBarH() - 16;
        return bottomLeftStubVisible() ? std::min(barLimit, bottomLeftStubTop() - 8)
                                       : barLimit;
    }

    /// Why the control under the cursor is not going to do anything.
    ///
    /// A greyed button that gives no reason makes the player think the game is
    /// broken. The diplomacy panel disables EVERY act the moment one request
    /// is pending, and the only explanation anywhere was a page in the
    /// tutorial -- "one request at a time to one country, that is not a bug
    /// you stepped on, it is a rule" -- which a player who skipped the
    /// tutorial never sees, and one who did has long forgotten.
    ///
    /// Set during the frame by whatever the cursor is over; drawn last so it
    /// sits above the panels, and cleared as it is drawn.
    std::string m_uiHint;
    void drawUiHint();

    // ─── FIND A COUNTRY ───────────────────────────────────────────────────
    //
    // Two hundred and fifty-two countries on a world map and no way to reach
    // one except by recognising its shape and panning to it. The doctrine and
    // keybind screens already have search boxes; the map, which needs it most,
    // had none.
    //
    // Ctrl+F or "/" rather than a rebindable action: the keybind rows are
    // addressed by index in several tables and a new action moves all of them.
    // Worth revisiting when that table is reworked.
    bool m_findOpen = false;
    std::string m_findQuery;
    std::string m_findMatchesKey;   ///< what m_findMatches was last searched for
    int m_findIndex = 0;                  // which match is highlighted
    std::vector<int> m_findMatches;       // country ids, best first
    void updateCountryFinder();
    /// The finder's panel, and its Back button. One definition, so the button
    /// that is drawn and the button that is clicked cannot drift apart.
    void findGeometry(int& x, int& y, int& w, int& h) const;
    Rectangle findBackRect() const;
    /// Where the list starts, so the drawing and the hit test agree.
    int       findFirstVisible() const;
    /// The tappable rect of one VISIBLE row, 0 at the top of the list.
    Rectangle findRowRect(int visibleRow) const;
    /// Go to a country in the list, by its index into m_findMatches.
    void      findChoose(int index);
    void drawCountryFinder();
    void rebuildFindMatches();
    int  largestProvinceOf(int countryId) const;
    Texture2D m_iconPopulation{};
    Texture2D m_iconIndustry{};
    Texture2D m_iconDefence{};
    Texture2D m_iconRelations{};
    Texture2D m_iconArmyNav{};
    Texture2D m_iconNavy{};
    Texture2D m_iconResources{};
    Texture2D m_iconCountryNames{};
    Texture2D m_iconPolicies{};
    Texture2D m_iconEconomy{};
    Texture2D m_iconClaims{};
    Texture2D m_iconResearch{};
    Texture2D m_iconMonuments{};
    Texture2D m_iconArmyBudget{};
    Texture2D m_iconAir{};
    int m_activeSidebarTab = 0; // 0=none, 1=Policies, 2=Economy, 3=Claims, 4=Research, 5=Monuments, 6=Army
    bool m_inResearch = false;
    // Sidebar "needs attention" markers: set when something finishes for the
    // player (research completed / a policy finished implementing), cleared
    // once they actually open that panel. Purely a UI hint.
    bool m_researchAlert = false;
    bool m_politicsAlert = false;

    bool m_inPolitics = false;

    // ─── Economy overlay ──────────────────────────
    bool m_inEconomy = false;
    int m_economyTab = 0;           // 0=Global, 1=Local
    int m_economyScroll = 0;
    int m_economyExpScroll = 0;
    int m_economyGrossScroll = 0;
    bool m_economyShowWorst = false; // show bottom 10 instead of top 10
    std::string m_economyFeedback;
    float m_economyFeedbackTimer = 0;
    CountryIncomeSnapshot computeCountryIncome(int countryId) const;
    /**
     * What a country's outgoings are made of, as wedges.
     *
     * ONE TABLE, TWO CHARTS. The economy screen has drawn this pie since
     * before country profiles existed, and the profile publishes the same
     * breakdown to anyone who looks -- so the slices, their colours and their
     * labels come from here rather than being written twice and drifting.
     * That has already cost this chart once: industry upkeep was in the
     * denominator and had no wedge, so the percentages did not sum to 100.
     */
    struct ExpenseSlice { float value; Color col; std::string label; };
    static std::vector<ExpenseSlice> expenseSlices(const CountryIncomeSnapshot& s);
    /** See CountryIncomeSnapshot::nationalValue. Priced from the build tables. */
    float countryNationalValue(int countryId) const;
    long long countryPopulation(int countryId) const;
    void refreshIncomeCache();

    // ── WHAT SPECIALISING A PROVINCE IS WORTH ───────────────────────
    //
    // It was worth nothing. Completing a specialization wrote the resource's
    // name into ProvinceIndustry and stopped there: `boost` was read in
    // exactly one place, the info line under the province panel, and
    // `resourceIncome` was loaded from the map and never recomputed by
    // anything. So the purchase -- one and a half industry levels, three turns
    // -- bought a label and a number that described a bonus nobody was paying.
    //
    // DERIVED, NOT STORED, and that is the part that matters. Writing the
    // boost into resourceIncome would compound every time a province was
    // re-specialised and would have to be unwound when it changed, so
    // resourceIncome stays the province's unspecialised base -- which is what
    // every existing save already holds -- and the bonus is applied on the way
    // out. Every reader goes through provinceResourceIncome for that reason.
    /** The current specialization's boost, in percent. 0 when there is none. */
    float specializationBoostPct(int pid) const;
    /** A province's resource income with its specialization applied. */
    float provinceResourceIncome(int pid) const;
    /**
     * The resource this province is best off specialising in, by the boost it
     * would actually earn -- nullptr when it has no deposits worth naming.
     */
    const char* bestSpecializationFor(int pid) const;

    // ── WHERE A FACTORY MAY STAND, AND WHAT IT EARNS THERE ──────────
    //
    // See industryCapacity() in BuildCosts.h for the rule and the calibration.
    // These two are the only ways the rest of the game is allowed to ask; the
    // AI, the province panel, the turn resolver and the multiplayer host all
    // come through here, so none of them can drift into playing a different
    // game about where industry is worth building.
    /**
     * The highest industry level this province could support, 1..IND_MAX_LEVEL.
     *
     * NOT a statement about what is built there. A save may legally hold a
     * province above its capacity -- see the grandfathering note in
     * BuildCosts.h -- so callers must compare rather than clamp.
     */
    int provinceIndustryCapacity(int pid) const;
    /**
     * What a province with `level` industry earns per turn, given what the
     * province is.
     *
     * Replaces a flat `level * 2`, which paid an empty rock what it paid the
     * Ruhr. Monotonic in level by construction: building a level must never
     * LOSE a player money, or the economy grows a wall they hit and stop
     * playing at rather than a slope they keep climbing.
     */
    float provinceIndustryIncome(int pid, int level) const;
    /**
     * The three capacity totals the AI bench reads, summed over a country's
     * provinces. `overcap` counts grandfathered provinces -- built above their
     * own capacity -- which is a population worth being able to see rather
     * than discovering later as a mystery.
     */
    void countryIndustryCapacity(int countryId, int& used, int& total,
                                 int& overcap) const;

    // ── THE PRODUCTION ECONOMY ──────────────────────────────────────
    //
    // See GameStructs.h for what a good is and why there are four. This is the
    // machinery: deposits are extracted into a national pool, factories convert
    // the pool into goods, the population eats the consumer good, and how well
    // it is fed is felt as unrest and as growth.
    //
    // BEHIND A FLAG, and that is not timidity. Everything priced in this game
    // was tuned against an economy where industry emitted money, so switching
    // the denomination changes every cost at once. The flag keeps the old
    // economy playable AND benchable while the new one is measured beside it,
    // which is the only way to tell "the AI got worse" from "the game changed".
    // It comes out once military costs move too.
    bool m_goodsEconomy = false;
    // FOG OF WAR, a property of the world fixed at creation (docs/design/
    // fog-of-war-plan.md). m_newWorldFog is the choice made in the map browser's
    // "i" popup; the two new-world doors consume it and clear it, so a tutorial
    // or a multiplayer join never inherits a stale "on" from earlier browsing.
    // A save that says fog is fog for good -- nothing in the game flips it.
    bool m_fogOfWar = false;
    bool m_newWorldFog = false;

    // RANDOM EVENTS, a property of the world fixed at creation
    // (docs/design/random-events-plan.md). Off by default; a world without
    // events behaves byte-for-byte as before. m_newWorldEvents is the map
    // browser's choice, consumed and cleared exactly like m_newWorldFog.
    bool m_events = false;
    bool m_newWorldEvents = false;

    // GOVERNMENTS IN EXILE (src/Game_Exile.cpp), a world rule fixed at
    // creation like the two above. Off in a world that does not say otherwise,
    // so every older save and the bench (unless OD_EXILE) are unchanged.
    enum ExileAction { EXILE_NONE = 0, EXILE_STIR, EXILE_APPEAL, EXILE_RISE };
    struct ExileState {
        int cid = 0;
        int sinceTurn = 0;
        float standing = 0.0f;
        std::vector<int> homeland;     // sorted: the provinces it held when the world began
        std::string people;            // the homeland's largest group when it fell
        int backerCid = 0;
        int action = EXILE_NONE;       // queued for this turn
        int actionTarget = 0;          // a province (stir, rise) or a country (appeal)
        int appealCooldown = 0;
        // The exile brain's bookkeeping, not saved: its pending turns die with
        // the AISystem anyway. See exilePotential.
        float lastPotential = 0.0f;
        bool awaitingCredit = false;
    };
    bool m_exileWorld = false;
    // Training only (OD_EXILE_SEED): countries to occupy whole on the first
    // exile pass, so the exile brain has exiles to learn from.
    int m_exileSeedPending = 0;
    uint32_t m_exileSeedRng = 0;
    void exileSeedConquests(int want, uint32_t seed);
    std::map<int, ExileState> m_exiles;
    // Who held each province when the world began: an exile's homeland.
    std::unordered_map<int, int> m_provinceHomeOwner;
    bool exileActive() const;
    void exileSnapshotHomes();
    std::vector<int> exileHomeland(int cid) const;
    float exilePeopleShare(const ExileState& e) const;
    float exileRiseChance(const ExileState& e, int pid) const;
    void beginExile(int cid);
    void exileTakeProvince(int pid, int toCid);
    void reviveExile(int cid, const std::vector<int>& pids, bool raiseGarrison);
    // ── POPULATION ACTIONS (src/Game_Population.cpp) ──
    //
    // What a government can do to one community in one province: help it
    // (integration, autonomy), move it with its consent (resettlement), or
    // coerce it (relocation, expulsion, internment, mass killing). Coercion
    // needs an authoritarian compass; mass killing also needs a world created
    // with Atrocities on. Every coercive act is entered in the Remembrance
    // record, and none of them is rewarded: no achievement, no score.
    enum PopAction { POPA_NONE = 0, POPA_INTEGRATE, POPA_AUTONOMY, POPA_RESETTLE,
                     POPA_RELOCATE, POPA_EXPEL, POPA_INTERN, POPA_KILL, POPA_COUNT,
                     POPA_EXCHANGE = 50 };   // a treaty term, never an order: Remembrance only
    /** Integration, autonomy and internment last until cancelled. */
    struct PopProgramme { int cid = 0, pid = 0, kind = 0, sinceTurn = 0, entry = -1; std::string group; };
    /** Resettlement, relocation, expulsion and killing resolve at the turn's end. */
    struct PopOrder {
        int cid = 0, pid = 0, kind = 0, dstPid = 0;
        std::string group;
        float share = -1.0f, deathRate = -1.0f;   // a historical event's own figures; -1 = the action's
        std::string eventId;                      // set for a historical event
    };
    struct RemembranceEntry {
        int turn = 0, pid = 0, kind = 0;
        std::string date, perpetratorIso, perpetrator, group, place, eventId;
        long long dead = 0, displaced = 0;
    };
    std::vector<PopProgramme> m_popProgrammes;
    std::vector<PopOrder> m_popOrders;
    std::vector<RemembranceEntry> m_remembrance;
    std::set<std::string> m_historyFired;          // historical events that fired or were offered
    bool m_atrocities = false;                     // this world allows mass killing as a choice
    bool m_newWorldAtrocities = false;             // the choice for the world being created
    bool m_newWorldDialogAtrocities = false;
    std::string m_worldMapName;                    // the map's metadata name ("The Gathering Storm")
    std::string m_worldStartDate;                  // its map_date, as the world began
    static const char* popActionName(int kind);
    static bool popActionCoercive(int kind) { return kind >= POPA_RELOCATE; }
    static bool popActionLasts(int kind) { return kind == POPA_INTEGRATE || kind == POPA_AUTONOMY || kind == POPA_INTERN; }
    static bool popActionNeedsDestination(int kind) { return kind == POPA_RESETTLE || kind == POPA_RELOCATE; }
    /** Why `cid` cannot do this now, or "" if it can. */
    std::string popActionProblem(int cid, int pid, const std::string& group, int kind, int dstPid) const;
    /** What it costs, in money, now (one-shot) or per turn (a programme). */
    double popActionCost(int cid, int pid, const std::string& group, int kind) const;
    bool issuePopAction(int cid, int pid, const std::string& group, int kind, int dstPid);
    bool cancelPopAction(int cid, int pid, const std::string& group, int kind);
    /** The action ordered or running for this group here, POPA_NONE if none. */
    int  popActionFor(int cid, int pid, const std::string& group) const;
    long long groupPopIn(int pid, const std::string& group) const;
    /** The country whose own people `group` are, other than `notCid`; 0 if none. */
    int  kinStateOf(const std::string& group, int notCid) const;
    /** Where an expulsion from `pid` would send `group`: the nearest province of
     *  its kin state, else the nearest foreign one. 0 if there is nowhere. */
    int  expulsionDestination(int pid, const std::string& group, int cid) const;
    /** A treaty's population exchange: each side's majority people living on
     *  the other side's land go home. Returns {a's people sent to b, b's to a}
     *  as estimates when `apply` is false, as moved when true. */
    std::pair<long long, long long> populationExchange(int a, int b, bool apply);
    void processPopulationActions();
    void executePopOrder(const PopOrder& o);
    void recordRemembrance(int cid, int pid, const std::string& group, int kind,
                           long long dead, long long displaced, const std::string& eventId);
    void popConsequences(int cid, int pid, const std::string& group, int kind);
    /** Historical events: see the table in Game_Population.cpp. */
    void processHistoricalEvents();
    void applyHistoricalEvent(int index, bool byPlayer);
    int  historicalEventCount() const;
    int  historicalEventIndex(const std::string& id) const;
    /** Whether a player may carry this event out in this world: an event with
     *  a killing in it needs Atrocities on. Refusing is always possible. */
    bool historicalEventChoosable(int index) const;
    /** The "?" beside a coercive option: hovering it says the game does not
     *  condone what the option does. Returns whether it is hovered. */
    bool drawPopHelp(float x, float y, float size);
    void drawPopulationActions();                  // the overlay
    void drawPopHelpTip();                         // the "?" text, drawn last so nothing covers it
    Vector2 m_popHelpTipAt{-1.0f, -1.0f};
    static const char* historicalEventTitle(const std::string& id);
    static const char* historicalEventText(const std::string& id);
    void drawRemembrance();
    int   m_popActionsPid = 0;                     // the overlay is open on this province
    std::string m_popActionsGroup;
    int   m_popActionsKind = 0;                    // chosen, waiting for a destination
    float m_popActionsScroll = 0.0f;
    bool  m_showRemembrance = false;
    float m_remembranceScroll = 0.0f;
    struct MpPopOp { int kind = 0, pid = 0, dst = 0; std::string group; bool cancel = false; };
    std::vector<MpPopOp> m_mpPopOps;
    nlohmann::json popStateJson() const;
    void popStateFromJson(const nlohmann::json& j);

    /** A government in exile given ground by treaty: no longer in exile, and
     *  at peace with whoever handed it over. See applyCeasefireTerms. */
    void restoreExileByTreaty(int cid);
    /** The country a deal's ceded ground goes to: `iso` if it names one that
     *  can receive land (any map country, alive, dead or in exile), else
     *  `fallbackCid`. Never a sentinel or a rebel. */
    int  cessionRecipient(const std::string& iso, int fallbackCid) const;
    /** Countries that can be named as a cession's recipient in a deal between
     *  these two: everyone else on the map, exiles first, then by name. */
    std::vector<int> cessionCandidates(int a, int b) const;
    int exileForUprising(const std::vector<int>& faction) const;
    std::vector<int> exileHeldHomeland(const ExileState& e) const;
    bool exileCanBack(const ExileState& e, int backerCid) const;
    bool exileAiWouldBack(const ExileState& e, int backerCid) const;
    void acceptExileAppeal(int exileCid, int backerCid);
    void exileAiChoose(ExileState& e);
    float exilePotential(const ExileState& e) const;
    void exileView(const ExileState& e, ExileBrain::View& v) const;
    void processExiles();
    void writeExileState(nlohmann::json& j) const;
    void readExileState(const nlohmann::json& j);
    Rectangle exilePanelRect() const;
    int exilePanelAppealTarget(const ExileState& e) const;
    void drawExilePanel();
    bool updateExilePanel();
    void exileBecomeSpectator();

    // ── Breaking news (src/Game_News.cpp) ──
    // The world as the news desk last saw it; a story is the difference.
    struct NewsLedger {
        bool valid = false;
        std::map<int, int> provinces;                 // country -> provinces held
        std::set<int> alive, bankrupt, exiles;
        std::set<std::pair<int, int>> wars;           // (lower cid, higher cid)
        std::map<int, int> owner;                     // province -> owner: what changed hands
    };
    // fact: one sentence of what really happened, with real names, written from
    // a template and never by a model; pid: where on the map it happened.
    struct NewsStory { std::string masthead, headline, body, fact, place; int pid = 0; bool ai = false; };
    bool m_newsForce = false;                        // the screenshot tour: run the desk, print the paper
    NewsStory m_newsLlmPending;                      // the facts an AI story is written around
    NewsLedger m_newsLedger;
    std::mt19937 m_newsRng{0x6e657773u};             // its own stream: never simRand
    int m_newsLastTurn = -100;
    int m_newsLlmLastTurn = -100;
    bool newsWanted() const;
    void newsSnapshot(NewsLedger& out) const;
    std::string newsName(int cid) const;
    void newsAfterTurn();
    void pushNewsStory(const NewsStory& story);
    void drawNewsPopup(const PopupEntry& p);
    bool updateNewsPopup();
    // The integration's edition (Game_Llm.cpp): asked off-thread, collected by
    // pumpNews() on the game thread; the template story runs if it fails.
    void requestNewsFromLlm(const std::string& facts, const NewsStory& fallback);
    void pumpNews();

    // ── Pledges & Information (src/Game_Docs.cpp) ──
    struct DocLine {
        enum Kind { Body, Heading, SubHeading, Bullet, Numbered, Continued, Quote, Code, Rule, Gap };
        std::string text;
        int fs = 18;
        Kind kind = Body;
        int indent = 0;
    };
    int m_docIndex = 0;
    float m_docScroll = 0.0f, m_docMaxScroll = 0.0f;
    std::string m_docLayoutKey;
    std::vector<DocLine> m_docLines;
    void layoutDoc(int index, int width);
    void openDocs();
    void drawDocs();
    void updateDocs();
    // The parsed od-events/1 packs. Empty when no pack is loaded, so
    // processEvents() iterates nothing and is a no-op (byte-identical to a world
    // without events). See src/Events.cpp and docs/design/random-events-plan.md.
    enum class EventScope { Global, Country, Province };
    // A flat AND of declarative predicates -- no expressions, so a mod pack
    // cannot execute anything. Grown as needed; -1/0 means "not required".
    struct EventWhen {
        bool ownerReal = true;      // the scope country/owner must be a real country
        long long minPopulation = 0;
        int minIndustry = 0;
        int resourceReq = -1;       // 0 oil,1 gold,2 rubber,3 gem,4 metal; -1 none
    };
    // A single effect. Value is either fixed (`value`) or a draw from the event's
    // own derived stream (`isRand`, integer in [lo,hi]). The vocabulary is a
    // fixed set mapped to existing engine stores; passive ops only for now.
    struct EventEffect {
        enum Op { Treasury, Population } op = Treasury;
        bool isRand = false;
        float value = 0.0f;         // fixed amount when !isRand
        int lo = 0, hi = 0;         // inclusive integer range when isRand
    };
    struct EventDef {
        std::string id;
        uint32_t idHash = 0;        // FNV-1a of id; seeds the derived RNG
        EventScope scope = EventScope::Province;
        float chance = 0.0f;        // per-check probability, own stream
        int weight = 1;             // reserved for weighted selection
        int cooldown = 0;           // min turns before refiring for a scope key
        EventWhen when;
        std::vector<EventEffect> effects;
        std::string title, text;    // flavour, {province}/{owner} interpolated
    };
    std::vector<EventDef> m_eventDefs;
    // Per (eventId<<32 | scopeKey) last-fired turn, for cooldown. NOT persisted:
    // replay re-runs processEvents() each turn and re-fires deterministically, so
    // the stamps rebuild for free (see the plan's Save/replay section).
    std::unordered_map<uint64_t, int> m_eventCooldown;

    // --- Fog of war state (src/Game_Fog.cpp; rules in src/Fog.h) ---
    // All empty, and every accessor answers "visible / the truth", in a world
    // without fog.
    std::unordered_map<int, odfog::Sight> m_fogSight;                       // this turn, shared
    std::unordered_map<int, std::vector<odfog::ProvinceIntel>> m_fogMemory; // last seen, per country
    std::unordered_map<int, std::vector<odfog::SeenShip>> m_fogSeenShips;   // recent sightings
    std::vector<int> m_fogStartOwners;    // the starting atlas, public to all
    std::vector<uint8_t> m_fogCoastal;    // per province, fixed for the world
    std::vector<int> m_fogDisplayOwners;  // what the player's map shows (empty = truth)
    int m_fogTurn = -1;                   // the turn the fog was last computed for

    // --- Sight a mod or a map script granted (gearbox:fog.write) ---
    //
    // A WATCHPOST, NOT A REVEAL. recomputeFog() rebuilds every country's sight
    // from scratch each turn, so a grant that was applied once would vanish on
    // the next recompute. These are held instead and folded in every time, and
    // they are saved with the world -- which is what lets a scenario say "this
    // country has watched the straits since 1936" and have it still be true
    // after a reload.
    //
    // They join the country's OWN sight, so they share one hop to allies
    // exactly as a coast watch does. A spy network (m_intelGrants) is
    // deliberately the other way round and stays private to the spy.
    struct FogGrants {
        std::vector<int> provinces;              // standing sight of a province
        std::vector<odfog::SightCircle> circles; // standing sight of an area
    };
    std::unordered_map<int, FogGrants> m_fogGrants;

    bool fogOn() const { return m_fogOfWar; }
    bool eventsOn() const { return m_events; }
    // Random events (docs/design/random-events-plan.md, src/Events.cpp).
    void loadEventPacks();
    void processEvents();
    // Helpers, all pure in (m_worldSeed, m_turnNumber, deterministic state):
    bool eventLoadPack(const std::string& path);           // parse one od-events/1 pack
    std::vector<uint32_t> eventScopeKeys(const EventDef& e) const; // sorted, stable
    bool eventMatches(const EventDef& e, uint32_t key) const;
    bool eventFires(const EventDef& e, uint32_t key) const;       // derived-stream roll
    void eventResolve(const EventDef& e, uint32_t key);           // apply effects + log
    // The two questions the map's markers ask: is this province / ship out of
    // the PLAYER's sight? False without fog, and false for a spectator.
    bool fogHides(int pid) const {
        return m_fogOfWar && fogCountry(m_playerCountryId) && !provinceVisibleTo(m_playerCountryId, pid);
    }
    bool fogHidesShip(size_t i) const {
        return m_fogOfWar && fogCountry(m_playerCountryId) && !shipVisibleTo(m_playerCountryId, i);
    }
    bool provinceVisibleTo(int cid, int pid) const;
    bool shipVisibleTo(int cid, size_t shipIndex) const;
    // Sight grants (gearbox:fog.write). Each returns whether it changed
    // anything; granting invalidates the fog so the next read recomputes.
    bool fogAddSight(int cid, float x, float y, float radius);
    bool fogRevealProvince(int cid, int pid);
    int  fogClearGrants(int cid);
    int  fogGrantCount(int cid) const;
    std::string fogGrantsBlob() const;
    void loadFogGrants(const std::string& blob);
    int knownOwner(int cid, int pid) const;
    const odfog::ProvinceIntel* intel(int cid, int pid) const;
    bool sharesIntel(int a, int b) const;
    // Does the PLAYER see this country's books -- own, shared, or (Phase 6)
    // a dossier? True without fog.
    bool fogKnowsCountry(int cid) const;
    // The AI's view of another country under fog: nullptr means "read the
    // truth" -- no fog, itself, an intel-sharing partner, a dossier, or
    // OD_FOG_AI_TRUTH set. Cached for the turn. See odfog::estimate.
    const odfog::Estimate* fogEstimate(int observer, int other) const;
    bool fogAiReadsTruth(int observer, int other) const;

    // --- Fog in multiplayer (src/Game_FogNet.cpp): what each seat was told ---
    struct FogProv { int owner = 0; long long pop = 0; int ind = 0, fort = 0;
                     float income = 0, resInc = 0, popInc = 0, popMod = 1.0f; int output = -1; };
    struct FogUnit { int countryId = 0, count = 0; uint8_t type = 0; };
    struct FogShip { double lat = 0, lon = 0; int health = 100, crew = 0, cid = 0; };
    struct FogMirror {
        std::vector<FogProv> prov;
        std::unordered_map<int, std::vector<FogUnit>> armies;
        std::vector<FogShip> ships;
    };
    std::unordered_map<int, FogMirror> m_fogMirrors;   // by seated country, host only
    FogProv fogProvTruth(int pid) const;
    std::vector<FogUnit> fogArmyTruth(int pid) const;
    TurnDelta fogSeatDelta(int cid, FogMirror& m, bool full, const TurnDelta& real);
    std::string fogStateJsonFor(int cid);
    void fogTakeSeatMemory(const std::string& stateJson);
    std::vector<uint8_t> fogSnapshotFor(int cid, const TurnDelta& real);
    bool fogSendSnapshot(uint16_t peerId, int cid);
    int mpCountryOfPeer(uint16_t peerId) const;
    void fogSendTurn(uint32_t turn, const TurnDelta& real);

    // --- Espionage (src/Game_Spy.cpp; fog worlds only) ---
    enum SpyKind : uint8_t { SPY_NETWORK = 0, SPY_DOSSIER = 1 };
    struct SpyOp { int spy = 0, target = 0; uint8_t kind = 0; int launchTurn = 0, resolveTurn = 0; };
    struct IntelGrant { int networkUntil = -1, dossierUntil = -1; };
    std::vector<SpyOp> m_spyOps;
    std::unordered_map<uint64_t, IntelGrant> m_intelGrants;   // spy<<32 | target
    std::unordered_map<int, int> m_counterIntelLevel;         // 0..3, absent = 0
    std::unordered_map<uint64_t, int> m_spyCaught;            // target<<32 | spy -> turn
    bool m_spyTestDone = false;                               // OD_SPY_TEST, once
    static const char* spyKindName(uint8_t kind);
    int counterIntelLevel(int cid) const;
    float counterIntelPoints(int cid) const;
    float counterIntelCost(int cid) const;
    void setCounterIntelLevel(int cid, int level);
    float spyChance(int spy, int target) const;
    float spyCost(int spy, int target, uint8_t kind) const;
    bool spyOpPending(int spy, int target, uint8_t kind) const;
    std::string spyRefusal(int spy, int target, uint8_t kind) const;
    bool launchSpyOp(int spy, int target, uint8_t kind);
    void processSpyOps();
    bool fogNetwork(int spy, int target) const;
    bool fogDossier(int spy, int target) const;
    int spyCaughtTurn(int target, int spy) const;
    void writeSpyState(nlohmann::json& j) const;
    void readSpyState(const nlohmann::json& j);
    int drawSpySection(int cid, int x, int y, int w);
    mutable std::unordered_map<uint64_t, odfog::Estimate> m_fogEstimateCache;
    mutable int m_fogEstimateTurn = -1;
    void drawFoggedProvinceInfo(int pid, int x, int y, int w);
    // Is this map pixel in the player's sight -- on a visible province or
    // inside a coast/radar circle? True without fog.
    bool fogPointVisible(float x, float y) const;
    bool fogPointVisibleTo(int cid, float x, float y) const;
    const std::vector<int>& displayOwners() const;
    float shipRadarPx(const NavyShip& s) const;
    bool fogCountry(int cid) const;
    int fogMaxPid() const;
    void fogBeginWorld();
    void recomputeFog();
    void rebuildFogDisplayOwners();
    void fogPlayerChanged();
    void buildSeaFogMask(std::vector<uint8_t>& mask, int& mw, int& mh) const;
    std::string fogMemoryBlob() const;
    void loadFogMemory(const std::string& blob);
    void fogAfterLoad(const std::string& savePath);
    std::string fogDebugLine() const;
    /**
     * Player opt-in: auto-trade our surplus to allies.
     *
     * Off by default, so a human's goods never leave the country on their own.
     * When the player turns it on (Experimental settings), their country joins
     * the AI countries as a source in processGoodsAutoFlow -- on the same terms,
     * friendly-only and surplus-only, never a gift to a rival. Mirrors
     * Config::autoTradeSurplus, set in applyEconomyEnvironment.
     */
    bool m_autoTradeSurplus = false;
    /**
     * Whether AI countries redistribute surplus goods to friendly partners.
     *
     * On whenever the goods economy is a player setting -- redistribution is
     * part of a working economy, not an extra. The bench keeps it separable:
     * OD_GOODS_AUTOFLOW overrides this, so a sweep can measure goods-on against
     * goods-on-plus-autoflow as two arms. Set in applyEconomyEnvironment.
     */
    bool m_goodsAutoFlow = false;
    /**
     * The share of each turn's surplus raw materials sold automatically, 0-100.
     *
     * ONE DIAL INSTEAD OF TWO MODES. The question was whether deposits should
     * produce materials only (money coming from tax and trade) or materials
     * plus an auto-sold surplus. Both, and every point between: 100 sells
     * everything and reproduces roughly today's economy, 0 sells nothing and
     * makes trade the only way to turn ore into money, and the interesting
     * settings are in the middle.
     *
     * Saved with the world, so a campaign keeps the economy it was started
     * under. OD_AUTOSELL_PCT overrides it for the bench, which needs to sweep
     * this rather than author a world per value.
     *
     * DEFAULTS TO 100 -- a migration choice, not a balance judgment. A default
     * that quietly bankrupts a running campaign on update is a bug report.
     */
    int m_autoSellPct = 100;

    std::unordered_map<int, CountryStockpile> m_countryStockpiles;
    /** Last turn's production, per country. Rebuilt each turn, never accrued. */
    std::unordered_map<int, CountryProduction> m_countryProduction;

    /** What one province's factories make per turn at full input supply. */
    float provinceGoodOutput(int pid) const;
    /** Consumer goods a country's population wants per turn. */
    float countryGoodsDemand(int countryId, int good) const;
    /**
     * How short country `cid` is of good `good` this turn: max(0, demand -
     * stock), the SAME quantity planOutputs allocates against. One accessor so
     * the AI's trade valuation and the economy's own allocator read one number
     * -- a second copy would drift, and the AI would value goods by a figure
     * the economy no longer computes. Zero outside the goods economy.
     */
    float goodShortfall(int cid, int good) const;
    /// What country `cid` wants of good `good` this turn -- the one place need
    /// is computed, so goodShortfall (need-stock) and the auto-flow's surplus
    /// (stock-need) cannot disagree. Zero outside the goods economy.
    float goodNeed(int cid, int good) const;
    /**
     * Surplus goods flow to friendly neighbours short of them, once per turn.
     *
     * The goods economy's distribution gap: the world grows enough food and
     * none of it crosses a border. This moves an AI country's surplus to its
     * allies / NAP / guarantee partners that are short, so aggregate
     * sufficiency becomes actual sufficiency without anyone deciding each
     * transfer -- the same deterministic-resolver shape as autoAssignOutputs.
     *
     * SCOPED TO AI COUNTRIES. The player's goods never auto-leave: a resolver
     * that gave a player's food to an ally they did not choose to feed would
     * bind the player, which is a design choice for the user, not a default two
     * sessions pick. The player keeps manual trade.
     *
     * Behind OD_GOODS_AUTOFLOW, separate from OD_GOODS, so it benches as its
     * own arm. OD_GOODS_RESIDUAL prints the four numbers that say whether a
     * deliberate trade rule has any headroom left after this runs.
     */
    void processGoodsAutoFlow();
    /**
     * Extract, produce, feed, sell. One country, one turn, in that order.
     *
     * ORDER IS THE WHOLE THING. Extraction before production, because a factory
     * may eat what was dug this turn; production before consumption, because
     * the population eats what was made; consumption before the sale, because a
     * country must not sell the bread it needed. Any other order is a different
     * economy, and a subtly wrong one.
     */
    void processProduction(int countryId);
    /**
     * Consumer supply over consumer demand, 0..1+. 1 means fed.
     *
     * Read by getProvinceRebellionChance and by growCountryPopulation, and -- only
     * when OD_WELLFED_ROOM is set -- by wellFedRoom. See the note there: two
     * visible consequences, and no third hidden multiplier, because an economy
     * with one of those stops being explainable to the person playing it.
     *
     * wellFedRoom is why that list grew by one, and it is a BONUS rather than
     * a multiplier: above fed it buys political room, below fed it does
     * nothing at all, so no consequence of hunger is hidden in it. It is also
     * off by default and inert without m_goodsEconomy.
     */
    float livingStandards(int countryId) const;
    /** Assign a province's factories to a good. -1 clears. Rules, not UI. */
    bool setProvinceOutput(int pid, int good, int countryId = -1);
    /**
     * Set what a country holds of one good (raw=false) or raw material
     * (raw=true). Finite and non-negative, or refused. Only in a goods world:
     * a stockpile nothing reads would be a number that means nothing. For a
     * map's starting state; play changes stockpiles through production.
     */
    bool setStockpile(int cid, bool raw, int index, double amount);

    // ── THE MARKET, THE PRIORITY DIAL AND WHAT A SHORTAGE COSTS ──────
    //
    // Game_Goods.cpp, with the numbers in GoodsMarket.h. All of it is inert
    // outside a goods world: no order is taken, the dial is not read, and the
    // combat multiplier is exactly 1, so a money-economy game is untouched.
    //
    // THE MARKET IS AN ORDER BOOK, NOT A SHOP. A player's buy or sell is queued
    // and settles when the turn ends, inside processProduction, after the
    // factories and before the population eats -- so consumer goods bought
    // this turn feed people this turn. Queued rather than instant because the
    // multiplayer host resolves the turn and a client may only send orders;
    // an instant trade would be one the host never heard of.
    struct MarketOrder { int countryId = 0; int item = 0; float qty = 0.0f; };  // qty > 0 buys
    std::vector<MarketOrder> m_marketOrders;            ///< this turn's one-off orders
    std::unordered_map<int, int> m_marketAutoFill;      ///< cid -> goods bought up to need, a bitmask
    std::unordered_map<int, int> m_goodsPriority;       ///< cid -> 0..100; absent is 50
    float m_goodsPrice[8] = {};                         ///< this turn's price per market item
    bool  m_goodsPriceSet = false;
    std::vector<std::array<float, 8>> m_goodsPriceHist; ///< a price per item, oldest first
    std::unordered_map<int, std::vector<std::array<float, 4>>> m_goodsStockHist;  ///< cid -> stock per good
    static constexpr size_t kGoodsHistTurns = 24;

    /** Prices from last turn's world production. After every country's. */
    void updateGoodsMarket();
    /** Sets prices from m_countryProduction if no turn has set them yet. */
    void ensureGoodsPrices();
    /** One country's orders and standing auto-buys, inside processProduction. */
    void settleMarketOrders(int cid, CountryStockpile& pool, CountryProduction& prod);
    /** What one unit costs (buying) or fetches (selling) this turn. */
    float marketUnitPrice(int item, bool buying) const;
    /** Adds to this turn's order for an item; a net of zero removes it. */
    bool queueMarketOrder(int cid, int item, float qty);
    float pendingMarketQty(int cid, int item) const;
    /** This turn's orders, settled at today's prices: money out minus money in. */
    float pendingMarketCost(int cid) const;
    int  goodsPriority(int cid) const;
    void setGoodsPriority(int cid, int priority);
    bool marketAutoFill(int cid, int good) const;
    void setMarketAutoFill(int cid, int good, bool on);
    /** 1 outside a goods world; below 1 while munitions or fuel are short. */
    double goodsShortageCombatMul(int cid, bool attacking) const;
    /** The munitions reserve's cover (0..1) and the share of fuel gone without. */
    void goodsShortageState(int cid, float& munitionsCover, float& unfuelled) const;
    /** One line per shortage in effect, worded for the player. Empty when none. */
    std::vector<std::string> goodsShortageEffects(int cid) const;
    /** Orders, auto-buys, the dial and directed factories, for the host. */
    void mpWriteGoodsOrders(int cid, nlohmann::json& j) const;
    void mpReadGoodsOrders(int cid, const nlohmann::json& j);
    void saveGoodsState(nlohmann::json& j) const;
    void loadGoodsState(const nlohmann::json& j);

    // The screens (Game_Goods.cpp). Icons are made once, on first use.
    Texture2D m_goodsIconTex[9] = {};
    void drawGoodsIcon(int icon, float x, float y, float size, Color tint);
    void unloadGoodsIcons();
    void drawEconomyMarket(Rectangle c);
    void drawEconomyFactories(Rectangle c);
    void drawGoodsShortageChip();
    void generateGoodsMapTable(int good);
    int  m_goodsFactoryScroll = 0;
    int  m_goodsMarketQty = 10;      ///< the step the market's buttons trade in

    // ── WHO RUNS THE ECONOMY, AND HOW MUCH OF IT ────────────────────
    //
    // The answer is the economic compass, not a separate setting, and that is
    // the point: it makes the compass COST something instead of being a place
    // doctrines push you for their own reasons. Moving left buys control and
    // costs liquidity; moving right buys liquidity and costs control.
    //
    // It also means the AI needs no new action to participate. A government's
    // economic system is a consequence of the doctrines it runs, and the
    // politics head already enacts doctrines -- so an AI that nationalises is
    // one that chose Left doctrines, which it can already do. Nothing here
    // widens the policy net.
    /**
     * How far left this country's economy sits, 0 (pure market) to 1 (planned).
     *
     * Straight off the compass economic axis, which runs -100 (left) to +100
     * (right): -100 gives 1.0, dead centre 0.5, +100 gives 0.0.
     */
    float plannedShare(int countryId) const;
    /**
     * How many of a country's factories its government may direct by hand.
     *
     * `plannedShare` of the provinces that have any industry at all. A planned
     * economy directs everything; a free market directs nothing and its
     * capitalists allocate; the middle is Kaiserin's "mix system (where you
     * control certain factories, not all of them)", and it is continuous rather
     * than three buttons.
     */
    int directableFactories(int countryId) const;
    /** How many are directed right now. Pair it with directableFactories(). */
    int directedFactories(int countryId) const;
    /**
     * The share of surplus raw sold automatically, for THIS country.
     *
     * m_autoSellPct is the world's setting; a government's economic system
     * moves it. A planned economy directs materials rather than selling them
     * and must find its money in trade; a market sells its surplus as a matter
     * of course. That is exactly the difference described to us -- "if you're
     * doing a planned economy, money could be used for trade deals or selling
     * your extra resources... if it's a free market economy, then you get most
     * of your money from taxes" -- expressed as one number moving.
     */
    int autoSellPctFor(int countryId) const;
    /**
     * How much of a build's price a fully planned economy pays in materials
     * rather than cash, and how much machinery a unit of that price is.
     *
     * Not 1.0: even a command economy pays wages and buys abroad, and a price
     * that vanished entirely into materials would make money meaningless to the
     * left half of the compass rather than merely scarcer -- which is not what
     * was asked for. Money stays in the game.
     */
    static constexpr float PLANNED_MATERIAL_SHARE = 0.7f;
    static constexpr float MACHINERY_PER_COST     = 0.05f;
    /** The machinery half of a build's price. See PLANNED_MATERIAL_SHARE. */
    float industryMachineryCost(int provinceId, const char* type,
                                int countryId = -1) const;

    // ── WHAT A WAR COSTS IN THINGS ──────────────────────────────────
    //
    // See the tables in BuildCosts.h. Every one of these is money-only when the
    // goods economy is off, so a money-economy game is priced exactly as it was.
    //
    // DOCTRINES ARE THE EXCHANGE RATE, and they reuse the levers that already
    // exist rather than inventing effect names: conscriptionCostPct scales what
    // it costs to ARM (recruits' munitions, shells), maintenanceCostPct scales
    // what it costs to RUN (an army's fuel). So all seventeen mobilisation
    // doctrines gained a second dimension without a line of new plumbing, and a
    // player who reads "recruitment cost -30%" now sees it in both currencies.
    struct WarPrice {
        float money = 0.0f;
        float fuel = 0.0f;
        float munitions = 0.0f;
    };
    /** What one artillery order costs this country, in all three currencies. */
    WarPrice artilleryPrice(const std::string& ammoType, int countryId = -1) const;
    /** What raising `count` men costs this country. */
    /**
     * What raising `count` soldiers of one kind costs, in every currency.
     *
     * The type multiplies money and munitions; it multiplies the POPULATION
     * draw separately, in processRecruitments. Defaulted so every existing
     * caller keeps pricing line infantry, which is all any of them could raise.
     */
    WarPrice recruitPrice(int count, int countryId = -1,
                          TroopType type = TROOP_LINE) const;
    /**
     * Which kinds this country may raise.
     *
     * Line infantry always; everything else needs its research node, found by
     * the node's `troopType` exactly as an ammunition is found by
     * `artilleryType`. One reader, so the panel, the AI and the multiplayer
     * host cannot disagree about what a country is allowed to build.
     */
    std::vector<TroopType> unlockedTroopTypes(int countryId) const;
    bool troopTypeUnlocked(int countryId, TroopType t) const;
    /** Unlocked, and raisable in this province: paratroopers only at an airfield. */
    bool troopTypeRecruitableAt(int countryId, int pid, TroopType t) const;
    /**
     * Raise `count` soldiers of kind `t` in a province `countryId` owns: the
     * kind must be recruitable there, the price (Game::recruitPrice, money and
     * munitions) is charged now, and the men arrive after `turns`. False, and
     * nothing charged, if any of that fails. ONE place for every caller that
     * cannot be trusted to price an order itself -- the multiplayer host and
     * Gearbox's order_recruit -- so neither can raise an army the other refuses.
     */
    bool orderRecruitment(int countryId, int pid, int count, TroopType t, int turns = 1);
    /** Paratroopers `countryId` has stationed in `pid` -- what a drop from there can carry. */
    long long paratroopersAt(int pid, int countryId) const;
    /**
     * Take the materials for a war price, or take nothing at all.
     *
     * ALL OR NOTHING, like queueUpgrade's machinery: a half-paid order is worse
     * than a refused one, and the refusal has to happen before the treasury is
     * touched so a caller cannot leave a country charged for a shell it never
     * got. Money is NOT taken here -- callers own their own treasuries and
     * several of them hold a reference already.
     */
    bool payWarMaterials(int countryId, const WarPrice& p);
    /** Could this country pay the materials? Asks without spending. */
    bool canAffordWarMaterials(int countryId, const WarPrice& p) const;
    /** Give them back. Used by every cancel path. */
    void refundWarMaterials(int countryId, const WarPrice& p);
    /** Refund one artillery order's money and materials together. */
    void refundArtilleryOrder(int countryId, const std::string& ammoType,
                              double& treasury);
    /**
     * "$20" or "$20 4mun 1fuel", plus an optional "N% troops" tail.
     *
     * One function so the button, the dropdown row and the firing line cannot
     * describe the same shell differently. `troopKillPct` below zero omits the
     * tail.
     */
    std::string artilleryPriceLabel(const char* ammoType, int troopKillPct) const;
    /** Reads OD_GOODS / OD_AUTOSELL_PCT and clears the pools. Once per world. */
    void applyEconomyEnvironment();
    void takeNewWorldFog();

    // ── EVERY NEW WORLD IS ITS OWN WORLD ────────────────────────────
    //
    // The turn RNG was a file-static seeded to 1337 and reseeded only by the
    // training and evaluation paths, so EVERY new game a player started ran the
    // identical stream: the same rebellions in the same provinces on the same
    // turns, the same generated names, the same coin flips. A player noticed --
    // "that's the exact same flag generated for the AI Yugoslavia in my world".
    // Determinism is a property the simulation must have; starting from the
    // same number every time is not that property, it is the absence of a seed.
    //
    // THE AI BENCH IS UNAFFECTED, and that is why this is safe to change.
    // --eval-ai and --train-ai never call startNewGame; they drive the async
    // loader directly and seed the stream themselves from their own seed
    // argument. Only the paths a PERSON starts a world through choose one at
    // random, and OD_WORLD_SEED pins even those -- which is what a player
    // reporting a reproducible bug will need.
    unsigned int m_worldSeed = 0;
    /**
     * Whether the seed in m_worldSeed was deliberately set to be REUSED, as
     * opposed to being left there by the last game.
     *
     * chooseWorldSeed used to reuse any non-zero m_worldSeed, which made every
     * new game after the first in a session play the identical world -- the AI
     * doing the same thing each time, the exact complaint. A leftover value is
     * not a request to reuse it. The timing harness and the bench seats DO want
     * reuse, so they set this; chooseWorldSeed consumes it, and an ordinary new
     * game, which never sets it, draws fresh entropy every time.
     */
    bool m_seedPinned = false;

    /**
     * This world has just been made, and nothing has happened in it yet.
     *
     * A saved game restores its own politics; a NEW one is entitled to differ
     * from the last new one, which is what the world seed is for. Set when the
     * seed is chosen and cleared the moment it has been spent, so loading a
     * save later in the same session cannot be jittered a second time.
     */
    bool m_freshWorld = false;
    /**
     * How far a fresh world may move a country's politics, on the -100..100
     * compass the map ships.
     *
     * WHY THIS AND NOT A NEW MAP. The starting position IS the map file --
     * the same countries, the same borders, the same flags every time -- and
     * the seed only ever reached the turn RNG, so two new games differed in
     * what HAPPENED and not in what they started as. Reported as "the saves are
     * still deterministic, observed especially by the flags", and the flags are
     * exactly the tell: a flag is drawn from a country's identity, an identity
     * is classified from this compass, so a compass that never moves is a flag
     * that never changes.
     *
     * Bounded on purpose. 18 of 200 is enough to carry a country that sits near
     * a threshold across it -- which is where the interesting ones sit -- and
     * small enough that a map's design still describes the world it made. A
     * free-for-all would not be a new game of the same scenario, it would be a
     * different scenario.
     */
    static constexpr float FRESH_WORLD_COMPASS_JITTER = 18.0f;
    void jitterStartingPolitics();    /**
     * Pick this world's seed and start its stream.
     *
     * Order: an explicit OD_WORLD_SEED wins, then a seed a caller has already
     * set on m_worldSeed (the headless simulator pins one so its timings stay
     * comparable), then genuine entropy.
     */
    void chooseWorldSeed();
    /**
     * Directs every factory nobody has directed. See the note on the definition:
     * a deterministic resolver rule, not a neural decision, and the reason the
     * goods economy is playable the turn it is switched on.
     */
    void autoAssignOutputs(int countryId, const CountryStockpile& pool);
    /** Units of `good` the pool could make. Asks without spending. */
    float recipeFeasible(const CountryStockpile& pool, int good) const;
    /// Like recipeFeasible, but a FIXED input the country lacks can be bought from
    /// the world market with treasury (at RAW_MARKET_MARKUP over the sell floor).
    /// This is what lets a metal-poor, cash-rich country make machinery. The
    /// `any` input is NOT bought -- it is never the binding, location-bound one.
    float recipeFeasibleWithMarket(const CountryStockpile& pool, int good,
                                   double treasury, int countryId) const;
    /// Top up `pool`'s FIXED inputs for making `want` units of `good` by buying
    /// the shortfall from the world market, deducting the cost from the country's
    /// treasury (bounded by it) and recording it in `prod`. Only in a goods world
    /// with the raw market on.
    void buyFixedInputsForGood(int countryId, CountryStockpile& pool, int good,
                               float want, CountryProduction& prod);
    /// Raw world market on (OD_RAW_MARKET, default on in a goods world).
    bool m_rawMarket = true;
    /** Takes the materials for `units` of `good`, substitutables largest-first. */
    void consumeRecipe(CountryStockpile& pool, int good, float units) const;
    /**
     * What specialising this province would cost, and in what.
     *
     * `resource` may be null or empty to mean "whatever is best here", which
     * is what the bulk brush's Optimal setting passes. No side effects: the
     * confirm panel totals a hundred of these before a penny is spent.
     */
    /** `countryId` below zero means the local player. See upgradeQuote. */
    bool specializationQuote(int pid, const char* resource,
                             float& cost, std::string& outResource,
                             int countryId = -1) const;
    /** Queue one province's specialization and pay for it. */
    bool queueSpecialization(int pid, const char* resource, int countryId = -1);
    mutable std::unordered_map<int, CountryIncomeSnapshot> m_countryIncomeCache;

    // ── THE RESEARCH EFFECT TABLE, SUMMED ONCE INSTEAD OF PER LOOKUP ──
    //
    // getResearchEffect took the field as a STRING and answered it by walking
    // all 98 research nodes, doing an unordered_set<std::string> lookup per
    // node and then up to seventeen string comparisons to decide which member
    // to add. Game_Economy alone calls it 23 times, Game_TurnLogic 10, and the
    // turn runs them per country -- so a profile of processTurn had
    // __hash_table<string>::find, _platform_memcmp and murmur2_or_cityhash as
    // three of its four hottest entries, about 14% of the turn spent hashing
    // and comparing string literals.
    //
    // So the field resolves to an INDEX once per call, every node's effects
    // land in one array in one pass, and the pass is cached per country.
    //
    // VALIDATED BY SIZE, NOT BY AN INVALIDATION HOOK. m_countryResearched is
    // mutated in fifteen places across six files and nothing ever erases from
    // it -- it only gains entries or is cleared wholesale -- so the size of the
    // set the sums were built from is enough to know they are still current,
    // and there is no hook to forget to call. The uncached path is kept for a
    // country with no entry of its own, which is the player's UI rather than
    // the turn loop.
    //
    // The node order is unchanged, so the floats are bit-identical -- which the
    // decision hash checks (journal 373).
    static constexpr int kEffectCount = 23;
    static int effectFieldIndex(const std::string& field);   // -1 if unknown
    static void addNodeEffects(const ResearchNode& n, float* out);
    struct ResearchEffectSums {
        size_t builtFrom = (size_t)-1;      // the researched-set size it used
        float v[kEffectCount]{};
    };
    mutable std::unordered_map<int, ResearchEffectSums> m_researchEffectCache;
    std::unordered_map<int, std::vector<CountryIncomeSnapshot>> m_incomeHistory;
    std::string m_mapDate;
    /**
     * Which scenario this is, for data keyed by scenario: the map archive's
     * filename stem ("1914", "map"). NOT the display name, which is
     * translated and which an author may change without meaning to rekey
     * their data, and not m_mpMapId, which single-player never sets.
     */
    std::string m_scenarioKey;
    /**
     * What this world was last loaded with. Rewritten on every save.
     *
     * Read back on load and compared against what is running, so the game can
     * say "this world was built with a mod you no longer have" -- which it
     * previously had no way to know. See src/WorldProvenance.h.
     */
    odprov::Provenance m_provenance;
    /** What the last load found missing. Empty when everything matched. */
    odprov::Mismatch m_provenanceMismatch;
    /** The mods running now, as the save records them. */
    std::vector<odprov::ModRecord> runningMods() const;

    /** The titular culture per country, and the turn it was worked out. */
    mutable std::unordered_map<int, std::string> m_titularGroup;
    mutable int m_titularTurn = -1;
    // ─── Industry in state hands. See src/Nationalisation.h ───────────────
    /** Per country, the specialities it holds or is letting go of. */
    std::map<int, std::vector<odnat::Holding>> m_nationalised;
    /** Whether the mechanic is switched on at all. */
    static bool nationalisationOn();
    /** How many specialities this country may hold, from its compass. */
    int nationalisationCap(int countryId) const;
    /** The ramp for one speciality, 0 when it is not held at all. */
    float nationalisationRamp(int countryId, const std::string& resource) const;
    /** Take one into state hands. False if the cap is full or it is already held. */
    bool nationalise(int countryId, const std::string& resource);
    /** Let one go. It decays rather than stopping. False if it was not held. */
    bool releaseNationalised(int countryId, const std::string& resource);
    /** One turn of ramp movement for every country, and the cap enforced. */
    void stepNationalisation();
    /** The ramp that applies to THIS province, by its specialisation. 0 if none. */
    float provinceNationalisationRamp(int provinceId) const;
    /** The level-weighted share of this country's industry in state hands. */
    float nationalisedIndustryShare(int countryId) const;
    /** The state-industry panel on the politics screen. */
    void drawStateIndustry();

    /** Catalogue entries mods have added. See src/ModContent.h. */
    odcontent::Registry m_modContent;
    /** Append mod-added doctrines to m_allPolicies. Called after initPolicies. */
    void applyModDoctrines();
    /** Tints and labels mods have put on the map. See src/ModRenderLayer.h. */
    odrender::Layer m_modRenderLayer;
    /** Draw the mods' tints and labels. Does nothing when none are set. */
    void drawModRenderLayer(const std::function<Vector2(Vector2)>& worldToScreen) const;
    /** Screen effects mods have asked for. See src/ModEffectLayer.h. */
    odeffect::Layer m_modEffects;
    /**
     * Where the frame is drawn when a mod holds the SCREEN target.
     *
     * OFF UNLESS ASKED. With no screen effect live, beginFrameCapture returns
     * before it touches anything and the frame goes straight to the back
     * buffer exactly as it always did -- so a session without an effect mod
     * cannot be affected by any of this, which is the only basis on which
     * redirecting the whole frame is a reasonable thing to do.
     */
    RenderTexture2D m_fxTarget{};
    bool            m_fxCapturing = false;
    /** Redirect the frame into m_fxTarget. Right after BeginDrawing. */
    void beginFrameCapture();
    /** Resolve it to the screen through the effect. At the top of endFrame. */
    void endFrameCapture();
    /**
     * Move the effects toward what mods asked for. Once a frame, beside the
     * audio pump, and from the FRAME path rather than from update(): an effect
     * that only advanced while the game was unpaused would freeze mid-fade on a
     * menu, which is the one moment the player most wants it gone.
     */
    void advanceModEffects();
    /**
     * The player's switch, applied to the layer and saved.
     *
     * One function because three rows reach it -- the arrow keys, the row's
     * arrows and the reset button -- and the setting means nothing until it has
     * reached the layer.
     */
    void setModScreenEffects(bool on);
    /** Map-script commands mods have claimed. See src/ScriptCommands.h. */
    odscript::Registry m_scriptCommands;
    /** Fields mods have added to countries. See src/CountryFields.h. */
    odcountry::Store m_countryFields;
    /** Who governs each country. Empty unless the party rules are on. */
    std::unordered_map<int, odparty::Legislature> m_countryParties;
    std::unordered_map<int, long long>& m_provincePopulations = m_world.provincePopulations;  // moved into m_world (item 4)
    /**
     * Men a province can still be asked for: its population less whatever is
     * already on order there.
     *
     * Recruiting DEDUCTS population when the order resolves, so a province is
     * a finite pool that refills only through the population growth on ethnic
     * policy options (see popGrowthPerTurn). The subtraction of pending orders
     * is what stops one turn's worth of decisions from spending the same
     * people several times over -- with the per-module action cap lifted, a
     * country could otherwise place eight orders in a turn against a pool that
     * none of them had reduced yet, and raise 160% of a province.
     */
    long long availableManpower(int provinceId) const;
    std::unordered_map<int, Vector2> m_provinceCompass;
    std::unordered_map<int, std::vector<MinorityGroup>>& m_provinceMinorities = m_world.provinceMinorities;  // item 4
    std::unordered_map<std::string, Color> m_minorityColors;
    int m_playerCountryId = 0;
    std::vector<int> m_playableCountryIds;
    /// Scenario-local codes no map offers as a seat. See the definition.
    static bool countryWithheldFromPlay(const std::string& isoA3);
    int m_countrySelectIndex = 0;
    float m_countrySelectScroll = 0;
    int m_pendingCountryId = 0;
    std::unordered_map<int, float> m_countryBalances;
    std::vector<int>& m_provinceCountryLookup = m_world.provinceCountryLookup;  // ownership; moved into m_world (item 4)

    /**
     * How much GROUND each province actually covers, indexed by province id.
     *
     * Cos(latitude)-weighted raster area, not a pixel count. The maps are
     * equirectangular: 8192 px spans 360 degrees of longitude and 4096 spans
     * 180 of latitude, so a pixel at 70N covers about a third of the ground a
     * pixel at the equator does. Counting pixels would hand every arctic
     * province a third again more land than it has, and industryCapacity()
     * reads this as land.
     *
     * Filled in buildPopulationLookups' existing full-map pass -- it already
     * walks every pixel (for the province areas), so this costs one add per
     * pixel and one float per province rather than a second traversal. Unlike
     * m_provincePixels (one int per map PIXEL, 128 MB, built lazily) this is one
     * float per PROVINCE, so it is a few kilobytes and can simply always exist.
     */
    std::vector<float> m_provinceAreaArray;
    /** Ground covered by a province, 0 when the map has not been walked yet. */
    float provinceArea(int pid) const {
        return (pid > 0 && (size_t)pid < m_provinceAreaArray.size())
                   ? m_provinceAreaArray[pid] : 0.0f;
    }

    // ─── Province ownership index ────────────────────────────────────────
    //
    // cid -> the province ids that country owns.
    //
    // Everything that used to ask "which provinces does country X hold?"
    // answered it by walking the ENTIRE province map and testing each one, and
    // several of those walks sat inside a per-country loop. refreshIncomeCache
    // did it twice per country, processRebellions once, and the AI's economy
    // and war executors once each per decision -- so a 50-country map paid for
    // a couple of hundred full-map scans every single turn. Measured on a
    // 30-country self-play map that was the largest single cost in the turn
    // loop, several times the neural net it was supposedly waiting on.
    //
    // Rebuilt once at the top of each turn and spliced on every conquest, so a
    // per-country pass is O(that country's holdings).
    std::unordered_map<int, std::vector<int>> m_countryProvinces;
    /** Full rebuild from current province ownership. O(provinces). */
    void rebuildCountryProvinceIndex();
    /**
     * One province changed hands: move it between the two lists.
     *
     * Call it beside every ownership write. Missing a call costs correctness
     * only until the next turn's rebuild, but a caller that hands back a
     * province the index still lists will see it skipped by the ownership
     * re-check every consumer does.
     */
    void reindexProvinceOwner(int pid, int oldOwner, int newOwner);
    /**
     * Move a province's pixels between the two owners' render lists.
     *
     * Was a copy-pasted lambda in each of the two movement resolvers, with a
     * comment in one pointing at the other. Ownership bookkeeping belongs
     * beside reindexProvinceOwner, which is the other half of the same write.
     */
    void transferCountryPixels(int pid, int newOwner, int oldOwner);
    /**
     * Province ids `cid` is believed to own -- a candidate set, not a
     * guarantee. Consumers re-check `prov.countryId` because a conquest
     * earlier in the same turn can leave a stale entry behind.
     */
    const std::vector<int>& provincesOf(int cid) const;
    std::unordered_map<int, int>& m_provinceConquestTurn = m_world.provinceConquestTurn; // turn# conquered; moved into m_world (item 4)
    std::unordered_map<int, int> m_conqueredProvincePrevOwner; // previous owner of conquered province (for ongoing war debuff)
    // Alignment points the minorities of a conquered province hold against the
    // owner that took it, on top of their national alignment. See
    // updateOccupationAnger().
    std::unordered_map<int, float>& m_provinceOccupationAnger = m_world.provinceOccupationAnger;  // item 4
    std::vector<long long> m_provincePopArray;
    // There is no per-pixel owner array and no per-country pixel list any
    // more (64 MB and ~95 MB): ownership is per province, so a pixel's owner
    // is m_provinceCountryLookup[its province], and a country's pixels are its
    // provinces' pixels (pixelsOwnedBy, m_provincePixels).
    //
    // What survives is how MANY pixels each list held, because two things read
    // that and they are not rendering: the AI's territory-share input
    // (AISystem f[9], count / world total) and transferCountryPixels(), which
    // returned early while the lists were empty -- before building
    // m_provincePixels, which isProvinceCoastal(), portAnchor() and ship
    // placement answer from. The counts move at exactly the points, and under
    // exactly the conditions, that the lists did; see those sites.
    std::vector<size_t> m_countryPixelCount;
    /// Pixels on a province edge: the only ones the distance field's seed test
    /// has to look at. Province shapes are fixed for a map; see Game_Loading.cpp.
    std::vector<uint32_t> m_provinceEdgePixels;
    /// Each province's bounding box on the province image, by id (x0 > x1 for
    /// none). Filled in the load's full-map pass; 16 bytes a province.
    struct PixelBox { int x0 = INT32_MAX, y0 = INT32_MAX, x1 = -1, y1 = -1; };
    std::vector<PixelBox> m_provinceBounds;
    /** The box round a set of provinces, from m_provinceBounds: no pixel is
     *  visited. False when none of them has any pixels. */
    bool boundsOfProvinces(const std::vector<int>& pids, int& x0, int& y0, int& x1, int& y1) const;
    /// One province's pixels in raster order -- m_provincePixels' entry when
    /// that index has been built, otherwise found by scanning the province's
    /// box. Game logic asks this, never m_provincePixels directly: the index is
    /// built on demand (claims view, first conquest, never in training), and
    /// answering "no pixels" until then made every province land-locked.
    std::vector<int> pixelsOfProvince(int pid) const;
    /// Every map pixel `cid` owns now, in raster order: its provinces' pixels,
    /// found by scanning the area those provinces cover (centre +- twice the
    /// radius bounds each one). For the panels that paint a country; builds
    /// nothing that outlives the call, and in particular not m_provincePixels.
    std::vector<int> pixelsOwnedBy(int cid) const;
    /**
     * One province's pixels as runs of consecutive raster indices.
     *
     * The same pixels in the same order as the int-per-pixel list it replaces
     * -- iterating one yields exactly the indices that list held -- in a
     * fraction of the space: one run for each row a province crosses rather
     * than four bytes for every pixel, which was ~45 MB of a dedicated
     * server's memory once the first conquest built them all.
     */
    struct PixelRuns {
        std::vector<uint32_t> start, len;
        size_t count = 0;
        size_t size() const { return count; }
        bool empty() const { return count == 0; }
        void push(uint32_t i) {
            if (!start.empty() && start.back() + len.back() == i) ++len.back();
            else { start.push_back(i); len.push_back(1); }
            ++count;
        }
        struct iterator {
            const PixelRuns* r; size_t run; uint32_t k;
            int operator*() const { return (int)(r->start[run] + k); }
            iterator& operator++() { if (++k >= r->len[run]) { ++run; k = 0; } return *this; }
            bool operator!=(const iterator& o) const { return run != o.run || k != o.k; }
        };
        iterator begin() const { return {this, 0, 0}; }
        iterator end() const { return {this, start.size(), 0}; }
        std::vector<int> expand() const {
            std::vector<int> out;
            out.reserve(count);
            for (int i : *this) out.push_back(i);
            return out;
        }
    };
    std::unordered_map<int, PixelRuns> m_provincePixels;
    /// Whether the renderer holds the current m_gradientDist; cleared when the
    /// field is rebuilt, so the 32 MB goes across only when a border moved.
    bool m_borderDistanceSent = false;
    std::vector<uint8_t> m_gradientDist; // distance-to-border (0-255, capped at ~30)
    // Set by reindexProvinceOwner whenever a province changes hands; cleared
    // by rebuildGradientField(), once per turn that actually moved territory
    // rather than every frame -- and then only around the provinces that moved.
    bool m_gradientDirty = false;
    /// What m_gradientDist was last built from, so a turn that moved a few
    /// borders rebuilds the field only around them. Valid while the raster
    /// generation and edge list still match; otherwise the next build is full.
    struct GradientBasis {
        uint64_t rasterGen = 0;
        size_t edgeCount = 0;
        std::vector<int> owners;        ///< displayOwners() at the build
        std::vector<int> edgeBox;       ///< pid -> x0,y0,x1,y1 of its edge pixels
    } m_gradientBasis;
    void buildGradientFieldFull();
    /// computeCountryLabels' province adjacency scan, kept per raster. See
    /// ensureAdjacencyScan.
    struct AdjacencyScan {
        uint64_t rasterGen = 0;
        int w = -1, h = -1;
        std::vector<std::pair<int, int>> pairs;   ///< directed, first occurrence, scan order
    } m_adjacencyScan;
    void ensureAdjacencyScan(int w, int h);

    /**
     * Fill m_provinceNeighbors if it is empty, from the cached raster scan and
     * each province's own countryId -- the adjacency a map script can ask for
     * before the centres the labels pass needs exist. See the long note at the
     * definition; computeCountryLabels() remains the authoritative build.
     */
    void ensureProvinceNeighbors();
    void rebuildGradientField();
    void generatePopulationTexture(int countryId, int prevCountryId);
    void generatePoliticalTexture();
    void buildPopulationLookups();

    // ── Live province geometry (morph) ──────────────────────────────────────
    //
    // Reshape a province while the game runs: pixels are reassigned on the
    // raster and every geometry cache + texture is re-derived. This is mode A
    // (reshape only) -- the SET of province ids never changes; split/merge is a
    // later mode layered on the same pixel core.
    //
    // Whether a morph may claim pixels of ANOTHER country's province:
    //   Allow -- it can, which moves the national border (the claimed ground
    //            becomes the target province's country's territory);
    //   Keep  -- it may not, so the reshape is confined to provinces of the
    //            target's own country and cross-country pixels are left alone.
    enum class MorphBorders { Allow, Keep };
    /**
     * Reassign `pixels` (row-major linear indices) to province `targetId`.
     * Sea pixels and pixels already owned by the target are skipped; the border
     * rule filters the rest. Returns how many pixels actually moved. On a
     * non-zero result the geometry caches and textures are rebuilt.
     */
    size_t morphProvince(int targetId, const std::vector<uint32_t>& pixels,
                         MorphBorders borders = MorphBorders::Allow);
    /** Re-derive the geometry caches and GPU layers after a raster edit, WITHOUT
     *  touching population, conquest or occupation state. See buildPopulationLookups. */
    void rebuildMorphedGeometry();
    /**
     * The map-raster pixel indices covered by an SVG-ish path (M/L/H/V/Z,
     * absolute and relative; curves are not yet flattened). The path's
     * coordinates are DEGREES -- x = longitude (-180..180), y = latitude
     * (90..-90) -- so a shape reads the same whatever the map's resolution.
     * Even-odd fill across subpaths, so holes work. The input for a script or
     * mod `morph`; pair with morphProvince.
     */
    std::vector<uint32_t> rasterizeMapPath(const std::string& svgPathD) const;
    /**
     * Raise (toLand) or sink a set of map pixels on the terrain raster. Sinking
     * also clears their province to 0, so the political layer does not keep
     * painting drowned ground in its old owner's colour; raised sea is bare land
     * until a morph puts a province on it. Re-derives the geometry caches.
     */
    void terrainEdit(const std::vector<uint32_t>& pixels, bool toLand);
    /** Map edits made this turn (morph / terrain), moved into the TurnDelta when
     *  it is built so they persist in saves and reach multiplayer clients. */
    std::vector<MapEditDelta> m_pendingMapEdits;
    /** Append a map edit to m_pendingMapEdits as row-major RLE runs. */
    void recordMapEdit(uint8_t kind, int target, std::vector<uint32_t> px);
    int m_lastPopCountryId = -1;

    // Moved into sim::WorldState (REWORK_PLAN item 4); reference-alias into
    // m_world so existing m_relations call sites are unchanged.
    std::unordered_map<std::string, std::unordered_map<std::string, CountryRelation>>& m_relations = m_world.relations;
    /** speaker -> hearer -> what the hearer thinks the speaker's word is worth. */
    std::unordered_map<std::string, std::unordered_map<std::string, float>> m_credibility;
    /** Claims still inside the window conduct can disprove them in. */
    std::vector<SpokenClaim> m_openClaims;
    /**
     * How many times somebody's word has been caught short, and how low it ever
     * got. Kept because the CURRENT credibility cannot answer the question the
     * eval needs answering: forgiveness runs every turn, so a run that caught
     * two liars early reports a serene 1.000 three hundred turns later and
     * looks exactly like a run where the checks never fired once.
     */
    long long m_credibilityHits = 0;
    float m_credibilityLow = 1.0f;
    long long m_realConquests = 0;   // see noteRealConquest
    // Naval routing diagnostics: how many ship moves were stopped by land
    // before covering any meaningful distance. See processNavyMovement.
    long long m_navMoves = 0, m_navBlocked = 0;
    // OF THE BLOCKED ONES, HOW MANY WERE ORDERED ONTO DRY LAND IN THE FIRST
    // PLACE. "Stopped dead by land" has two quite different causes -- a route
    // that had to round a headland and could not, and a destination that was
    // never at sea -- and only the second is the order's fault. The AI aims at
    // enemy PORT PROVINCE CENTRES, which are land pixels, so this separates
    // "the router is weak" from "the target was never reachable by anything".
    long long m_navDestOnLand = 0;
    // ...and how many were at sea but not in THIS ship's sea. The third case
    // is the honest one: water, same body, and the straight line between still
    // clips a headland, which is the router's job rather than the order's.
    long long m_navDestOtherSea = 0;
    // Landing orders the resolver threw away because the hull was not close
    // enough to the province CENTRE. The AI's own landing test measures to the
    // water beside the harbour, so the two can disagree about the same hull --
    // and when they do, an invasion that the AI believes it launched simply
    // never happens. Counted so the amphibious funnel has the missing stage.
    long long m_navLandingsOutOfRange = 0;
    /// Embarkation outcomes (see processEmbarkations): orders dropped for want
    /// of a boat or water, orders under one crew, and units actually loaded.
    long long m_navEmbarkNoBoat = 0;
    long long m_navEmbarkTooSmall = 0;
    long long m_navMenEmbarked = 0;
    long long m_navEmbarkWrongSea = 0;      // hull within 50 px but on another sea
    long long m_navGridLandDisagree = 0;    // nav cell reported as land: grid/raster mismatch
    long long m_navBoatMovesArrived = 0;    // loaded-boat move orders that reached their waypoint list end
    long long m_navBoatMovesStuck = 0;      // loaded-boat move orders erased for making no progress
    long long m_navEngagements = 0, m_navSinkings = 0;
    long long m_navTransportsSunk = 0, m_navCrewDrowned = 0;
    void generateRelationsTexture(int countryId, int prevCountryId);
    int m_lastRelationsCountryId = -1;
    std::vector<Color> m_countryRelationColors;
    std::unordered_map<int, ProvinceResources>& m_provinceResources = m_world.provinceResources;  // item 4
    int m_activeResourceIdx = 0;   // 0=oil, 1=gold, 2=rubber, 3=gemstones, 4=metal; 5-8 the goods (goods map view)
    static constexpr int kGoodsMapBtnW = 36;   ///< the goods map view's icon buttons
    /// The resource view's deposit buttons: 80 wide, 70 in a goods world so
    /// the goods buttons after them stop short of the date.
    int resourceButtonW() const { return m_goodsEconomy ? 70 : 80; }
    // ONE resource layer in memory, not five.
    // The resource view's colour table and which resource it holds (-1: none).
    // Rebuilt by generateResourceTexture() when the player switches resource.
    std::vector<Color> m_resourceTable;
    int m_resourceTableIdx = -1;
    void generateResourceTexture();
    void generateResourceTextureFor(int resIdx);
    static constexpr const char* RESOURCE_NAMES[5] = {"Oil", "Gold", "Rubber", "Gemstones", "Metal"};

    std::unordered_map<int, ProvinceIndustry>& m_provinceIndustry = m_world.provinceIndustry;  // item 4
    static std::string toRoman(int n);
    static std::string formatBalance(float val);
    static constexpr const char* ROMAN_NUMERALS[11] = {"", "I", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X"};

    // Moved into m_world (REWORK_PLAN item 4); reference-alias into m_world.
    std::unordered_map<int, std::vector<ArmyUnit>>& m_provinceArmies = m_world.provinceArmies;

    std::unordered_map<int, PortInfo>& m_provincePorts = m_world.provincePorts;  // item 4
    std::unordered_map<int, std::vector<int>> m_provinceNeighbors;
    // Moved into sim::WorldState (REWORK_PLAN item 4); reference-alias into m_world.
    std::vector<NavyShip>& m_ships = m_world.ships;

    // Ship selection state
    std::vector<int> m_selectedShipIndices;
    Vector2 m_dragSelectStart{0, 0};
    bool m_isDragSelecting = false;
    float m_shipPanelScroll = 0.0f;
    int m_shipListFocusIndex = -1;  // -1 or index within m_selectedShipIndices for list highlight
    std::vector<int> m_countryShipIndices;
    int m_countryShipIndex = -1;
    void buildCountryShipList(int shipIdx);
    void cycleShip(int direction);
    // The ship counterpart to flyToProvince. Cycling ships moved the selection
    // but left the camera where it was, so stepping through a navy scrolled a
    // list while the map sat still.
    void flyToShip(int shipIndex);

    // ─── Claims system ────────────────────────────
    std::unordered_map<std::string, std::vector<int>> m_claims;  // claimer ISO -> claimed province IDs
    /// Districts drawn in the map editor, by owner ISO. Read once, when a
    /// country first needs districts -- see ensureDefaultDistrict().
    std::unordered_map<std::string, std::vector<District>> m_authoredDistricts;
    std::unordered_map<int, std::vector<std::string>> m_claimsByProvince;  // province ID -> list of claimant ISOs
    bool m_showClaims = false;
    int m_lastClaimsCountryId = -1;
    void generateClaimsTexture();
    void clearClaimsView();
    bool isCountryInvolvedInClaims(int countryId, int claimantCid);
    // m_claims and m_claimsByProvince are one fact stored twice, and every
    // caller used to open-code both halves. Sites that forgot the reverse index
    // left the claims panel, the unrest maths and the rebellion odds reading a
    // claim the claimant no longer had. Every write goes through these.
    void grantClaim(const std::string& claimantIso, int pid);
    void revokeClaim(const std::string& claimantIso, int pid);
    // Load-time repair: a claim on a province the claimant already owns.
    void dropSelfOwnedClaims();

    // ─── Claims overlay panel ─────────────────────
    bool m_inClaims = false;
    int m_claimsTab = 0;          // 0=My Claims, 1=Claims on Me, 2=Disputed
    int m_claimsScroll = 0;
    bool m_claimsEditMode = false;
    std::vector<int> m_claimsEditToAdd;
    std::vector<int> m_claimsEditToDrop;
    std::vector<int> m_claimsPendingAdd;   // claims queued for addition on next turn
    std::vector<int> m_claimsPendingDrop;  // claims queued for removal on next turn
    int m_claimsPovIndex = 0;     // selected POV country index for "Claims on Me"
    std::vector<std::string> m_claimsPovList; // claimant ISOs with claims on player
    int m_claimsMapSrcX = 0, m_claimsMapSrcY = 0;   // pan offset for inline map
    float m_claimsMapZoom = 1.0f;                     // zoom level for inline map
    bool m_claimsMapDragging = false;
    int m_claimsMapDragPrevX = 0, m_claimsMapDragPrevY = 0;
    bool m_claimsOverlayDirty = true;
    Texture2D m_claimsPanelTex{};   // full-map claims overlay texture for the panel
    void drawClaimsTab();

    std::unordered_map<int, PoliticalCompass> m_countryCompass;

    std::vector<Policy> m_allPolicies;
    // JSON data loaded from .odmap archive (loaded in-memory, never written to disk)
    std::unordered_map<std::string, std::string> m_odmJsonData;
    /// What each country did, if this map says so. Empty for maps without a
    /// history.json, which is every map that shipped before this existed.
    ///
    /// NOT m_history: that name is taken by the save-browser and the timelapse,
    /// which are a different feature entirely.
    history::Doctrines m_countryDoctrines;
    std::unordered_map<int, std::string> m_rebelFlagSvgs; // rebel CID → SVG string

    std::unordered_map<std::string, std::vector<std::string>> m_startingPolicies; // isoA3 -> [policyId]

    // THE DOCTRINES HELD, implementing + active, and countryId -> indices
    // into that list. Reached through activePolicies() and
    // countryActivePolicyIndices(), never directly: inside a simultaneous
    // decision that has enacted or repealed something they answer from the
    // decision's own copy (see Game::policyViewForWrite), so the deciding
    // country sees its own change and every other country, on any thread,
    // reads the list as the turn began.
    std::vector<ActivePolicy> m_activePoliciesStore;
    std::unordered_map<int, std::vector<int>> m_policyIndicesStore;
    struct SimPolicyView {
        const Game* owner = nullptr;
        int cid = -1;
        size_t baseSize = 0;
        std::vector<ActivePolicy> list;
        std::unordered_map<int, std::vector<int>> indices;
    };
    static thread_local SimPolicyView* t_policyView;
    std::map<int, std::unique_ptr<SimPolicyView>> m_simulPolicyViews;   // by cid
    SimPolicyView* policyView() const {
        return (t_policyView && t_policyView->owner == this) ? t_policyView : nullptr;
    }
public:
    std::vector<ActivePolicy>& activePolicies() {
        SimPolicyView* v = policyView(); return v ? v->list : m_activePoliciesStore;
    }
    const std::vector<ActivePolicy>& activePolicies() const {
        const SimPolicyView* v = policyView(); return v ? v->list : m_activePoliciesStore;
    }
    std::unordered_map<int, std::vector<int>>& countryActivePolicyIndices() {
        SimPolicyView* v = policyView(); return v ? v->indices : m_policyIndicesStore;
    }
    const std::unordered_map<int, std::vector<int>>& countryActivePolicyIndices() const {
        const SimPolicyView* v = policyView(); return v ? v->indices : m_policyIndicesStore;
    }
    // Before a write inside a simultaneous decision: give the decision its
    // own copy, once. A no-op outside one.
    void policyViewForWrite(int cid);
    // After the decisions: every copy's changes reach the shared list, in id
    // order -- the layout a sequential pass would have made.
    void applySimulPolicyViews();
public:

    // Policy UI state
    int m_policyTab = 0;        // 0=Available, 1=Implementing, 2=Active, 3=Analysis
    int m_policyScroll = 0;
    int m_selectedPolicyIdx = -1;
    int m_policiesEnactedThisTurn = 0;
    std::unordered_set<std::string> m_openFolders; // expanded folder names in Available tab
    /**
     * The doctrine search box: what has been typed, and whether it has focus.
     *
     * Forty-five doctrines in five collapsible folders is more than a player
     * will scroll through to find the one they half-remember the name of.
     * Matching runs over the name, the description and the folder, so "upkeep"
     * finds the doctrines that touch it even though none is called that.
     */
    /** The doctrine search box, drawn on Available, Implementing and Active. */
    void drawPolicySearchBox(Vector2 mouse, int startY);
    /** Does this doctrine match the current search? Name, text and tradeoffs. */
    bool policyMatchesSearch(const Policy& pol) const;
    std::string m_policySearch;
    bool m_policySearchFocus = false;
    int m_analysisHotspotScroll = 0;
    int m_analysisMinorityScroll = 0;
    int m_analysisHotspotCount = 0;
    std::vector<std::pair<int, Rectangle>> m_analysisGoToButtons;

    std::vector<EthnicPolicyCategory> m_ethnicPolicyCategories;

    // ── Minority policy is a COUNTRY's policy, not the world's ──────────
    //
    // Both of these used to be keyed on the minority name alone. One table for
    // the whole map meant a single government's treatment of, say, the
    // Kortorians was the treatment every government gave them, and only the
    // player could edit it — so every AI country's rebellion risk (alignment
    // feeds straight into getProvinceRebellionChance) was being driven by a
    // screen the AI could not reach. Keying on the country makes minority
    // policy something each government owns, answers for, and can be judged on.
    //
    // countryId -> minority name -> one option index per category.
    std::unordered_map<int, std::unordered_map<std::string, std::vector<int>>> m_ethnicPolicies;
    // countryId -> minority name -> cumulative alignment drift, always within
    // +/-MINORITY_DRIFT_LIMIT. See addMinorityDrift for why the bound is on the
    // stored value rather than on the reader.
    std::unordered_map<int, std::unordered_map<std::string, float>> m_minorityAlignmentDrift;

    // Per-country starting minority ethnic policy defaults (isoA3 -> minorityName -> option indices)
    std::unordered_map<std::string, std::unordered_map<std::string, std::vector<int>>> m_startingMinorityPolicies;

    int m_selectedEthnicity = -1;
    int m_ethnicTabScroll = 0;
    int m_flyToLockTimer = 0; // prevents hover selection override during fly-to
    int m_blockLeftPanTimer = 0; // prevents MapRenderer click handler after Go-to

    /** One doctrine, from one JSON object. Shared by the data file and mods. */
    void parsePolicyJson(const nlohmann::json& p, Policy& policy);
    void initPolicies();
    void initCountryCompass();
    void applyStartingPolicies();
    void updatePolicies();  // called each turn
    bool canCountryEnactPolicy(int countryId, const Policy& p) const;
    /**
     * canCountryEnactPolicy, plus "the AI is allowed to know this exists".
     *
     * A separate function rather than a check inside canCountryEnactPolicy,
     * because that one also answers for the PLAYER and a mod's doctrine being
     * invisible to the AI must not make it unavailable to a human. Every AI
     * site goes through this, so a fourth one cannot forget the rule.
     */
    bool aiMayEnactPolicy(int countryId, const Policy& p) const {
        return p.aiVisible && canCountryEnactPolicy(countryId, p);
    }
    /**
     * Why this country cannot enact this doctrine, or "" if it can.
     *
     * canCountryEnactPolicy is this asking whether it found anything, so the
     * greyed-out button and the sentence under it can never disagree about the
     * reason -- which they did: the screen blamed conflicting doctrines for
     * every refusal, including the many that were really about the treasury.
     */
    std::string policyBlockReason(int countryId, const Policy& p) const;
    /// True when either doctrine names the other. Incompatibility is a property
    /// of the pair, so declaring it on one side is enough; see the definition.
    bool policiesConflict(const std::string& a, const std::string& b) const;
    /// Display names of every doctrine that conflicts with @p p, both directions.
    std::vector<std::string> conflictingPolicyNames(const Policy& p) const;
    void enactPolicy(int countryId, const std::string& policyId, int targetProvince = -1, const std::string& targetMinority = "");
    void cancelPolicy(int activePolicyIndex);
    void applyPolicyEffects(int countryId);
    // How much of a doctrine's advertised effect is actually in force, 1.0 or
    // more. One function, because every effect site must scale by the same
    // number or the mechanic is half-on. See Game_Policies.cpp.
    float policyTenure(const ActivePolicy& ap) const;
    // What a doctrine actually costs this turn: full price once it is in force,
    // and the part of it already built while it is still being implemented.
    // Every site that sums or refunds a doctrine's bill goes through this.
    float policyUpkeep(const ActivePolicy& ap, const Policy& p) const;
    // ── POLITICAL ROOM, AND THE STOCK OF WHAT WAS NOT USED ──
    //
    // A government may commit this share of gross income to politics --
    // doctrines, minority settlements and pacification together. ONE
    // definition, read by the AI's offer gate and by the capital accrual
    // alike: a stock that banks "unspent room" measured against a different
    // ceiling from the one that refuses would be a stock of nothing.
    static constexpr float kPoliticsShare = 0.25f;

    /// What this country has already committed to politics, per turn.
    static float politicsCommitted(const CountryIncomeSnapshot& inc);
    /// The ceiling on that, this turn, including anything banked.
    float politicsCeiling(const CountryIncomeSnapshot& inc, int countryId) const;
    /// Extra political room a country earns by feeding its people. Never negative.
    float wellFedRoom(const CountryIncomeSnapshot& inc, int countryId) const;
    /// Whether living standards buy political room at all.
    bool wellFedRoomOn() const;
    /** Whether a consumer shortfall slows population growth. On by default. */
    bool hungerGrowthOn() const;
    /// Unspent political room this country has banked. 0 unless the rule is on.
    float politicalCapital(int countryId) const;
    /// One turn's arithmetic on the bank. Pure, so it can be tested directly.
    static float bankAfterTurn(float bank, float share, float committed);
    /// Bank what politics did not use, or draw on the bank. Once per turn.
    void updatePoliticalCapital(int countryId);
    /**
     * The ethnic unrest a province carries, from its minority breakdown.
     *
     * One function, because this is the only place a province's groups are
     * combined and the question of HOW they combine is the mechanic. See the
     * definition for what the sum was measured to be worth.
     */
    float ethnicUnrestOf(int provinceId, int countryId) const;
    /// Whether the worst-treated group sets ethnic unrest, rather than the sum.
    bool minorityWorstOn() const;

    /// Remove the save a map load created, if this run never played it.
    void dropAutoCreatedSave();
    /// Whether political capital accumulates at all.
    bool politicalCapitalOn() const;

    /// Whether the commitment rules (tenure and the phased bill) are switched on.
    bool doctrineCommitment() const;

    // ── ASSIMILATION ──
    /**
     * Move a slice of every minority's share toward the country's own culture.
     * One phase of processPopulation; does nothing unless the rule is on.
     * See src/Game_Assimilation.cpp for why alignment gates it.
     */
    void assimilateMinorities();
    /** The country's largest culture by population. Cached once per turn. */
    const std::string& titularGroupOf(int countryId) const;
    /** Assimilation points per turn: research plus doctrines. 0 when off. */
    float assimilationRate(int countryId) const;
    /** Whether indoctrination converts anyone at all. */
    bool assimilationOn() const;

    /**
     * Apply the income levers and set `cs.total`.
     *
     * ONE function because the sum it ends with is written in THREE places --
     * projectIncome, computeCountryIncome and refreshIncomeCache -- and three
     * copies of a modifier is a plan for two of them to drift. See the
     * definition for what each lever means and where the meanings come from.
     */
    void applyIncomeLevers(CountryIncomeSnapshot& cs, int countryId) const;

    /**
     * What this country's doctrines contribute toward its pacification bill.
     *
     * `effects.pacification_cost` is advertised by seven shipped doctrines as
     * a GAIN -- Secret Police says "Pacification budget +10/turn" in its own
     * tradeoffs -- and was parsed into Policy::effect.pacificationCost and read
     * by NOTHING. Every one of those doctrines charged its cost_per_turn and
     * delivered nothing for it. The same fault as maintenanceCostPct and
     * navyCostPct, in the half of a doctrine's definition no tool audited.
     *
     * A rebate, not extra suppression. The field is named for the cost and the
     * label says "budget", so it buys the same suppression for less money and
     * leaves the rebellion resolver -- which is tuned, and whose terms are not
     * savings -- untouched.
     *
     * Behind OD_PACIFICATION_REBATE; returns 0 with the flag off, so the bill
     * is bit-identical to what it was.
     */
    float pacificationRebate(int countryId) const;

    /**
     * How many men one province may raise in a turn.
     *
     * `pool` is what the caller counts as available there, which is not the
     * same on both sides: the panel reads the province population, the AI reads
     * availableManpower, which nets off orders already placed this turn. That
     * difference is deliberate and is not this function's to reconcile.
     *
     * IT EXISTS BECAUSE THE CAP WAS WRITTEN TWICE. The panel multiplied
     * pop/5 by conscriptionPct and by an unrest factor; the AI used a bare
     * pop/5. So fifteen doctrines and eight research nodes sold manpower --
     * Mass Mobilisation at +45% -- to the player alone, and no AI has ever
     * raised a man more for any of them. A rule that lives in Game_Render
     * binds the local player and nobody else.
     *
     * Behind OD_AI_RECRUIT_CAP. With the flag off the AI gets pool/5 exactly
     * as before and the player gets the panel's own formula, so nothing moves.
     */
    long long recruitCap(long long pool, int provinceId, int countryId) const;

    void shiftCountryCompass(int countryId, float econDelta, float socDelta);
    // ── WHO GOVERNS ──
    /**
     * Build every country's legislature: real parties from data/parties.json
     * where this scenario and country have them, generated otherwise.
     * Idempotent, and a no-op unless the rules are on. See src/Parties.h.
     */
    void loadParties();
    /**
     * Apply one turn of the ruling party's pull to every government compass.
     * Called from updatePoliticalIdentities, which already runs once a turn
     * after policy effects and is where the compass is read -- so a party that
     * moves it can restyle the country in the same turn.
     */
    void applyPartyPull();
    /** Who governs `countryId`, or nullptr. */
    const odparty::Party* rulingParty(int countryId) const;
    /** Whether the party rules are on at all. */
    bool partiesOn() const;
    /**
     * Rename and restyle countries whose government has moved far enough.
     * Once a turn, after policy effects have shifted the compass. See
     * PoliticalIdentity.h.
     */
    void updatePoliticalIdentities();
    float getCountryUnrest(int countryId) const;
    void drawPoliciesTab();
    void updatePoliciesTab();
    void drawPoliticalCompass(int x, int y, int size, int countryId, bool showPopAverage = true);
    void drawAnalysisTab();
    float getProvinceRebellionChance(int provinceId) const;
    float getProvinceRebellionChance(int provinceId, int countryId) const;
    /** How well `minorityName` is disposed toward `countryId`'s government, 0-100. */
    float getMinorityAlignment(int countryId, const std::string& minorityName) const;
    /** The same, for the part of that group living in `provinceId`: national
     *  alignment less any occupation anger held there. */
    float getMinorityAlignmentIn(int provinceId, int countryId, const std::string& minorityName) const;
    /** Occupation anger in `provinceId` against `countryId`, 0 if none. */
    float occupationAngerAt(int provinceId, int countryId) const;
    /** Grow it while the war over a province goes on, let it fade in peace. */
    void  updateOccupationAnger();
    static constexpr float OCCUPATION_SHOCK = 25.0f;      // on the turn it is taken
    static constexpr float OCCUPATION_WAR_PER_TURN = 5.0f; // while still at war over it
    static constexpr float OCCUPATION_FADE_PER_TURN = 2.5f; // once it is not
    /**
     * Alignment change per turn implied by `countryId`'s current option set.
     *
     * The policy dial alone, so it is bounded by the option table and nothing
     * else -- which is what AISystem's trend bounds and validity mask rely on
     * to ask "is there anywhere left to move". Not what the player is shown:
     * for that see getMinorityAlignmentTrend.
     */
    float getMinorityPolicyRate(int countryId, const std::string& minorityName) const;
    /**
     * Everything that moves alignment per turn: the policy dial plus the
     * standing penalty for holding conquered ground in a live war. The one
     * definition, used both by the turn resolver that applies it and by the UI
     * that reports it, so the number shown is the number that happens.
     */
    float minorityDriftPerTurn(int countryId, const std::string& minorityName) const;
    /**
     * What alignment will actually change by next turn, which is
     * minorityDriftPerTurn clipped by the drift bound -- zero once a minority
     * is pinned at 0 or 100, because that is what the player will observe.
     */
    float getMinorityAlignmentTrend(int countryId, const std::string& minorityName) const;
    /** Add to a minority's stored drift, keeping it inside the bound. */
    void addMinorityDrift(int countryId, const std::string& minorityName, float delta);
    // Alignment is 50 + drift, clamped to 0..100, so drift beyond this bound
    // could not show up on the bar. Storing it anyway is what made repression
    // irreversible; see addMinorityDrift.
    static constexpr float MINORITY_DRIFT_LIMIT = 50.0f;
    /**
     * The option `countryId` has chosen for `minorityName` in category `ci`.
     *
     * Falls back to the category's default when the country has never touched
     * it, which is the same "or the default" dance four separate call sites
     * used to open-code — including one that got it subtly wrong by treating a
     * short option vector as "no entry" for every category rather than for the
     * missing ones.
     */
    int ethnicPolicyOption(int countryId, const std::string& minorityName, size_t ci) const;
    /** Set one category, creating a fully defaulted row for the country if needed. */
    void setEthnicPolicyOption(int countryId, const std::string& minorityName,
                               size_t ci, int option);
    /** Every category's default, in order. Used to seed a country's first row. */
    std::vector<int> defaultEthnicPolicyOptions() const;
    void initEthnicPolicyCategories();
    void drawEthnicTab();
    void updateEthnicTab();
    void applyEthnicPolicyEffects(int countryId);
    void growCountryPopulation(int countryId);

    // ─── Menu background ──────────────────────────
    Texture2D m_menuBgTex{};
    Image m_menuBgSource{};   ///< the land/sea map's red channel, at most 4096 wide
    int m_menuBgTexW = 0;
    int m_menuBgTexH = 0;
    float m_menuBgScroll = 0.0f;
    std::vector<BgParticle> m_menuParticles;

    // ── The line beside the title, and the weather ──
    //
    // See src/Splash.h for the date rules and data/splashes.json for the lines.
    // Loaded once; the line is chosen once per launch and then held, because a
    // splash that re-rolled every frame would strobe.
    odsplash::Splashes m_splashes;
    std::string m_splashLine;      // "" when there is nothing to say
    std::string m_splashFall;      // "snow" | "confetti" | "bats" | ""
    odweather::Weather m_weather;  // Game_Weather.cpp
    std::vector<odweather::Ledge> m_weatherLedges;   // named by what drew the menu, once a frame
    void loadSplashes();
    void updateFallingParticles();
    void drawFallingParticles(bool front);
    /// Something the weather can lie on or hang from. In window coordinates.
    void addWeatherLedge(const std::string& name, Rectangle r, bool catches = true, bool hangs = true,
                         float deepest = 13.0f);
    void addWeatherWord(const std::string& name, const Font& font, const char* text,
                        Vector2 at, float size, float spacing);
    float m_menuParticleTimer = 0.0f;
    std::vector<bool> m_menuBgLandPixels; // 1D bool array of land mask at rendered size
    std::vector<std::pair<int,int>> m_menuBgLandCoords; // list of (x,y) land pixels for fast spawning
    int m_menuBgPixelsW = 0;
    int m_menuBgPixelsH = 0;
    int m_menuBgInitScreenW = 0;
    int m_menuBgInitScreenH = 0;
    void initMenuBackground();
    
    std::vector<ResearchNode> m_researchNodes;
    std::unordered_map<int, std::unordered_set<std::string>> m_countryResearched;
    float m_researchCamX = 0, m_researchCamY = 0;
    float m_researchZoom = 1.0f;
    bool m_researchDragging = false;
    int m_researchDragPrevX = 0, m_researchDragPrevY = 0;
    int m_researchScroll = 0;
    float m_researchAllocation = 0.25f;
    float m_pacificationAllocation = 0.0f;
    int m_researchHoveredNode = -1;
    /**
     * A research group: one project, its share of the budget, and whether it
     * walks its branch on its own.
     *
     * A country used to have exactly one project, so every technology in the
     * game queued behind every other one. Groups make research a question of
     * ALLOCATION rather than of order -- which is the interesting question, and
     * the one an industrialised country actually faces.
     */
    struct ResearchGroup {
        int  activeNode  = -1;     ///< index into m_researchNodes, -1 = idle
        int  sharePct    = 50;     ///< its claim on the turn's points
        bool autoAdvance = false;  ///< follow the branch until a real choice
        int  lastNode    = -1;     ///< what it finished, so it knows where it is
    };
    static constexpr int RESEARCH_GROUPS_MAX = 3;
    // Recomputed ONCE A TURN. Both the unlock and the panel that explains it
    // ask per frame, and answering honestly means a pass over every province of
    // every country -- O(countries x provinces) sixty times a second.
    mutable int m_rgroupCacheTurn = -1;
    mutable std::unordered_map<int, float> m_rgroupPerMillion;
    mutable std::unordered_map<int, float> m_rgroupGross;
    mutable float m_rgroupMedian = 0.0f;
    mutable float m_rgroupMedianGross = 0.0f;
    void rebuildResearchCapacity() const;

    /**
     * The research groups an AI country runs beyond its first.
     *
     * GROUP 1 IS m_countryResearchActive, and is not repeated here: it is the
     * node the policy net armed, the one its mask and its features read. This
     * holds the others, which the net never chooses and never sees.
     *
     * That division is the whole design. Teaching the net to run three
     * programmes means changing what its research actions MEAN -- mask bits
     * 9-11 are gated on the country being idle -- and this file already records
     * what that costs: the research-focus fix is correct, measured, and still
     * OFF by default because re-aiming those bits cost every frozen model
     * (265->220, 238->189). So the net keeps deciding exactly what it decided
     * before, and the extra groups fill themselves.
     */
    struct ExtraResearchSlot { int activeNode = -1; int invested = 0; };
    std::unordered_map<int, std::array<ExtraResearchSlot, RESEARCH_GROUPS_MAX - 1>>
        m_countryResearchExtra;
    ResearchGroup m_researchGroups[RESEARCH_GROUPS_MAX];
    int m_researchGroupSel = 0;    ///< the group the tree assigns a click to

    /**
     * How many groups this country can run: 1, 2 or 3.
     *
     * ON INCOME PER HEAD, NOT ON SIZE. A second laboratory is not something a
     * country affords by being large -- it is something it affords by having
     * surplus per person, which is what an industrial society has and a big
     * agrarian one does not. Measured on the 1939 map at turn 40, gross income
     * per million people: China 0.37, the British Empire 1.49, the USSR 1.50,
     * the USA 5.09, France 6.86, Finland 21.5, Switzerland 64.1. The spread is
     * two orders of magnitude and it separates exactly the way the theme wants.
     *
     * ONE IS ALWAYS AVAILABLE. A country that can research at all can research
     * something; the ratio only ever adds.
     */
    int researchGroupsUnlocked(int countryId) const;
    /** The ratio the unlock is decided on, exposed so the panel can show it. */
    float researchIncomePerMillion(int countryId) const;
    /** What the middle country of the world manages, this turn. */
    float researchMedianPerMillion() const;
    float researchMedianGross() const;
    float researchGross(int countryId) const;

    /**
     * HOW BIG THE ECONOMY IS, GATED BY HOW POOR THE PEOPLE ARE.
     *
     * Both halves are measured as multiples of the WORLD MEDIAN rather than in
     * absolute figures, and that part is not negotiable: absolute thresholds
     * were tried first, calibrated cleanly against 1939 and 1914, and then read
     * 0.0 for every country on a save whose provinces carry populations three
     * orders of magnitude larger. A mod or a procedural generator may scale
     * population and money however it likes, so a constant here would silently
     * hand every country in such a world one group forever while explaining the
     * shortfall in units that world does not use.
     *
     * WHAT DECIDES IT IS SIZE. Purely per-head was tried and was wrong, and the
     * case that proves it is the British Empire: on income per head it sits at
     * 0.86x the median and earned ONE group, below Switzerland's three. That is
     * a measure of how developed a country is, and a research programme is not
     * bought with development -- it is bought with the absolute size of an
     * industrial base. On the 1939 map, gross income against the median of
     * 34.3: the USA 30.3x, France 27.2x, the British Empire 19.9x, the USSR
     * 11.9x, Germany 6.2x. The great powers are unmistakable on this axis and
     * invisible on the other one.
     *
     * AND PER HEAD IS THE GATE, which is where it belongs and what it was
     * always described as: "if the income compared to amount of people is way
     * too low, we still have only one science group." China has the fifth
     * largest economy on the map at 5.3x the median and 0.21x the median per
     * head -- an enormous economy spread so thin it supports one programme. The
     * gate catches exactly that, and leaves Britain (0.86x) and the USSR
     * (0.87x) alone.
     */
    /**
     * THE SHARES SUM TO 100 ACROSS THE UNLOCKED GROUPS. Always, for everybody.
     *
     * A budget whose parts do not add to the whole is not a budget, and the
     * three sliders were each independently 0-100: two groups could both be
     * set to 90% and the panel would show a country spending 180% of its
     * research. Nothing was actually overspent -- the points were normalised
     * before they were paid out -- which is worse, not better, because the
     * numbers on screen then meant nothing and quietly disagreed with what the
     * game did.
     *
     * Moving one share pushes the difference onto the others in proportion to
     * what they already hold, so the group being dragged does what it is told
     * and the rest keep their relative standing.
     */
    void normaliseResearchShares(int changed);
    /**
     * Re-pack the player's groups when the economy stops supporting as many.
     * A selection left in a group that is no longer unlocked is otherwise
     * invisible, unfunded and unselectable until a reload rebuilds the groups
     * -- so a dropped slot's research appears to vanish. See the definition.
     */
    void compactPlayerResearchGroups();

    static constexpr float RGROUP2_GROSS_MULT   = 2.0f;
    static constexpr float RGROUP3_GROSS_MULT   = 5.0f;
    static constexpr float RGROUP_POVERTY_MULT  = 0.5f;
    /** Points per turn this group gets, after the shares are normalised. */
    int researchGroupPoints(int groupIndex, int totalPoints) const;
    /**
     * The one node this group could advance to with no judgement call.
     *
     * Returns -1 when there is a decision to make (more than one node is open
     * on the branch) or nothing left (the branch is finished). Both mean the
     * same thing to an auto-advancing group: stop, and let the player look.
     */
    int researchAutoNext(int groupIndex, int countryId) const;
    int m_researchPoints = 0;
    int m_researchTab = 0; // index into catKeys[] in Game_Research.cpp
    float m_researchSliderHold = 0; // timer for slider hold
    void initResearchTrees();
    void drawResearchTab();
    void updateResearch(int countryId);
    bool hasResearched(const std::string& nodeId, int countryId = -1) const;
    /**
     * Mark a node researched, with everything it depends on. A sibling in the
     * same mutex group already researched blocks it (and stops the walk there),
     * as it would block a researcher. The load-time unlock of built
     * infrastructure and a map script's starting research both use this.
     * Returns whether the node is researched afterwards.
     */
    bool grantResearch(int countryId, const std::string& nodeId);
    void addResearchPoints(int countryId);
    void dumpResearchCapacity();
    
    // ─── Rebellion System ─────────────────────────
    int m_nextRebelCid = 60000;
    std::unordered_map<int, float> m_countryPacification;
    /**
     * Political room a government banked by not using it.
     *
     * Absent means zero, so an old save and a quiet country read the same and
     * neither needs a migration. See updatePoliticalCapital.
     */
    std::unordered_map<int, float> m_politicalCapital;

    // ─── Districts ──────────────────────────────────────────────────────────
    /**
     * How each country divides itself up. Empty means undivided, which is the
     * state every existing save is in and the state this game has always been
     * in -- see pacificationFactor for why that costs nothing.
     */
    std::unordered_map<int, std::vector<District>> m_districts;

    /**
     * What multiplies a country's pacification for one province.
     *
     * ONE for an undivided country, and one for a district whose share of the
     * budget matches its share of the ground. That is the property that makes
     * this feature additive rather than a rebalance: a player who never opens
     * the Districts tab plays the game they were playing, and the AI that never
     * draws a district is unaffected.
     */
    float pacificationFactor(int countryId, int provinceId) const;

    /// Which district a province is in, or -1. Linear; districts are few.
    int districtIndexOf(int countryId, int provinceId) const;
    /// The whole country in one district, which is what an undivided one means.
    void ensureDefaultDistrict(int countryId);
    /// Repaint the district colours for one country into the shared overlay
    /// texture. Country-scoped rather than world-scoped -- see the definition.
    /// How much smaller the district overlay is than the political map it sits
    /// on. It is drawn into a panel a few hundred pixels wide; full resolution
    /// bought detail nothing could see and cost 134 MB a repaint.
    static constexpr int DISTRICT_OVERLAY_DIV = 2;
    void rebuildDistrictOverlay(int cid, int texW, int texH);
    /**
     * A name for a district, taken from the ground it holds.
     *
     * "District 2" tells a player nothing and is the same on every map. A
     * district is a PLACE, so it is named after the largest province in it,
     * with a word for what kind of place -- and which word is a property of the
     * MAP rather than of the game, so a world of oblasts is not also a world of
     * counties. The choice is deterministic in the map's own name, so the same
     * world always uses the same vocabulary and a generated world gets one of
     * its own.
     */
    /// The place a district is named after: its majority people's, else the
    /// country's own. English and RNG-free -- see the definition.
    std::string districtPlaceName(int countryId, const std::vector<int>& provinces) const;
    std::string suggestDistrictName(int countryId, const std::vector<int>& provinces,
                                    bool forceDirection = false) const;
    /// What to draw for a district: the player's own words if they typed
    /// any, else the canonical name rendered into the current language.
    std::string districtDisplayName(const District& d) const;
    /**
     * The same name, made unique among that country's districts.
     *
     * Two districts called "Mongol County" is what happens without this, and it
     * happened immediately: a people spread across both halves of a country
     * lends its name to both, and so does "Central" when a country is round.
     * `skipIndex` is the district being renamed, which must not collide with
     * itself.
     */
    std::string uniqueDistrictName(int countryId, const std::string& base,
                                   int skipIndex,
                                   const std::vector<int>& provinces = {}) const;
    /// The word this map uses for a region. See suggestDistrictName.
    const char* districtWordForMap() const;
    /// How much of a district one people must hold before it lends its name.
    static constexpr double DISTRICT_NAME_MAJORITY = 55.0;
    /**
     * Every province a country owns sits in exactly one of its districts.
     *
     * Called after ground changes hands, because a conquest that left provinces
     * in nobody's district would police them with nobody's budget -- and a
     * district still holding ground its country has lost would spend on it.
     */
    void reconcileDistricts(int countryId);
    /// The shares always add to 100, like the research groups. See normaliseResearchShares.
    void normaliseDistrictShares(int countryId, int changed);
    /// Every district the same share, to the point rather than to the province.
    void splitDistrictSharesEqually(int countryId);
    /// Shares proportional to the ground each district holds, which makes
    /// every pacification factor 1.0. See the definition.
    void splitDistrictSharesBySize(int countryId);
    /**
     * An AI country's own districts, drawn as a reflex rather than by the net.
     * See the definition for why that division is deliberate.
     */
    void updateAIDistricts(int countryId);

    /**
     * Whether a doctrine is the kind of thing a DISTRICT can run.
     *
     * Most are not, and saying so is the honest version of this feature. A
     * compass shift, an immigration rate or a minority growth rate is a fact
     * about a country, and "half the country is 20 points more authoritarian
     * than the other half" is not a state this game models. What a district
     * genuinely governs is the ground and the people standing on it, so the
     * doctrines it may run are the ones whose effect is already per-province:
     * the ones that reduce unrest.
     */
    /// Regional law, loaded once from data/district_laws.json. See DistrictLaw.
    std::vector<DistrictLaw> m_districtLaws;
    void loadDistrictLaws();
    const DistrictLaw* districtLawById(const std::string& id) const {
        for (const auto& l : m_districtLaws) if (l.id == id) return &l;
        return nullptr;
    }
    /// The laws in force where this province is, summed. Zero when undivided.
    struct DistrictLawEffect { float unrestPct = 0, incomePct = 0, growthPct = 0; };
    DistrictLawEffect districtLawsAt(int countryId, int provinceId) const;

    /**
     * A doctrine's unrest reduction, IN THE UNITS THE REBELLION SUM USES.
     *
     * `unrest_reduction` is stored as a fraction -- Secret Police is 0.05 --
     * and every display multiplies it by 100 to advertise "5%". The resolver
     * did not: it subtracted 0.05 from a figure that has to clear a floor of
     * 6.0 to matter, so every "reduces unrest" doctrine in the game did
     * NOTHING. A hundredfold unit mismatch, diagnosed in
     * docs/review-response-2026-08.md, recorded there as fixed, and still in
     * the tree -- the field that document says it renamed does not exist.
     *
     * One function so the resolver and the label cannot drift apart again.
     */
    static float policyUnrestPct(const Policy& p) {
        // OD_UNREST_UNIT_OLD restores the mismatch, so the measurement that
        // justifies this can be repeated rather than believed. Bench, same
        // binary and same model in both arms: 72 -> 121, survival 49 -> 87.
        if (OD_ENV("OD_UNREST_UNIT_OLD")) return p.effect.unrestReduction;
        return p.effect.unrestReduction * 100.0f;
    }
    /**
     * What a country pays per turn for the regional laws its districts run.
     *
     * PER PROVINCE, so a law costs what it costs to administer: the same law
     * over twice the ground is twice the money. That is also what keeps a
     * district from being a way to buy a national effect cheaply.
     */
    float districtPolicyCost(int countryId) const;
    /// Small countries stay undivided, which is identical to having no districts.
    static constexpr int AI_DISTRICT_MIN_PROVINCES = 8;
    /// Redrawn this often, staggered by country id.
    static constexpr int AI_DISTRICT_REVIEW_TURNS = 5;
    /// How much trouble in its worst province before an AI pays to police it.
    static constexpr float AI_PACIFY_RISK_BAR = 12.0f;
    /// And the most of its income it will ever put into that.
    /// The share of GROSS income an AI country in real trouble will find for
    /// suppression even with nothing spare. See updateAIDistricts.
    /// The most of its gross income an AI country will commit to regional law.
    /// A share rather than a sum: an AI treasury is near zero as a matter of
    /// course, so a rule gated on cash in hand is a rule that never fires --
    /// this is priced the way upkeep is priced.
    static constexpr float AI_DLAW_MAX_SHARE = 0.03f;
    /// The average rebellion chance in a district at which an AI government
    /// reaches for regional law. Well under the pacification bar beside it,
    /// which measurement showed sat above the entire distribution.
    static constexpr float AI_DLAW_RISK_BAR = 1.5f;
    static constexpr float AI_PACIFY_FLOOR = 0.05f;
    static constexpr float AI_PACIFY_MAX = 0.12f;

    void drawDistrictsTab();

    // ─── Country profile ────────────────────────────────────────────────────
    /**
     * What a country chooses to publish about itself.
     *
     * A profile shows the things anybody can see -- how big it is, how long it
     * has existed, what it flies -- and then whatever this country has decided
     * to open its books about. Publishing is a DECISION with a consequence: a
     * country whose published figures look good attracts people to it, and one
     * that publishes bad figures advertises them. That is the whole reason the
     * fields are optional rather than simply absent.
     */
    enum DisclosureBit : unsigned {
        DISCLOSE_EXPENSES  = 1u << 0,   ///< what it spends money on
        DISCLOSE_DOCTRINES = 1u << 1,   ///< which doctrines are in force
        DISCLOSE_TREASURY  = 1u << 2,   ///< what it held at the start of last turn
        /**
         * The regional laws each of its districts runs.
         *
         * THAT a country is divided is public: borders are visible and so are
         * the districts drawn on them, and the profile shows the division and
         * the budget split without asking. HOW each district is governed is
         * not -- a curfew in one province and a tax holiday in another is the
         * kind of thing a government says out loud or does not.
         */
        DISCLOSE_DISTRICT_LAWS = 1u << 3,
        /**
         * FOG WORLDS ONLY. Without fog these are public anyway -- the graphs
         * on every profile -- so the rows are offered only where publishing
         * them tells anybody something they could not already see.
         */
        DISCLOSE_POPULATION = 1u << 4,
        DISCLOSE_INCOME     = 1u << 5,  ///< gross income and expenses, as graphs
        DISCLOSE_ARMY       = 1u << 6,  ///< men under arms
    };
    std::unordered_map<int, unsigned> m_countryDisclosure;
    /// What it held when the previous turn began, which is what it may publish.
    std::unordered_map<int, double> m_treasuryLastTurn;
    bool discloses(int cid, unsigned bit) const {
        auto it = m_countryDisclosure.find(cid);
        return it != m_countryDisclosure.end() && (it->second & bit) != 0;
    }
    /**
     * How much a country's published figures pull people toward it, 0 upward.
     *
     * Nothing published, nothing gained -- and a country that publishes a
     * deficit or an empty treasury gets nothing either, because the pull comes
     * from the FIGURES rather than from the act. Read by the migration pass.
     */
    float disclosureAppeal(int cid) const;
    /// The same reckoning, for a hypothetical set of published fields. The AI
    /// asks THIS rather than re-deriving "are my figures good" -- one reader.
    float disclosureAppealFor(int cid, unsigned bits) const;
    /// An AI country decides what to publish: a field goes out if it flatters.
    void updateAIDisclosure(int countryId);
    /// An AI country passes regional law in the district that needs it.
    void updateAIDistrictLaws(int countryId);
    /**
     * A script's override of how many research programmes a country may run.
     *
     * 0 (or absent) means the economy decides, which is the normal rule. A
     * scenario that wants the Manhattan Project to be a thing only one country
     * can do, or wants a backward power held to a single programme however
     * rich it gets, says so here -- see `set country.ISO.research_groups`.
     */
    std::unordered_map<int, int> m_scriptResearchGroups;
    /// How often an AI country reconsiders. Publishing is a standing posture,
    /// not a monthly announcement, so it does not flip with every wobble.
    static constexpr int AI_DISCLOSURE_REVIEW_TURNS = 6;
    /// What each published field can be worth. They sum to DISCLOSURE_APPEAL_MAX,
    /// so no single field saturates the pull on its own. See the definition.
    static constexpr float DISCLOSE_EXPENSES_MAX  = 0.07f;
    static constexpr float DISCLOSE_DOCTRINES_MAX = 0.05f;
    static constexpr float DISCLOSE_TREASURY_MAX  = 0.05f;
    static constexpr float DISCLOSE_DISTRICTS_MAX = 0.03f;
    /// The share of income above which spending reads as a garrison, not a home.
    static constexpr float HARD_SPEND_BAR = 0.35f;
    /// The most that publishing can ever add to a country's pull. See the definition.
    static constexpr float DISCLOSURE_APPEAL_MAX = 0.20f;

    bool m_inCountryProfile = false;
    int  m_profileCountryId = 0;
    int  m_profileScroll = 0;
    int  m_profileContentH = 0;   ///< page height, for clamping the scroll
    /// District rows a PROFILE shows before summarising. The Districts tab
    /// is where the whole list belongs.
    static constexpr size_t PROFILE_DISTRICT_ROWS = 6;
    void drawCountryProfile();
    /**
     * The flags of the profile's flag history, rendered once.
     *
     * m_countryFlags holds ONE texture per country -- the flag it flies now --
     * and nothing keeps the ones it used to fly. Rendering a FlagPattern is an
     * image composite and a texture upload, which is not a thing to do per
     * frame for a strip of six, so they are built when the profile opens and
     * dropped when it closes.
     */
    std::vector<Texture2D> m_profileFlagTex;
    int m_profileFlagCid = -1;
    void releaseProfileFlags();
    void updateCountryProfile();
    /// "4 years, 2 months", or nothing at all for a country the map began with.
    std::string countryAgeText(int cid) const;
    int  m_districtSel = 0;        ///< which district the map assigns clicks to
    /**
     * Scroll offset, in pixels, of the REGIONAL LAW list on the districts tab.
     *
     * The list used to draw straight down the panel and stop at the bottom of
     * the screen with an ellipsis, which was survivable at ten laws and is a
     * bug at eighteen: the laws below the fold were not merely unread, they
     * could not be clicked at all, and which ones those were depended on how
     * many districts the country had drawn above them. Anything the panel
     * cannot reach is not in the game.
     */
    int  m_districtLawScroll = 0;
    bool m_districtPaint = false;  ///< dragging across the map to assign
    bool m_districtOverlayDirty = true;
    int  m_districtOverlayTurn = -1;
    int  m_districtOverlayCid = -1;   ///< which country the overlay holds

    // ─── War weariness ────────────────────────────
    //
    // Extra unrest, in rebellion-chance percentage points, carried by a country
    // that was dragged into somebody else's war. This is what an alliance
    // actually COSTS: before it, honouring one was free, so a policy-gradient
    // learner correctly concluded that alliances were worth nothing and never
    // signed any. Added to every province's rebellion chance and decayed a
    // little each turn, so the price is paid over the years that follow rather
    // than all at once.
    std::unordered_map<int, float> m_countryWarWeariness;
    // Per-pair call cooldown, keyed on (defender, ally). A late-game brawl
    // declares wars constantly, and without this every one of them re-asked
    // every ally: measured at ~4 calls a turn between seven countries, which is
    // both unplayable as a popup stream and meaningless as a decision.
    std::unordered_map<long long, int> m_callToArmsCooldown;
    static constexpr int CALL_TO_ARMS_COOLDOWN_TURNS = 30;
    /** One country answered a call to arms: charge it at home. */
    void addWarWeariness(int cid, float amount);
    /** Per-turn decay. Called once from processTurn. */
    void decayWarWeariness();
    float warWearinessOf(int cid) const {
        auto it = m_countryWarWeariness.find(cid);
        return it == m_countryWarWeariness.end() ? 0.0f : it->second;
    }
    /**
     * Ask every ally of `defenderIso` to join against `attackerIso`.
     *
     * A request, not a summons: allies (including the player) can refuse, and
     * refusing breaks the alliance instead of costing unrest. Accepting joins
     * the war and adds war weariness.
     */
    void issueCallsToArms(const std::string& attackerIso, const std::string& defenderIso);

    /** A country's name for player-facing text, falling back to its ISO code. */
    std::string diploDisplayName(const std::string& iso) const;

    /**
     * Asks one ally OR GUARANTOR to join a war this country is already
     * fighting.
     *
     * issueCallsToArms() only fires for a defender, at the instant war is
     * declared on them. Nothing could ask afterwards, and nothing could ask at
     * all for a war you started -- so a pact was only ever worth anything to
     * whoever was attacked, and only on the turn they were attacked. This is
     * the deliberate version: pick a friend, pick the enemy, and let them
     * decide.
     *
     * TWO THINGS IT DID NOT COVER, both found from a trace of a small country
     * being overrun with nobody coming.
     *
     * A GUARANTEE SIGNED AFTER THE WAR STARTED WAS DEAD PAPER. Guarantees chain
     * inside declareWar and nowhere else, so a country that wins a guarantee on
     * turn three of a war it is losing gets exactly nothing from it, for ever.
     * A guarantor can now be called like an ally -- ASKED, not compelled. It is
     * deliberately the weaker form: compelling on signature would make signing
     * a guarantee for a country already at war a hidden declaration of war on
     * everyone fighting it, and the scripted AI accepts pact requests from
     * anyone with fewer than four pacts, which would have dragged half the map
     * into wars it never chose.
     *
     * AND ONLY THE PLAYER COULD ASK. This was hard-wired to m_playerCountryId,
     * so wartime diplomacy existed for exactly one country in the game. It
     * takes a caller now, which is what lets the AI use it at all.
     *
     * Returns false (and explains why) when the ask is not available.
     */
    bool requestAllyJoinWar(int callerCid, const std::string& allyIso, std::string& outWhy);
    // requestAllyJoinWar in two halves, for an AI deciding into a buffered
    // sink: build and check the call (no side effects), and -- once it is
    // actually queued -- spend the cooldown and log it.
    bool prepareCallToArms(int callerCid, const std::string& allyIso,
                           PendingDiplomaticAction& out, std::string& outWhy);
    void noteCallToArmsSent(const PendingDiplomaticAction& da);
    /** The player's own ask. */
    bool requestAllyJoinWar(const std::string& allyIso, std::string& outWhy);
    /**
     * Everyone this country could usefully call right now.
     *
     * Allies and guarantors who are not already fighting the enemy, are not the
     * enemy, and are not on cooldown. Exists so an AI reflex picks from a list
     * the RULE produced rather than re-deriving eligibility from m_relations --
     * a re-derived rule is a second copy that drifts, and this codebase has
     * paid for that lesson repeatedly.
     *
     * Empty when there is no war on, nobody to ask, or nothing to ask for.
     */
    std::vector<std::string> callableFriends(int countryId) const;
    // ── Turn history / timelapse (Game_History.cpp) ──
    // Reconstructed purely from the .odsv, so browsing never mutates the
    // running game.
    struct HistShip { double lat = 0, lon = 0; int countryId = 0; };
    struct TurnSnapshot {
        int turn = 0;
        // Indexed by province id, 0 where there is nothing. Flat rather than
        // hashed: one of these is kept per turn, and a thousand-turn save held
        // as hash maps was most of a gigabyte.
        std::vector<int32_t> owner;                 // pid -> cid
        std::vector<long long> population;          // pid -> pop
        std::vector<long long> troops;              // pid -> total troops
        std::vector<HistShip> ships;
        // Who is standing where, by flag, sorted by pid: the war-map chart
        // totals an army by the flag it serves, not the ground it stands on.
        struct UnitRec { int pid; int cid; long long men; };
        std::vector<UnitRec> units;
        // pid -> income, resource income, population income: the economy
        // chart totals them by owner, as the economy screen does.
        std::vector<std::array<float, 3>> income;
        template <class T> static T get(const std::vector<T>& v, int pid) {
            return (pid >= 0 && pid < (int)v.size()) ? v[pid] : T{};
        }
        template <class T> static T& put(std::vector<T>& v, int pid) {
            static T sink{};
            if (pid < 0 || pid >= 65536) { sink = T{}; return sink; }   // ids are uint16 in a save
            if (pid >= (int)v.size()) v.resize(pid + 1);
            return v[pid];
        }
        bool hasState = false;   // has turns/s_NNNNN.json, so revert is faithful
        // Live geometry edits this turn carried: a reshape has to be replayed
        // onto the timelapse raster, or the whole animation shows the original
        // borders. See applyHistoryMapEdits.
        std::vector<MapEditDelta> mapEdits;
    };
    /** Apply a snapshot's province-raster edits (morph / terrain sink) to the
     *  history raster, so each frame samples the geometry as of that turn. */
    void applyHistoryMapEdits(const TurnSnapshot& snap);
    enum HistoryView { HV_POLITICAL = 0, HV_POPULATION = 1, HV_TROOPS = 2 };
    // Classic is the flat map the timelapse always drew. War map is the
    // bird's-eye campaign map: fronts that push across a province instead of
    // flipping it, arrows for the advances, names on the land and a ranked
    // chart beside it (Game_WarMap.cpp).
    enum HistoryStyle { HS_CLASSIC = 0, HS_WARMAP = 1 };
    // HC_ARMY is the army pie with income per turn under it; the rest are ranked bars.
    enum HistoryChart { HC_ARMY = 0, HC_LAND = 1, HC_POP = 2, HC_NAVY = 3, HC_COUNT = 4 };
    bool buildTurnSnapshots(const std::string& savePath, std::vector<TurnSnapshot>& out);
    // Loads just the province image + countries from the save's embedded
    // .odmap, so history can be browsed/previewed/exported without a full
    // game load. Returns false if the save has no usable map data.
    bool loadHistoryMapData(const std::string& savePath);

public:
    // Render a save's timelapse straight to a GIF with no window and no UI.
    //
    // renderHistoryFrame() is pure CPU -- it reads the province Image and fills
    // an RGBA buffer, with no Draw* calls -- so the only thing standing between
    // the export and a headless run was the progress overlay. Worth having:
    // it makes the export testable, scriptable for promo renders, and usable on
    // a machine with no display.
    /**
     * Force the timelapse credit off (or on) for this run only.
     *
     * Backs `--no-watermark`. Beats config.json rather than writing to it: a
     * script generating art wants a clean frame this once, not to change what
     * the player's own exports look like from then on -- the same reasoning as
     * --resource-limit.
     */
    void setTimelapseWatermark(bool on) { m_watermarkOverride = on ? 1 : 0; }
    /** Backs `--export-timelapse ... warmap|classic [army|economy|land|population|navy|nochart]`. */
    void setTimelapseStyle(int style, int chart, bool stats) {
        m_historyStyle = style; m_historyChart = chart; m_historyStats = stats; m_historyStyleForced = true;
    }

    bool exportTimelapseHeadless(const std::string& savePath,
                                 const std::string& outPath,
                                 int outW, int outH, int subFrames,
                                 HistoryView view = HV_POLITICAL);
private:
    // Set while exportTimelapseHeadless runs. Suppresses anything that needs a
    // GL context.
    bool m_headless = false;
    void renderHistoryFrame(const TurnSnapshot& a, const TurnSnapshot& b, float t,
                            int outW, int outH, std::vector<uint8_t>& rgba,
                            HistoryView view = HV_POLITICAL);
    // The one entry point every frame goes through: the preview, the playback
    // and the GIF all pick the style here, so what plays is what exports.
    void renderTimelapseFrame(const TurnSnapshot& a, const TurnSnapshot& b, float t,
                              int outW, int outH, std::vector<uint8_t>& rgba);
    void renderWarMapFrame(const TurnSnapshot& a, const TurnSnapshot& b, float t,
                           int outW, int outH, std::vector<uint8_t>& rgba);
    /** "March 1919" for a turn, from the map's starting date, or "" if the map has none. */
    std::string historyDateFor(int turn, bool english = false) const;
    struct WarMapCache;
    // shared_ptr, not unique_ptr: the type is complete only in Game_WarMap.cpp,
    // and a shared_ptr's deleter is fixed where it is made.
    std::shared_ptr<WarMapCache> m_warMap;
    int m_historyRasterGen = 0;          // bumped when a map edit repaints the raster
    // Where the fighting was, over the whole history, as fractions of the map
    // (x0, y0, x1, y1). The war map frames this rather than the whole world,
    // the way a campaign map shows the theatre and not the globe.
    float m_warAction[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    void computeWarAction(const std::vector<TurnSnapshot>& snaps);
    // The whole game at once, for what one pair of turns cannot show: the
    // trend lines, the event banners, who is at war or allied, and where the
    // fighting was. Built when history opens or an export starts.
    struct WarStory;
    std::shared_ptr<WarStory> m_warStory;
    void prepareWarStory(const std::vector<TurnSnapshot>& snaps, const std::string& savePath);
    // OD_HISTORY_DEMO=<dir>/: opens Turn History over the loaded save, plays
    // it on the war map, saves frames and quits. Test only, like OD_REPLAY_DEMO.
    void historyDemoTick();
    void historyDemoShot();
    // A view the player framed on the preview (wheel to zoom, drag to pan),
    // used instead of the automatic one -- and by the export, so the GIF is
    // the theatre they chose. Fractions of the map: x0, y0, width, height.
    bool  m_warViewSet = false;
    float m_warView[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    float m_warLastView[4] = {0.0f, 0.0f, 1.0f, 1.0f};   // what the last frame used
    Rectangle m_historyPreviewRect{};
    bool  m_historyPanning = false;
    Vector2 m_historyPanFrom{};
    std::string m_historyStartDate;      // the map's map_date, for the chart heading
    std::string m_historyEndDate;        // the save's own date at its last turn
    int m_historyEndTurn = 0;
    /** The small credit burned into every exported timelapse frame.
     *  Config-gated (timelapseWatermark), on by default. */
    void drawTimelapseMark(std::vector<uint8_t>& rgba, int outW, int outH) const;
    // -1 unset (follow config.json), 0 forced off, 1 forced on.
    int m_watermarkOverride = -1;
    bool exportHistoryGif(const std::string& savePath, int outW, int outH,
                          int subFrames, const std::string& destPath, std::string& outMsg);
    bool revertToTurn(int turn);
    // The rewind itself, split out because it may only run against a fully
    // built world (renderer included). revertToTurn() either calls it straight
    // away or defers it to the end of the async load.
    bool applyTurnRewind(const std::string& savePath, int turn);
    void updateHistoryScreen();
    void drawHistoryScreen();
    void openHistoryScreen(const std::string& savePath);
    void refreshHistoryPreview();
    std::string defaultTimelapsePath(const std::string& savePath, int w, int h) const;

    // ─── Screenshot tour state (--screenshots) ───
    bool m_shotTour = false;
    // Token from the startup integrity seal; see odseal / Game::init.
    unsigned long long m_localeSeal = 0;
    /**
     * This install's rule tables, folded into one word by od_t4.
     *
     * Sent with a player's orders and compared by the host against its own.
     * Two installs of the same release agree; one whose doctrine or regional
     * law tables have been edited does not. See guard/odseal.h for what that
     * is worth -- it is a cost imposed on the cheap end of tampering, not a
     * proof of anything, and nothing is punished automatically on the strength
     * of it.
     */
    unsigned long long m_tableSeal = 0;
    /// The above, computed on first use. Always call this, never the member.
    unsigned long long tableSeal();
    /** One submission whose tables disagreed with the host's. */
    struct TableSealMismatch {
        int countryId = 0;
        int turn = 0;
        unsigned long long theirs = 0;
        unsigned long long ours = 0;
    };
    /// Host-side only, and never shown to the player it is about.
    std::vector<TableSealMismatch> m_tableSealMismatches;
    std::string m_shotDir;               // where the PNGs land
    std::string m_shotSave;              // save loaded for the in-game shots
    std::string m_shotBaseLang;          // the language the tour runs in
    int m_shotIndex = 0;                 // which shot in the list
    bool m_ojhFps = false;             // --ojh-fps: timing frame-rate scenes
    int m_shotFrame = 0;                 // frames spent settling on it
    bool m_shotAsked = false;            // capture requested for the current shot
    // A file the next endFrame() writes the finished frame to, just before
    // EndDrawing. A capture taken after the swap reads an undefined back buffer:
    // desktop GL kept the pixels, ANGLE's Metal backend hands back black.
    std::string m_frameCapturePath;
    int m_shotProvince = 0;              // the province the panel shots describe
    int m_shotForeignProvince = 0;       // one somebody else owns, for the diplomacy shots

    // ─── Tutorial route walk state (--tutorial-walk) ───
    bool m_walk = false;
    int  m_walkRoute = 0;                // which route in the list
    bool m_walkOpened = false;           // its script is open and being walked
    int  m_walkPage = -1;                // page being walked, -1 between routes
    int  m_walkFrames = 0;               // frames spent on it
    bool m_walkSatisfied = false;        // its condition has been driven once
    bool m_walkPointerSeen = false;      // the thing it points at was drawn
    std::string m_walkPointerName;       // ...which thing, for the report
    bool m_walkPointerTrap = false;      // ...on a page that also gates and waits
    bool m_walkJumped = false;           // a choice sent us to another script
    std::string m_walkExpect;            // ...and this is the one it named
    bool m_walkMapDirty = false;         // ownership moved; the picture is stale
    int  m_walkPages = 0;
    int  m_walkDrill = 0;                // phase of the escape-hatch drill
    struct BranchCase { int route; int page; int option; };
    std::vector<BranchCase> m_walkBranches;
    int  m_walkBranch = 0;
    int  m_walkBranchPhase = 0;
    std::string m_walkBranchKey, m_walkBranchLabel, m_walkBranchFrom, m_walkBranchExpect;
    std::string m_walkBranchNote;        // one log line per case, built as it goes
    bool m_walkBranchEnds = false;       // the opened script signs off rather than returning
    std::vector<std::string> m_walkProblems;
    /// One synthetic click, consumed by updateDialogue. The walk turns pages
    /// with this because raylib has no way to inject a real one.
    bool m_dialogAdvance = false;

    bool m_inHistory = false;
    std::string m_historySavePath;       // save being browsed
    bool m_historyFromGame = false;      // opened over a live game vs. from the browser
    // History opened over a live COMPACT world rebuilt the full image for the
    // frame renderer (ProvinceMap::ensureFullImage); dropped again once closed.
    bool m_historyImageRebuilt = false;
    int  m_historyIndex = 0;             // selected turn
    int  m_historyScroll = 0;
    int  m_historyResIndex = 1;          // index into the resolution presets
    int  m_historySubFrames = 4;         // interpolated frames per turn transition
    HistoryView m_historyView = HV_POLITICAL;
    int  m_historyStyle = HS_WARMAP;     // HistoryStyle; config timelapseStyle
    int  m_historyChart = HC_ARMY;       // HistoryChart; config timelapseChart
    bool m_historyStats = true;          // the statistics panel at all; config timelapseStats
    bool m_historyStyleForced = false;   // the CLI chose; config does not overrule it
    // Playback: a playhead in turns, 2.5 = halfway from the third turn to the
    // fourth. The preview is redrawn from it, interpolated, while it moves.
    bool  m_historyPlaying = false;
    float m_historyPlayPos = 0.0f;
    int   m_historySpeed = 1;            // 1, 2 or 4
    float m_historyPreviewPos = -1.0f;   // playhead the preview texture holds
    int   m_historyPreviewStyle = -1, m_historyPreviewChart = -1;
    double m_historyLastRender = 0.0;
    bool  m_historyScrubbing = false;
    std::string m_historyStatus;
    std::vector<TurnSnapshot> m_historySnaps;
    Texture2D m_historyPreviewTex{};
    int  m_historyPreviewTurn = -1;      // which turn the preview texture holds
    HistoryView m_historyPreviewView = HV_POLITICAL;
    bool m_historyEditingDest = false;   // destination text field focused
    std::string m_historyDestPath;       // where to write the GIF
    bool m_historyConfirmRevert = false; // two-step revert confirmation
    // Set when a revert needs the save loaded first: the async loader applies
    // the rewind on its final step, once the renderer and world exist again.
    int  m_pendingRevertTurn = -1;
    std::string m_pendingRevertSave;

    int allocateRebelCid();
    // Rebel countries are created at runtime, so unlike map countries they
    // exist nowhere on disk. Without persisting them, a reloaded save has
    // provinces pointing at a country id that no longer exists — the territory
    // renders as unowned limbo with no UNC/BLC tag. Serialized in the same
    // shape as countries.json so CountryMap::loadFromJson can merge them back.
    std::string buildRebelsJson() const;
    void restoreRebels(const std::string& savePath);
    // The same from rebels.json text; `savePath` only supplies rebellion/*.svg.
    void restoreRebelsJson(const std::string& rebels, const std::string& savePath);
    // Creates placeholder countries for any rebel cid that provinces reference
    // but m_countries doesn't have (old saves with no rebels.json). Keeps such
    // territory rendering as a coloured state instead of grey limbo.
    void synthesizeMissingRebels();
    // ISO-A3 -> cid index. Many hot paths (rebellion-chance claims scan,
    // guarantee chains, diplomacy) used to find a country by ISO with a linear
    // scan over ALL countries — and the country map grows with every rebel
    // state, so those scans got slower every rebellion. Kept fresh by
    // rebuildIsoIndex() at load and by insertions at rebel creation.
    std::unordered_map<std::string, int> m_isoToCid;
    void rebuildIsoIndex();
    int cidForIso(const std::string& iso) const;

    // Single choke point for "X declares war on Y" (war flags were previously
    // set raw at scattered sites). Sets both relation directions, applies the
    // minority-kin alignment penalty, notifies the player when involved, and —
    // the new rule — pulls every guarantor of the defender into the war
    // against the attacker (one level; guarantors' own guarantors are not
    // chained, so a world war needs explicit guarantees, not transitivity).
    // Shared by the ceasefire path and the GameState.Write capability.
    void transferProvinceOwnership(int pid, int fromCid, int toCid);
    // `statedGoal` is what the attacker announces, and WAR_GOAL_NONE -- say
    // nothing -- is both the default and a perfectly ordinary choice. It is
    // recorded and shown; it changes nothing else. No declaration is refused,
    // delayed or made more expensive for want of one.
    void declareWar(const std::string& attackerIso, const std::string& defenderIso,
                    bool chainGuarantees = true, int statedGoal = WAR_GOAL_NONE);
    /** A white peace now: the war flags in both rows, and both armies sent home. */
    void makePeace(const std::string& isoA, const std::string& isoB);
    /**
     * Apply an agreed (or broken) treaty: request_alliance, break_alliance,
     * request_guarantee, break_guarantee, request_nap, break_nap. False for any
     * other action. The single place these happen -- see the definition.
     */
    bool applyTreatyAction(const std::string& sourceIso, const std::string& targetIso,
                           const std::string& action);
    /**
     * Send a ceasefire (trade = false) or trade offer exactly as the deal screen
     * sends one: one offer per pair at a time, money clamped to what each side
     * holds, goods to what the sender holds, the player's offered money paid
     * up front (the resolution pays everyone else's). The deal screen and the
     * Gearbox Diplomacy capability both come through here.
     */
    bool submitDealOffer(int srcCid, int tgtCid, bool trade, CeasefireTerms terms);
    void applyWarKinPenalty(const std::string& attackerIso, const std::string& defenderIso);
    // A treaty binds both signatories, but scenario relations.json writes one
    // row per country and authors routinely fill in only one of them. Reads
    // that care about the treaty rather than about who recorded it go through
    // here; `flag` is one of CountryRelation's bools.
    bool hasRelation(const std::string& isoA, const std::string& isoB,
                     bool CountryRelation::*flag) const;
    // Inherent civil order subtracted from every province's rebellion chance —
    // makes stability the default and rebellion a grievance-driven exception.
    // Tuned so baseline provinces are stable but claim/war/minority hotspots
    // still revolt (see getProvinceRebellionChance).
    static constexpr float REBELLION_LOYALTY_FLOOR = 6.0f;
    // Answering a call to arms costs this many points of rebellion chance in
    // every province, on top of whatever the war itself stirs up. Set against
    // REBELLION_LOYALTY_FLOOR above: 7 points more than wipes out the baseline
    // loyalty a well-run country enjoys, so a country that keeps honouring
    // alliances it cannot afford starts shedding provinces.
    static constexpr float CALL_TO_ARMS_UNREST = 7.0f;

    /**
     * Turns a province cannot revolt again for after it has just revolted.
     *
     * WITHOUT THIS, PUTTING A REVOLT DOWN ACHIEVES NOTHING.
     *
     * A rebellion was a Bernoulli trial run fresh every turn, and nothing about
     * having just had one changed the odds of the next. So a province whose
     * unrest cleared the threshold would revolt, be reconquered, and revolt
     * again for as long as the grievance stood -- which is for ever, because
     * crushing a revolt does not move a compass, a minority or a treasury.
     *
     * Measured on a 250-turn run of the shipped 1939 scenario: 945 revolts
     * across 484 provinces, one province rising 25 separate times, 921
     * rebellion wars against 187 real ones, and rebel state ids past R1900. The
     * map does not fracture dramatically, it flickers.
     *
     * Forty turns is deliberately long. It is not "the garrison is still
     * there"; it is "this province rose, it was put down, and that is a thing
     * that happened rather than weather". A government that never addresses the
     * grievance still sees the province rise again -- just a handful of times
     * across a long game instead of every tenth turn.
     */
    static constexpr int REBELLION_COOLDOWN_TURNS = 40;

    /**
     * Ceilings on rebellion, so a world cannot dissolve faster than anyone
     * notices.
     *
     * There was no limit at all. A training run reached 24,030 living countries
     * by turn 14 and slowed to fifty seconds a turn, and nothing anywhere said
     * a word about it -- the cause was upstream (a compass sign), but the game
     * had no opinion on twenty-four thousand countries and simply tried to
     * simulate them. The rebel id band is 5,533 wide, so it had been wrapping
     * and reusing ids long before that.
     *
     * These are not balance numbers. They are the point past which something
     * has gone wrong somewhere else, chosen to sit far above any real game: a
     * 1641-province map has never come near 400 simultaneous rebel states, and
     * twelve new ones in a single turn is already a catastrophe.
     */
    static constexpr int MAX_LIVE_REBELS = 400;
    static constexpr int MAX_NEW_REBELS_PER_TURN = 12;
    /** Live rebel states, recounted once per turn; see processRebellions. */
    int m_rebelCensus = 0;
    int m_rebelCensusTurn = -1;
    int m_rebelsSpawnedThisTurn = 0;
    /** Says it once per session, not once per suppressed revolt. */
    bool m_rebelCeilingWarned = false;

    /**
     * Unrest added per turn a country spends bankrupt, before severity scaling.
     *
     * Sustained bankruptcy should reach WAR_WEARINESS_MAX in a handful of
     * turns: the point is that a country which cannot pay for itself and has
     * already sold its fleet is in real trouble, not mildly inconvenienced.
     * Scaled by how deep the shortfall is against income -- see
     * applyBankruptcyPenalties().
     */
    static constexpr float BANKRUPTCY_UNREST_PER_TURN = 2.5f;

    /**
     * Percentage points added to EVERY province's rebellion chance while the
     * country is bankrupt.
     *
     * The weariness above accumulates slowly and decays; this does not. It is a
     * flat, immediate, visible consequence of an empty treasury, and it is
     * deliberately large — twenty points against a loyalty floor and a
     * pacification budget that tops out at fifty is the difference between a
     * quiet country and one coming apart. Going broke should be the worst thing
     * that can happen to a government short of losing a war.
     *
     * It applies only while the treasury is actually empty, and the cascade in
     * applyBankruptcyPenalties() can always reach solvency — budgets, policies,
     * minority spending, ships and finally troops — so this is a state a
     * country can always get out of, not a spiral it cannot escape.
     */
    static constexpr float BANKRUPTCY_UNREST_PCT = 20.0f;
    /**
     * How many consecutive bankrupt turns before the full charge above applies.
     *
     * THE CHARGE RAMPS, because the first turn of insolvency and the twentieth
     * are not the same thing. On turn one the wages are late; by turn three they
     * are missing. Charging both identically was modelling neither.
     *
     * The case that settled it, traced on the AI side with OD_UNREST_TRACE: a
     * stable four-province Norway had every term of its rebellion chance at
     * essentially zero on every turn of a campaign -- and then one bankrupt turn
     * put all four provinces at 15.2% at once, which rolled the three
     * secessions that ended the country. That bankruptcy was a cash shock, not
     * mismanagement: an invader took the industrial provinces inside the same
     * turn resolution that bankrupted the treasury (income 33 -> 9.5 between the
     * orders and the ledger), so no government, human or otherwise, could have
     * cut spending in time. A rule that fractures a stable state for something
     * it could not have seen is punishing the dice rather than the play.
     *
     * Chronic bankruptcy is untouched: at three turns and beyond the charge is
     * exactly what it always was. What this removes is only the one-turn
     * execution.
     *
     * Three, and not more, because it has to line up with the rest of the
     * insolvency ladder rather than form a second one: turns 1-2 are a warning a
     * government can still act on, turn 3 is the full unrest charge, and turn 5
     * (RELEASE_BANKRUPT_STREAK) is when regions start going. One counter,
     * m_bankruptStreak, drives both.
     */
    static constexpr int BANKRUPT_UNREST_FULL_STREAK = 3;
    /**
     * The bankruptcy unrest this country suffers right now, ramp applied.
     *
     * ONE HOME, because the panel, the AI's own model of the rule and the
     * resolver all have to agree about it; this codebase has been bitten
     * repeatedly by a rule with two copies.
     */
    float bankruptcyUnrestFor(int countryId) const;
    /**
     * Unrest from an unfed population, at a total shortage. Scaled by how short.
     *
     * DELIBERATELY BELOW BANKRUPTCY. Going broke should stay the worst thing a
     * government can do to itself short of losing a war -- see the note above --
     * and a shortage is recoverable by building the right factories, which is a
     * decision rather than a collapse. Twelve points against a pacification
     * budget that tops out at fifty is a serious problem a competent government
     * can answer, which is what this is meant to be.
     *
     * Zero in any world where the goods economy is off, because the term is not
     * added at all. See getProvinceRebellionChance.
     */
    static constexpr float SHORTAGE_UNREST_PCT = 6.0f;

    // ── HOW MANY MEN CAN FIGHT AT ONCE ──────────────────────────────
    //
    // A province's frontage. Numbers stop being decisive past this point, and
    // that is the whole of the change: `attack > defence` compared TOTALS and
    // nothing else, so the dominant strategy was to gather one enormous stack
    // and walk it anywhere. A player put the general complaint as "combat is
    // too shallow and turn based"; this is the half of it that can be answered
    // without the sub-province manoeuvre they themselves said would mean
    // rewriting the rules.
    //
    // GROUND SETS IT, so the measure is the province's cos(latitude)-weighted
    // area -- the same one industry capacity and population growth read,
    // already computed at load, no new state. A wide province lets more of an
    // army bear; a narrow one is a pass, and a pass is where a small army has
    // always been able to hold a large one.
    //
    // FORTS NARROW IT, which is a second and sharper use for fortification than
    // the flat defence multiplier it already gives: a fort does not merely make
    // defenders tougher, it stops the attacker bringing his numbers.
    //
    // SIZED AGAINST WHAT ARMIES ACTUALLY ARE. Provinces hold 30k-90k men on
    // average over a run, so a median province's frontage of about 60,000 binds
    // on a big concentration and leaves an ordinary attack untouched. A rule
    // that bound on every assault would not be combat width, it would be a
    // global cap on army size.
    //
    // MEASURED: it binds on 20.3% of assaults over a 120-turn run -- one in
    // five, which is what "sometimes decisive, usually not" should look like.
    //
    // ITS EFFECT ON WORLD OUTCOMES IS NOT SEPARABLE. A three-seed A/B of width
    // on against width off gave survival 41.5/34.0/43.4 against 39.6/35.8/37.7
    // and largest power 20.6/18.7/25.9 against 20.1/21.3/21.4 -- mixed in sign
    // on both. So it was landed on CORRECTNESS: numbers ceasing to be decisive
    // past a frontage is right whatever the aggregate does.
    //
    // BUT IT IS A LARGE EFFECT ON PLAY, and the first measurement simply asked
    // the wrong question. Survival and concentration describe a whole world
    // grinding along; the AI seat bench asks how well a PARTICULAR country is
    // played, and there width is decisive. On the v9 gate the model of record
    // posted 229 -- the highest number this project has produced -- with the
    // defensive champion gaining 49 and the attacking model losing 21. Width is
    // what did that: it makes defending a narrow province worth doing.
    //
    // Worth keeping both readings. A change can be invisible in the aggregate
    // and enormous in the decisions, and measuring only the aggregate would
    // have retired this rule as pointless.
    static constexpr float COMBAT_WIDTH_PER_AREA = 25.0f;    ///< men per unit of area
    static constexpr float COMBAT_WIDTH_MIN      = 20000.0f; ///< even a pass fits some
    static constexpr float COMBAT_WIDTH_FORT_PCT = 8.0f;     ///< narrowing per fort level
    /** Men either side can bring to bear in one assault on this province. */
    long long combatWidth(int provinceId) const;

    // ─── STANDING BATTLES: reinforce and withdraw ──────────────────────────
    //
    // See `struct Battle` in GameStructs.h for what one is and why the
    // attackers are held there rather than in the province.
    std::vector<Battle> m_battles;

    /**
     * ── CAMPAIGNS: A DECISION THAT OWNS MORE THAN ONE TURN ──
     *
     * See docs/ai/CAMPAIGNS.md. A campaign is a commitment with a target, a
     * staging province, a budget and a deadline. It exists because the AI's
     * credit horizon is twelve turns and every action it could take resolved
     * inside one, so a plan could not be expressed and therefore could not be
     * rewarded. Held by the game rather than the AI so a save carries it and
     * so the panel can show the player what an enemy is committed to.
     *
     * Inert unless something opens one: with m_campaigns empty every code
     * path is what it was.
     */
    struct Campaign {
        int countryId = 0;
        /** WHO the campaign is against. A province was the wrong grain: 84 of
         *  89 province campaigns closed on the turn they opened, because an
         *  adjacent province the AI can beat falls to the ordinary attack in
         *  one turn (97% of assaults are walk-ins). A war aim -- finish this
         *  country -- is the thing that takes many turns and therefore the
         *  thing a plan can be about. */
        int targetCountry = 0;
        int targetProvince = -1;   ///< the current objective within that country
        int stagingProvince = -1;
        int startedTurn = 0;
        int deadlineTurns = 0;
        long long committedMen = 0;   ///< the budget at the moment it opened
        int provincesTaken = 0;       ///< measured, so the reward can see it
        int roundsFought = 0;
    };
    std::vector<Campaign> m_campaigns;
    // A simultaneous decision's own campaigns, once it has opened or closed
    // one: the shared list is read by every decision, and every read is for
    // one country's campaigns, so the decider's are answered from here and
    // everyone else's from the list. `origin` is each row's index in the
    // shared list, or -1 for one opened this decision.
    struct SimCampaignView {
        const Game* owner = nullptr;
        int cid = -1;
        std::vector<Campaign> own;
        std::vector<int> origin;
    };
    static thread_local SimCampaignView* t_campaignView;
    std::map<int, std::unique_ptr<SimCampaignView>> m_simulCampaignViews;   // by cid
    const std::vector<Campaign>* campaignsFor(int countryId, const std::vector<int>** origin = nullptr) const;
    SimCampaignView* campaignViewForWrite(int countryId);
public:
    void applySimulCampaignViews();
    // Phase A setup: fill the lazily built map caches (coastal, port anchors)
    // on this thread, and make the per-country entries a decision writes
    // through [cid], so no decision inserts into a shared map. The entries made
    // only for this are taken out again afterwards if still empty, so a save
    // cannot tell the difference.
    void prepareSimulGameState(const std::vector<int>& deciders);
    void finishSimulGameState();
    std::vector<int> m_simulAddedNationalised, m_simulAddedEthnic;
    /** Turns before a campaign may be closed for having spent its force.
     *  On the opening turn the staging garrison has just marched, so a
     *  working campaign and a dead one look identical. */
    static constexpr int CAMPAIGN_GRACE_TURNS = 4;

    /// The campaign this country is running against this province, or null.
    const Campaign* campaignAt(int countryId, int targetProvince) const;
    /// The campaign this country is running against that country, or null.
    const Campaign* campaignAgainst(int countryId, int enemyCid) const;
    /// Any campaign this country has open, or null. One at a time, for now.
    const Campaign* campaignOf(int countryId) const;
    /// Open one. Refuses a second for the same country.
    bool openCampaign(const Campaign& c);
    /// Abandon one: the only campaign decision anybody makes after opening.
    bool closeCampaign(int countryId, const char* why);
    /// Success, deadline, or the force spent: resolver rules, not a decision.
    void processCampaigns();

    /** A player or an AI asking to pull its men out of a battle. */
    std::vector<int>& m_pendingWithdraws = m_world.pendingWithdraws;   ///< province ids (moved into m_world, item 4)

    /**
     * Every man this country is paying for: garrisons AND men committed to
     * battles.
     *
     * ONE READER, because there are four callers -- fuel demand, the munitions
     * reserve, per-country upkeep and the one-pass upkeep table -- and all four
     * used to walk m_provinceArmies directly. The moment battles began holding
     * men off the map, every one of those quietly stopped charging for them:
     * an army parked in a standing battle would have eaten no fuel, drawn no
     * munitions and cost no upkeep, which is not an oversight a player would
     * fail to notice twice. A war has to be paid for while it is being fought.
     */
    long long countryTroops(int countryId) const;
    /// countryTroops for every country at once, in one walk of the armies --
    /// for a loop over countries, where calling countryTroops per country
    /// walked every army once per country. Integer sums, so identical.
    std::unordered_map<int, long long> troopsByCountry() const;
    /** Just the men in battles, for callers that already have the garrisons. */
    long long battleTroops(int countryId) const;

    /** The battle this country is fighting in this province, or nullptr. */
    Battle* battleAt(int provinceId, int attackerCid);
    const Battle* battleAt(int provinceId, int attackerCid) const;
    /** Any battle in this province, whoever is fighting it. For the panel. */
    const Battle* anyBattleAt(int provinceId) const;
    /**
     * The comparison every fight makes, in one place.
     *
     * A fresh assault and a battle round weigh exactly the same things --
     * frontage, fort, depth, supply, both sides' research -- and the only way
     * to be sure they agree is for there to be one of it. This codebase has
     * been bitten enough times by a rule with two homes.
     */
    struct AssaultPowers {
        long long width = 0;
        long long engagedAtk = 0;
        long long reserveAtk = 0;
        long long defTroops = 0;
        /**
         * The share of each side actually on the line.
         *
         * Was a men-to-width ratio; it is a FRONTAGE ratio now, because a man
         * takes as much of the line as his kind does. Identical for an all-line
         * force, whose frontage need is exactly its headcount.
         */
        double atkEngagedFrac = 1.0;
        double defShare = 1.0;
        double atkMod = 1.0;
        double atkDepth = 1.0;
        double atkSupply = 1.0;
        double atkPower = 0.0;
        double defPower = 0.0;
    };
    AssaultPowers weighAssault(int attackerCid, int pid, const ForceComposition& attackers,
                               bool fromTheSea) const;
    /**
     * What an assault weighed as `w` would cost each side, by the resolver's
     * own arithmetic: resolveAssault takes its survivors from carriedSurvivors,
     * so the forecast a player reads is the rule, not a model of it. A repulse
     * forfeits the men on the line; from land the reserve stays as a battle.
     * The defender's loss on a repulse is summed rather than settled per stack,
     * so it can be a man or two off the result.
     */
    struct AssaultForecast {
        bool contested = false;    ///< somebody is there to fight
        bool carries = false;
        bool battleOpens = false;  ///< repulsed from land with men in reserve
        long long atkLoss = 0;
        long long defLoss = 0;
    };
    static double carriedSurvivors(const AssaultPowers& w, long long attackerCount);
    static AssaultForecast forecastAssault(const AssaultPowers& w, long long attackerCount,
                                           bool fromTheSea);
    /**
     * How many more men, of the same mix, would make this assault carry: 0 if it
     * already does, -1 if no number would (the frontage is full and the depth
     * bonus is at its cap). Searched with weighAssault, so it is exact to the
     * search step, not estimated.
     */
    long long menToCarry(int attackerCid, int pid, const ForceComposition& attackers) const;
    /** Mechanised exploitation: see BuildCosts.h, ONE RULE PER KIND. */
    void exploitBreakthrough(int countryId, int fromPid, long long men);
    /// True while a paradrop's assault is being weighed: air-supplied paratroopers.
    bool m_assaultFromAir = false;
    long long m_exploitations = 0;   ///< pushes made, for the bench and the tests
    long long m_exploitChances = 0;  ///< captures with armour among the survivors
    long long m_armourSpearheads = 0; ///< AI attacks sent as armour alone
    long long m_armourHeldBack = 0;   ///< AI mixed orders split to leave armour behind
    long long m_armourGathers = 0;    ///< AI armour steps towards a staging province
    long long m_armourProgrammeLevies = 0; ///< AI levies the armour programme placed
    /// Weighings each kind's rule changed (forecasts and AI looks included).
    mutable long long m_ruleHomeGuard = 0, m_ruleBreakthrough = 0, m_ruleAirSupply = 0;

    /** Fight one round of every standing battle this country is attacking in. */
    void processBattles(int countryId);
    /** Pull a battle's men back to where they came from. */
    void withdrawFromBattle(int provinceId, int attackerCid);
    /**
     * Queue a withdrawal, or cancel one already queued.
     *
     * Deferred to the turn like every other order rather than taken
     * immediately, so a player can change their mind and so a multiplayer
     * client cannot act between turns.
     */
    void queueWithdraw(int provinceId);
    /** Withdraw THIS country's attack at the next resolution. False if it has none there. */
    bool orderWithdraw(int countryId, int provinceId);
    bool hasPendingWithdraw(int provinceId) const;

    /**
     * How many rounds a battle may run before it is called off for the
     * attacker automatically.
     *
     * A SAFETY RAIL, NOT A RULE THE PLAYER SHOULD MEET. Without it a battle
     * whose attacker never withdraws and never quite loses can stand for the
     * length of a campaign, and an AI with no withdraw reflex would do exactly
     * that -- feeding a province until it has no army. Set well beyond any
     * fight worth having: if this fires, something upstream is not deciding.
     */
    static constexpr int BATTLE_MAX_ROUNDS = 12;
    /** Counters, for the same reason [WIDTH] and [SUPPLY] have them. */
    long long m_battlesStarted = 0;
    long long m_battleRounds = 0;
    /// Item 213 / journal 522: the SAME width census as m_assaults*, for the
    /// standing-battle population. Kept strictly separate -- processBattles is a
    /// second resolver that takes the ground (126 provinces against 16 through
    /// resolveAssault, journal 521), and merging the two would invalidate every
    /// width and repulse figure this journal has quoted.
    long long m_battleBoundOr = 0, m_battleBoundBoth = 0;
    long long m_battleBothFortified = 0, m_battleBothFort5 = 0;
    long long m_battleBothAtDepthCap = 0, m_battleUnwinnable = 0;
    long long m_battleBothByFort[6] = {0};
    long long m_battlePairRounds = 0, m_battlePairBoundBoth = 0, m_battlePairUnwinnable = 0;
    bool widthPairMatches(int atkCid, int defCid) const;
    long long m_battlesWon = 0;
    long long m_battlesLost = 0;
    long long m_battlesWithdrawn = 0;
    long long m_battlesReinforced = 0;
    /** Country-turns where an ally or guarantor could have been called. */
    long long m_callableFriendTurns = 0;
    /**
     * Soldiers raised, by kind.
     *
     * The question a troop-type system lives or dies on is whether anybody
     * actually picks anything but the default. An impression is not an answer,
     * so this is counted and printed beside the other rule counters -- and the
     * first thing it will show is that the AI raises line infantry and nothing
     * else, because its recruit action has no kind on it yet. That is a
     * finding, not a failure: it says exactly where the next piece of work is.
     */
    long long m_recruitedByType[TROOP_TYPE_COUNT] = {};

    // ── DEPTH: WHAT THE MEN BEHIND THE FRONTAGE ARE WORTH ──
    //
    // Width alone made army size IRRELEVANT, which is not what it was for.
    // Measured on a real invasion (province 824, Sweden into Norway, the AI
    // session's [BATTLE] trace):
    //
    //   attackers 174,800 / 119,537 / 87,293  -> atkPower 35,631 every time
    //   defenders  93,048 /  84,909 / 66,067  -> defPower 37,769 every time
    //
    // Both sides capped at the frontage, so the comparison collapsed to the
    // modifiers alone and returned THE IDENTICAL ANSWER EVERY TURN until one
    // stack happened to fall below the frontage. 174,800 men accomplished
    // exactly what 40,000 would, and 93,048 defended exactly as well as 35,632.
    // Nobody would design that, and a player bringing an overwhelming army and
    // seeing nothing change is the least believable thing the game does.
    //
    // THE REPAIR: men beyond the frontage are the RESERVE. They cannot widen
    // the fight -- that is the whole point of a frontage -- but they can be
    // rotated into it as the men in front fall, so a deeper stack fights at
    // greater effect for longer. It is an abstraction of a multi-round fight
    // into the single comparison this resolver makes, and it is stated as one
    // rather than dressed up: see the roadmap's Phase 8 for the multi-turn
    // version that would not need it.
    //
    // Logarithmic and capped, deliberately. Doubling a stack that already fills
    // the frontage is worth something; doubling it again is worth less; and no
    // amount of men turns a narrow fortified pass into open ground, which is
    // the property width exists to protect.
    //
    // THE CAP IS THE SENSITIVE PARAMETER AND 1.5 IS NOT A GUESS. Four settings,
    // three seeds each, one binary, 60 turns, difficulty 2, scenarios
    // (survival per seed 4242 / 777 / 31337):
    //
    //   depth off        67.9  69.8  64.2
    //   0.25 per, cap 2  67.9  67.9  66.0   and rebellions 94.4 on 4242
    //   0.20 per, cap 3  60.4  67.9  62.3
    //   0.20 per, cap 2  60.4  67.9  62.3
    //   0.20 per, cap 1.5  77.4  69.8  69.8  <- and rebellions below `off` 3/3
    //
    // Caps of 2 and 3 are WORSE THAN NO DEPTH AT ALL on every seed, and they
    // behave identically to each other, which says the region between them
    // almost never binds. What they do is let a stack many times the frontage
    // multiply its power and steamroll narrow ground -- exactly the thing width
    // was built to stop. 1.5 keeps that, and is the only setting that beats the
    // baseline on both instruments.
    //
    // RAISED TO 2.0 (Nov 2026), with fort narrowing 12% -> 8% per level, after
    // a player report of large stacks failing against small garrisons. The
    // sweep above did not reproduce on ParrotZero 8.6.0: same three seeds,
    // one tree, two binaries, survival 54.6/53.4/56.9 -> 56.2/52.3/55.6,
    // largest power 20.2/20.6/19.7 -> 17.7/21.0/20.1, rebellions
    // 15.8/15.4/15.4 -> 18.8/15.5/14.8 -- mixed in sign, no cost visible.
    //
    // At 0.20 per doubling the cap is now reached at 32x the frontage, so the
    // corner where two stacks that both hugely overfill the ground tie on
    // modifiers still exists, but far outside the two-to-six-times range real
    // fights on the shipped maps run at.
    static constexpr float DEPTH_PER_DOUBLING = 0.20f;
    static constexpr float DEPTH_MAX          = 2.0f;
    /**
     * The multiplier a stack of `troops` earns on a frontage of `width`.
     *
     * One for anything at or below the frontage, so a fight neither side can
     * fill behaves exactly as it did. Applied to BOTH sides: depth helps a
     * defender for the same reason it helps an attacker.
     */
    static float depthFactor(long long troops, long long width);

    // ── SUPPLY: WHAT A STACK IS WORTH FAR FROM HOME ──
    //
    // Nothing in the resolver knew how far an attacker was from its own
    // country. A stack twenty provinces deep fought exactly as well as one
    // defending its capital, so depth of penetration cost nothing, overextension
    // was not a thing that could happen, and defence in depth had no reason to
    // exist beyond stacking forts.
    //
    // Supply is measured in HOPS over the province adjacency graph, from the
    // nearest source, walking only ground the country or its allies hold. The
    // sources are its ports and its largest industrial province -- the map data
    // has no capital field, and the biggest factory town is the closest honest
    // stand-in for where an army is supplied from.
    //
    // AND THE POINT OF IT IS THE LAST CASE. A province with no land route at
    // all to a source is CUT OFF and fights badly. That is what makes manoeuvre
    // matter at province scale without a single sub-province mechanic: severing
    // a corridor becomes a real operation with a real payoff, and holding one
    // becomes worth doing. Matt's constraint was that provinces are too big for
    // tactical manoeuvre; this is operational manoeuvre, which they are exactly
    // the right size for.
    // TWO FREE HOPS, AND THE NUMBER IS A FIRING RATE, NOT A TASTE.
    //
    // Built at four, where it fired but did not bite: only 3-4.5% of sides
    // weighed were supplied below full and 1.4-1.9% were cut off, because most
    // fighting happens within four hops of a port on maps this shape. Survival
    // moved +1.9 / 0 / -1.9 across three seeds, which is what "it never fires"
    // and "it fires and cancels out" BOTH look like -- the [SUPPLY] counters
    // exist precisely because the aggregate cannot separate those two.
    //
    // At two hops it bites 20% of the time with 2-3% cut off, which is the same
    // order as the frontage's 25% bind rate -- and the frontage is the rule this
    // project has already learned is invisible in the aggregate and decisive in
    // the seat bench. Survival stays roughly flat either way (0 / -3.7 / +1.9),
    // so the aggregate is not the instrument that should choose this; the firing
    // rate is, and the AI seat gate settles whether it is good.
    static constexpr int   SUPPLY_FREE_HOPS = 2;      ///< near home costs nothing
    static constexpr float SUPPLY_FALLOFF   = 0.08f;  ///< per hop beyond that
    static constexpr float SUPPLY_MIN       = 0.55f;  ///< however long the march
    static constexpr float SUPPLY_CUTOFF    = 0.45f;  ///< no land route at all
    /**
     * A landing supplies itself from the sea.
     *
     * AN AMPHIBIOUS ASSAULT IS NOT AN ENCIRCLEMENT, and the hop walk cannot
     * tell them apart: it looks for a land route home, a landing has none by
     * definition, and every landing on the planet would therefore fight at the
     * cut-off penalty. That is not what cutting a corridor is supposed to mean,
     * and it would have quietly repriced the amphibious doctrine -- which was
     * measured against a resolver where landings had no supply term at all.
     *
     * Below 1.0 because a beachhead is genuinely harder to sustain than a fight
     * at home, and well above SUPPLY_CUTOFF because a fleet standing offshore
     * is a supply line, where an encircled stack has none.
     */
    static constexpr float SUPPLY_BEACHHEAD = 0.85f;
    /**
     * Whether a friendly hull is close enough to supply this province by sea.
     *
     * ONE RULE, NOT TWO: the radius is `shipMaxRangePx` -- the same distance a
     * hull may put men ashore over. A fleet that could land here can supply
     * here, and there is no second constant to tune or to drift away from the
     * landing rule.
     *
     * This replaces a flat beachhead constant. The constant asserted that a
     * landing is supplied; this ASKS, so a beachhead whose fleet has been sunk
     * or has sailed away loses its supply and fights cut off, which is what
     * being stranded on a hostile shore should mean. Allied hulls count: a
     * landing supported by an ally's navy is supported.
     *
     * Answered lazily and cached with the country's land map, because only
     * contested provinces ever ask -- about 500 in a 60-turn world against
     * ~4,000 provinces and every hull afloat, which is the difference between
     * a cheap question and a scan nobody would ship.
     */
    bool seaSupplied(int countryId, int provinceId) const;
    /** Provinces already answered for, per country, per turn. */
    mutable std::unordered_map<int, std::unordered_map<int, bool>> m_seaSupplyCache;
    /**
     * Hops from `countryId`'s nearest supply source to `provinceId`, or -1 when
     * there is no route through ground it or its allies hold.
     *
     * Answers for ground the country does NOT hold as well -- an attacker is
     * supplied to the province it is attacking through its own territory, so
     * the answer there is one more than the best of its own neighbours.
     */
    int supplyHops(int countryId, int provinceId) const;
    /** What that distance does to a stack's fighting power. */
    float supplyFactor(int countryId, int provinceId) const;
    /**
     * Per-country hop maps, rebuilt lazily and thrown away when the ground
     * moves. A breadth-first walk per country per turn is cheap; one per
     * assault would not be, and there are tens of thousands of assaults in a
     * long game.
     */
    mutable std::unordered_map<int, std::unordered_map<int, int>> m_supplyCache;
    /** Forget what we knew about these countries' supply. */
    void invalidateSupply(int cidA, int cidB = 0);
    /**
     * How often the frontage actually BOUND, against how many assaults there
     * were.
     *
     * A rule that never fires is indistinguishable from no rule, and a
     * three-seed A/B of width on against width off came back mixed in sign on
     * both survival and concentration -- not separable. That is exactly the
     * result you get from a cap that is set too generously to reach, and the
     * only way to tell that apart from "it binds and does not matter" is to
     * count. See the note on COMBAT_WIDTH_PER_AREA.
     */
    long long m_assaultsTotal = 0;
    long long m_assaultsWidthBound = 0;
    /// Item 167 / journal 520. m_assaultsWidthBound above is an **OR** -- either
    /// side over the frontage -- which is ordinary. The regime journal 480
    /// derived is the **AND**: both sides pinned at `width`, so the engaged terms
    /// are equal and size buys nothing, and then a fort multiplies the defender
    /// by up to 1.50 against the attacker's capped 1.50 depth. These count that.
    long long m_assaultsWidthBoundBoth = 0;      // both sides over the frontage
    long long m_assaultsBothFortified = 0;       // ...and the defender has any fort
    long long m_assaultsBothFort5 = 0;           // ...and a level-5 fort (exact cancel)
    long long m_assaultsBothAtDepthCap = 0;      // ...and the attacker is at DEPTH_MAX
    long long m_assaultsUnwinnable = 0;          // both bound + depth capped + fort 5
    long long m_assaultsBothByFort[6] = {0};     // fort-level histogram of the AND cases
    /// Item 212 / journal 521: the same counters restricted to ONE PAIR of
    /// countries, so a single run yields both a grind and its own baseline.
    /// OD_WIDTH_PAIR=<ISO>,<ISO> (or two cids); either direction counts.
    long long m_pairAssaults = 0, m_pairBoundOr = 0, m_pairBoundBoth = 0;
    long long m_pairContested = 0, m_pairRepulsed = 0, m_pairFortified = 0;
    long long m_pairAtDepthCap = 0;
    double    m_pairSupplySum = 0.0;   long long m_pairSupplyN = 0;
    double    m_worldSupplySum = 0.0;  long long m_worldSupplyN = 0;
    long long m_assaultsContested = 0;   ///< somebody was actually defending
    long long m_assaultsRepulsed = 0;    ///< ...and threw us back
    /**
     * How often supply actually BIT, and how often it cut somebody off.
     *
     * Same reasoning as the width counters above, and the same history behind
     * it: attrition was built, shipped inert, and only found by measuring that
     * an eval was byte-identical with it on and off. A supply rule that never
     * reaches a penalty is indistinguishable from no supply rule, and the
     * aggregate cannot tell the difference -- supply moved survival by +1.9, 0
     * and -1.9 across three seeds on its first measurement, which is exactly
     * what "it never fires" looks like AND exactly what "it fires and roughly
     * cancels out" looks like. Counting is the only thing that separates them.
     */
    mutable long long m_supplyChecks = 0;      ///< sides weighed for supply
    mutable long long m_supplyPenalised = 0;   ///< ...of which supplied below full
    mutable long long m_supplyCutOff = 0;      ///< ...of which had no route home
    mutable long long m_supplySeaSupplied = 0; ///< ...saved by a hull offshore
    /**
     * Of those, how many were a DEFENDER cut off inside its own country.
     *
     * The distinction matters and was not obvious. Supply was built to make an
     * attacker weaker the deeper it pushes; but a country being carved up has
     * its remaining ground fragmented, and a defender whose province has been
     * severed from its own ports and industry is cut off TOO -- fighting at the
     * same penalty, at home, on its own soil. That is a death spiral: lose
     * ground, get cut off, fight worse, lose more ground. If most cut-offs are
     * defenders, the rule is punishing the invaded rather than the overextended,
     * which is the opposite of what it is for.
     */
    mutable long long m_supplyCutOffDefender = 0;
    mutable long long m_supplyPenalisedDefender = 0;   ///< defenders docked at all
    mutable long long m_supplyDefChecks = 0;           ///< defenders weighed

    // ── ATTRITION ON FOREIGN STACKS WAS BUILT HERE, MEASURED, AND REMOVED ──
    //
    // The plan for this phase paired combat width with a slow bleed on armies
    // standing on someone else's ground -- the "enemy troops on my territory
    // that never took the province" report, and the thing that would stop width
    // producing stalemates instead of fronts.
    //
    // IT NEVER FIRED ONCE. Built at 1.5% a turn and measured against itself at
    // 0%, a 120-turn eval produced BYTE-IDENTICAL output on every figure --
    // survival, concentration, unrest, readiness. In a deterministic simulation
    // that is proof of absence, not weak evidence: a single man lost anywhere
    // would have moved the trajectory.
    //
    // The reason is that the problem had already been solved. An assault that
    // carries leaves the attacker holding the province, so his men are on their
    // OWN soil the moment the fight ends; an assault that is repulsed is
    // destroyed, or now falls back to the province it came from. The game has
    // essentially no persistent foreign stacks any more -- the eval's own
    // trespass line reads 0 of 2 -- so there was nothing left to bleed.
    //
    // Removed rather than shipped inert. A mechanic that cannot be observed to
    // do anything is worse than no mechanic: it is a thing the next person
    // reads, believes, and reasons from. If foreign stacks ever return -- a
    // supply system, or occupation without annexation -- this is the note that
    // says what to build and what to check first.
    /** Countries whose treasury emptied this turn. Cleared when solvent. */
    std::unordered_set<int> m_bankruptCountries;
    /**
     * Consecutive turns each country has been unable to pay for itself.
     *
     * ONE BAD TURN IS NOT THE FAILURE THIS MEASURES. The bankruptcy cascade
     * clears almost any single shortfall by disbanding troops -- men are cheap
     * to shed and there are millions of them -- so "still short after the
     * cascade" fires essentially never, and a last rung gated on it would be
     * dead code. Measured: 46 bankruptcies in a 120-turn run, none of them
     * still short at the end of the cascade.
     *
     * What actually kills a country is being broke turn after turn: it cuts
     * everything, the cuts raise unrest, the unrest costs provinces, and the
     * smaller country is broker still. That is the spiral the AI's worst seat
     * dies in on every ruler, and a streak is what sees it.
     */
    std::unordered_map<int, int> m_bankruptStreak;
    /** Turns of continuous insolvency before a country will shed a region. */
    static constexpr int RELEASE_BANKRUPT_STREAK = 5;
    bool isBankrupt(int cid) const { return m_bankruptCountries.count(cid) > 0; }
    static constexpr float WAR_WEARINESS_MAX = 20.0f;
    // ~45 turns to work off a single call at full strength. Long enough that a
    // second call while the first is still hurting is a genuinely bad idea.
    static constexpr float WAR_WEARINESS_DECAY = 0.15f;
    static constexpr int REBEL_CID_MIN = 60000;
    /**
     * Build a new country out of some of `parentCid`'s provinces.
     *
     * `peaceful` is the difference between a rebellion and a RELEASE. Both
     * events create exactly the same thing -- a named, flagged country with its
     * own compass averaged over the ground it takes -- and differ only in how
     * they end: a revolt begins at war and is announced to the player as a
     * disaster, a release begins at peace under the releaser's guarantee and is
     * something the player chose.
     *
     * One function rather than two because everything hard here is shared: the
     * name that must not collide, the ISO, the flag, the ownership transfer,
     * reindexProvinceOwner, and the pixel-list surgery whose naive version cost
     * 40% of a turn. A second copy would be the ninth two-homed thing in this
     * codebase.
     */
    void createRebelCountry(int rebelCid, int parentCid,
                            const std::vector<int>& provinceIds,
                            bool peaceful = false);

    // ── RELEASING A NATION ──────────────────────────────────────────
    //
    // See src/ReleaseRules.h for the rule itself, which is pure and tested
    // without a game. These two are the adapter and the act.
    /**
     * Regions this country could let go of, best first.
     *
     * Reads the province minorities and each group's alignment with this
     * government, so a people content to be governed by you is never offered.
     * Recomputed on demand rather than cached: it changes with every ethnic
     * policy, every conquest and every drift of alignment, and a stale list
     * would offer the player ground that is no longer theirs to give.
     */
    void reportReleaseProbe();
    std::vector<ReleaseCandidate> releasableRegions(int countryId,
                                                    ReleaseRejects* why = nullptr) const;
    /**
     * Let one go. Returns the new country's id, or -1 if the region is no
     * longer releasable.
     *
     * RE-CHECKED HERE rather than trusted from the caller: the panel's list can
     * be a frame old, the multiplayer host takes this from a client that may
     * say anything, and the bankruptcy cascade calls it several steps after it
     * chose. Everything downstream assumes the provinces are still ours.
     */
    int releaseNation(int countryId, const ReleaseCandidate& region);

    /**
     * WHICH GROUND A FREED NATION ACTUALLY GETS.
     *
     * releasableRegions computes the largest run a disaffected people holds,
     * and releasing used to take all of it or nothing. What a settlement
     * actually contains is a judgement -- how much is being given up, which
     * city stays -- and it is the judgement the player was not allowed to make.
     *
     * A subset is legal when it is CONTIGUOUS and still large enough. Both are
     * checked here rather than trusted from the panel, because the same subset
     * arrives from a treaty agreed several turns earlier and from a multiplayer
     * client that may say anything.
     */
    bool releaseSubsetOk(int ownerCid, const std::vector<int>& provs,
                         std::string& whyNot) const;

    /// Choosing the ground for a release: the people, and what they are offered.
    std::string m_releasePickTag;
    std::vector<int> m_releasePickProvs;    ///< currently chosen, ascending
    std::vector<int> m_releasePickPool;     ///< what may be chosen from
    /// 0 = not picking, 1 = for our own release, 2 = a term in an offer.
    int m_releasePickMode = 0;
    void processRebellions(int countryId);

    // ── Country AI (neural-net RL, see src/ai/) ──
    // Created lazily on the first processed turn; owns its model file.
    AISystem* m_ai = nullptr;
    // The in-game AI decision visualiser (REWORK_PLAN.md "Decision timeline").
    // Attached as the AI's trace sink only while the AI-debug overlay is on, so
    // play, bench and training are byte-identical when it is off. See
    // syncAiTraceSink()/drawAiTracePanel() and src/ai/AITrace.h.
    std::unique_ptr<AITraceRing> m_aiTrace;
    bool m_aiTraceAttached = false;
    void syncAiTraceSink();   ///< attach/detach the panel sink per aiDebug state
    void drawAiTracePanel();  ///< the decision-timeline panel (aiDebug overlay)
    void drawAiNeuronPanel(); ///< live neuron-activation field, replays the ring (aiDebug overlay)
    float m_neuronAnimT = 0.0f; ///< animation clock for the neuron-field replay
    Rectangle m_aiDebugCloseBtn{0, 0, 0, 0}; ///< the overlay's on-screen close x; {0,0,0,0} when not drawn
    // Model file this process trains, relative to the data directory. A pool
    // worker points somewhere of its own; everything else uses the shared one.
    std::string m_aiModelPath = "ai/model.bin";
    // Set from OD_EVAL_MODEL: evaluate this exact file rather than the shared
    // one, so a PBT ranking round can score a worker without disturbing it.
    std::string m_evalModelOverride;
    /**
     * THE SEAT, when running the absolute benchmark. See runAIEvaluation.
     *
     * An isoA3. Non-empty means: this ONE country is played by the model (or by
     * a person, in the game's own bench mode) and every other country in the
     * world is played by the frozen scripted rung. The score is then simply how
     * much of the world the seat ends up holding -- an absolute number that does
     * not depend on who it was measured against, which is the whole point.
     */
    std::string m_benchSeatIso;
    /** Which shipped scenario the seat is played on. See m_benchSeatIso. */
    std::string m_benchSeatMap;
    /**
     * Scope the rush to the seat's NEIGHBOURS rather than the whole world.
     *
     * See AISystem::s_exploitCids for why: a world where all 52 countries
     * attack without pause kills everybody equally and ranks nobody.
     */
    int m_benchRushNeighbours = 0;   // 0 = off, -1 = all neighbours, N = N largest
    /**
     * Turn the benchmark ends on when a PERSON is playing the seat, or 0.
     *
     * The model's half of this benchmark stops because the eval loop counted
     * the turns. A person's half has to stop at the same turn or the two
     * numbers are not the same measurement, so the game says so and reports the
     * score itself rather than trusting anybody to stop on time.
     */
    int m_benchPlayUntilTurn = 0;
    int m_agentUntilTurn = 0;          // see agentBegin
    // Set by agentBegin before it loads. A world played from outside is never
    // drawn, so the load skips what only feeds the screen: the border raster,
    // the political texture and its shading field, icons and flags. Nothing a
    // turn reads is skipped: province centres, adjacency (computeCountryLabels
    // builds it, so that still runs), ownership pixels and areas.
    bool m_agentLoad = false;
    unsigned int m_agentMapSeed = 0;
    /** The score the seat finished on, once it has. Negative until then. */
    float m_benchScoreShare = -1.0f;
    int m_aiWorkerId = -1, m_aiWorkerCount = 0;
    // Self-play training mode: skips political-texture/label/delta work in
    // processTurn so turns run as fast as the simulation allows.
    bool m_aiTraining = false;
    // Rebellions that fired this turn, per country — cleared at processTurn
    // start. The AI reads it both as a feature and as a punishment signal.
    std::unordered_map<int, int> m_rebellionsThisTurnByCid;
    // pid -> turns before this province may revolt again. Set when it revolts,
    // counted down once a turn, entry erased at zero — so the map holds only
    // provinces actually cooling down, not one entry per province on the map.
    // Owner-independent on purpose: conquering a province that has just risen
    // does not hand the new owner a fresh revolt.
    std::unordered_map<int, int>& m_provinceRebellionCooldown = m_world.provinceRebellionCooldown;  // item 4
    /** Per-turn countdown for m_provinceRebellionCooldown. */
    void decayRebellionCooldowns();
    // Countries already reduced to zero provinces and disbanded, so the
    // per-turn elimination sweep does the (once-only) teardown and log line
    // exactly once instead of re-running it every turn for every dead shell —
    // a real cost on crowded maps with 100+ rebel breakaways. A country is
    // erased from this set if it ever holds land again (e.g. an amphibious
    // landing revives it), so it can be re-eliminated cleanly.
    std::unordered_set<int> m_eliminatedCids;

    // Research effect queries
    int getResearchedFortLevel(int countryId = -1) const;
    int getResearchedIndustryLevel(int countryId = -1) const;
    int getResearchedPortLevel(int countryId = -1) const;
    /** Sum of one modifier over `countryId`'s researched nodes (-1 = player). */
    float getTotalEffect(const std::string& effectField, int countryId = -1) const;
    // The research half of getTotalEffect on its own -- getTotalEffect is this
    // plus the doctrines in force. Split out so a probe can separate the two
    // without a second copy of the sum (journal 373).
    float getResearchEffect(const std::string& effectField, int countryId = -1) const;

    // ── Per-country research (AI countries; the player keeps the global tree
    // UI). Completion lands in m_countryResearched, which every effect query
    // above already consults, so finished nodes unlock features per country. ──
    std::unordered_map<int, float> m_countryResearchAllocation; // 0..1 share of income
    std::unordered_map<int, int>   m_countryResearchPoints;
    std::unordered_map<int, int>   m_countryResearchActive;     // index into m_researchNodes, -1 = none
    std::unordered_map<int, int>   m_countryResearchInvested;   // points sunk into the active node
    // Country-aware ResearchNode::isAvailable (that one reads the player-global
    // node flags; this reads m_countryResearched[cid]).
    bool isNodeAvailableFor(const ResearchNode& node, int countryId) const;
    void progressCountryResearch(int countryId);
    // ── WHO THE AI MAY NOT PLAY ──
    //
    // A dedicated server holds no country (m_playerCountryId == 0), and every
    // "not the player" test in the turn loop read that as "the AI plays
    // everybody": a seated, connected player who had submitted their orders
    // still had the AI take their whole turn on top of them -- declaring their
    // wars, sending their orders. So the seats TurnRunner says are NOT
    // AI-played are listed here for the length of one processTurn().
    std::unordered_set<int> m_mpHumanCids;
    bool humanHolds(int countryId) const {
        return countryId == m_playerCountryId || m_mpHumanCids.count(countryId) != 0;
    }
    /** Whether a country's air force is billed. A human's always is; the AI's
     *  only once the air brain flies it (OD_AI_AIR) -- until then the map's
     *  airfields and planes are free to an AI that cannot use them. */
    bool airCostsFor(int countryId) const;
    /** Cut each country's starting air force to what it can pay for. */
    void trimStartingAirForces();

    // ── Pending Actions (queued for processing on next turn) ──
    // Moved into m_world (REWORK_PLAN item 4); reference-alias.
    std::vector<PendingDiplomaticAction>& m_pendingDiplomaticActions = m_world.pendingDiplomaticActions;
    std::vector<PendingUpgrade>& m_pendingUpgrades = m_world.pendingUpgrades;

    // ── ONE DIPLOMATIC CHANNEL PER PAIR ─────────────────────────────
    //
    // A country says one thing to another country per turn. The player has
    // always been held to that -- the diplomacy panel greys out every other
    // button for a pair the moment one action is pending -- but the rule lived
    // in the panel, so it bound nobody else. The AI takes up to
    // ACTIONS_PER_MODULE_PER_TURN goes at each module, and its politics and war
    // modules queue independently, so in one turn it could propose an alliance
    // to a neighbour and declare war on it, and declare that same war three
    // times over: relations do not change until the queue resolves, so every
    // pick saw the same untouched world and made the same choice again.
    //
    // What came out the other side was a country the game could not describe.
    // Duplicate declarations mean one WAR_DECLARED popup per copy; an alliance
    // request answered in the same pass as the declaration that follows it
    // leaves a pair both allied and at war, which every reader of
    // m_relations then disagrees about.
    //
    // So the rule moves here, where the player, the AI and anything else that
    // ever queues diplomacy all have to pass through it.
    /** Is `sourceIso` already waiting on an answer from `targetIso`? */
    bool hasPendingDiplomacy(const std::string& sourceIso,
                             const std::string& targetIso) const;
    /** Has `sourceIso` already declared a war this turn that has yet to land? */
    bool hasPendingDeclaration(const std::string& sourceIso) const;
    /** How many declarations this country already has in flight this turn. */
    int countPendingDeclarations(const std::string& sourceIso) const;
    /// Countries at war with targetIso plus declarations queued against it --
    /// the AI's pile-on count. Read by the AI while deciding and by a buffered
    /// sink when it applies a guarded declaration.
    int countAttackers(const std::string& targetIso) const;
    /**
     * How many wars this country may declare in one turn.
     *
     * ONE BY DEFAULT, and doctrine is the only thing that raises it. The
     * per-turn cap and the per-PAIR cap are different rules that were doing
     * their work through the same boolean: `hasPendingDeclaration` is scoped to
     * the SOURCE, so it refused a second declaration against a different
     * country, while the rationale written beside it -- a country queueing the
     * same war three times over, and an alliance answered in the same pass as
     * the declaration that follows it -- is entirely about ONE PAIR, and is
     * already handled by hasPendingDiplomacy on the line above it. The pair
     * rule is load-bearing and stays exactly as it was; only the count is a
     * doctrine's to change.
     *
     * A LEVER, not a special case, so it reaches the AI, the multiplayer host
     * and the panel through getTotalEffect like every other doctrine effect.
     */
    int warDeclarationLimit(int countryId) const;
    /** Wars per turn without a doctrine saying otherwise. */
    static constexpr int WAR_DECLARATIONS_BASE = 1;
    /**
     * Queue one diplomatic action, or refuse it.
     *
     * Refused when the pair already has something in flight, and -- for a
     * declaration of war -- when this country has already declared one this
     * turn: a declaration is a singular act of state, and stacking several
     * also walked straight past AI_MAX_CONCURRENT_WARS, which counts wars
     * fought rather than wars announced.
     *
     * Returns false without queueing anything, so callers that spend something
     * on the attempt (a cooldown, a stat, money) can decline to spend it.
     */
    bool queueDiplomaticAction(PendingDiplomaticAction da);
    /// queueDiplomaticAction's rules without the queueing, for a decision that
    /// buffers its orders: would this action be accepted right now?
    bool diplomacyAllowed(const PendingDiplomaticAction& da) const;

    // ─── Bulk upgrading, by painting over the map ───────────────────────
    //
    // Queueing a hundred industry upgrades one province at a time is the
    // complaint this answers. The mode is a toggle in the toolbar strip above
    // the bottom bar -- the same strip the resource picker and the navy
    // filters live in -- and WHAT it paints comes from the view you are
    // already in: industry in the industry view, forts in defence, ports in
    // navy. One mechanism, three targets, and no new place to look.

    /** Which upgrade the current view paints. Null when the view has none. */
    const char* bulkPaintType() const;
    /** Human name for what the brush buys, for the button and the totals. */
    std::string bulkPaintLabel() const;

    /**
     * What one province's next upgrade would cost, and whether it may have one.
     *
     * NO SIDE EFFECTS, and that is the point: the confirm panel has to total a
     * hundred of these before a penny is spent. Affordability is deliberately
     * NOT checked here -- one province is affordable in isolation while the
     * selection as a whole is not, and it is the whole that is being decided.
     */
    /**
     * `countryId` below zero means the local player, which is what the UI
     * wants. The multiplayer host passes the SUBMITTING country instead, so
     * the same caps, research limits and prices apply to an order that arrived
     * over a socket as to one somebody clicked. See mpApplyOrders.
     */
    bool upgradeQuote(int provinceId, const char* type,
                      float& cost, int& nextLevel, int& turns,
                      int countryId = -1) const;

    /**
     * Queue one province's upgrade and pay for it.
     *
     * The SAME rules the province panel's own buttons use -- caps, research
     * limits, cost, whether something is already building -- because a bulk
     * path with its own copy of them is a bulk path that eventually disagrees
     * with the button next to it about what a thing costs.
     */
    bool queueUpgrade(int provinceId, const char* type, int countryId = -1);
    /** queueUpgrade without the push: quote, charge both currencies, and fill
     *  the order. For a caller that issues it through an order sink instead. */
    bool chargeUpgrade(int provinceId, const char* type, int countryId, PendingUpgrade& out);

    void updateBulkPaint();
    void drawBulkPaintStrip();

    // ── The toolbar row above the bottom bar ────────────────────────
    //
    // Its geometry was written out twice -- once to draw the bulk-upgrade
    // button and once to catch the click on it -- under a comment telling the
    // next person to keep the two in step by hand. Everything on the row now
    // asks these instead.
    int toolbarRowH() const { return 20 + 6 * 2; }
    /**
     * Where that row sits, clear of the bottom bar AND of the Process Turn
     * button.
     *
     * TWO BUGS LIVED IN THE OLD ONE LINE, and both only showed on a narrow
     * screen. It wrote `m_screenH - 80 - 16`, hard-coding the bottom bar at 80
     * -- which is the eighth instance of exactly what bottomBarH()'s own
     * comment was written about, and on a phone the bar is 44, so the row sat
     * 36px too high.
     *
     * And its x is anchored to the RIGHT-aligned bottom bar, so as the screen
     * narrows the row slides left until it is on top of the bottom-left stub
     * column. On a 402pt phone `toolbarRowX()` is 24 and Process Turn is at 12:
     * the army view's "Disband all" button was drawn straight through it.
     * Photographed, not deduced -- see the screenshot tour's orders-portrait.
     *
     * So: the real bar height, and when the row would land on the stub column,
     * it steps up above it instead.
     */
    int toolbarRowY() const {
        int y = (m_screenH - bottomBarH() - 16) - toolbarRowH() - 4;
        const bool overStub = bottomLeftStubVisible() &&
                              toolbarRowX() < 12 + 180 + 8;
        if (overStub) y = std::min(y, bottomLeftStubTop() - toolbarRowH() - 8);
        return y;
    }
    /** First free x on the row: after the navy filters when the view has them. */
    int toolbarRowX() const {
        const int mainBarW = std::min(880, m_screenW - 32);
        const int mainBarX = m_screenW - mainBarW - 16;
        return mainBarX + 8 + ((m_activeViewTab == 6) ? (5 * 80 + 4 * 4 + 8) : 0);
    }
    /** What the row is offering right now, in draw order. */
    enum ToolbarId {
        TB_BULK_UPGRADE = 1, TB_BULK_SPECIALIZE, TB_BULK_PANMODE,
        TB_SPEC_OPTIMAL, TB_SPEC_RESOURCE,   // TB_SPEC_RESOURCE + i, i in [0,5)
        TB_DISBAND_ALL = 20, TB_SCRAP_ALL,
    };
    struct ToolbarButton { Rectangle rect; int id = 0; std::string label; bool on = false; };
    /** The row's buttons, positions and labels. Draw and click both read this. */
    void buildToolbarRow(std::vector<ToolbarButton>& out) const;
    /** Act on a click at `mouse`. True when the row consumed it. */
    bool handleToolbarRowClick(Vector2 mouse);
    /** Where the confirm panel sits -- it floats above however many rows show. */
    Rectangle bulkConfirmPanelRect() const;
    /** Is the panel spelling out which resource each province would get? */
    bool bulkSplitShown() const;
    bool handleBulkConfirmClick(Vector2 mouse);

    // ── Disbanding the whole army from the army view ────────────────
    //
    // The province panel has had "Disband All" for one province since forever.
    // A player winding an army down at the end of a war, or cutting an army
    // they cannot pay for, was clicking it province by province across a
    // hundred provinces -- and the austerity reflex the AI gets does exactly
    // this for itself in one step.
    //
    // Reversible until the turn resolves, like every other queued order, which
    // is what makes one click acceptable for something this large: the same
    // button cancels the lot.
    /** Provinces this country holds that have troops and no disband queued. */
    int disbandableProvinces(long long& troopsOut) const;
    /** Queue a full disband in every one of them. Returns how many. */
    int disbandAllArmies();
    /** Take back every queued disband. Returns how many were cancelled. */
    int cancelAllDisbands();
    // The navy's half of the same pair, in the navy view. A fleet is wound
    // down for the same reasons an army is -- an upkeep bill that outlived the
    // war it was built for -- and one hull at a time is the same chore.
    /** Own hulls with no scrap queued. */
    int scrappableShips() const;
    int scrapAllShips();
    int cancelAllScraps();
    /** The confirm/cancel panel, shown while anything is painted. */
    void drawBulkConfirmPanel();
    /** Total cost of the current selection, and how many of it is buildable. */
    void bulkSelectionTotals(float& cost, int& count) const;
    /** Push the selection into the build queue. Everything or nothing. */
    void commitBulkSelection();
    void clearBulkSelection();
    /** Tell the renderer what to light up. Called on every change. */
    void refreshBulkOverlay();

    // ── WHAT THE BRUSH PAINTS ───────────────────────────────────────
    //
    // The view still decides the UPGRADE (industry, forts, ports); this
    // decides whether the brush is buying upgrades at all. Specialisation is
    // the industry view's second brush, because it is an industry decision and
    // because doing a hundred of them one dropdown at a time is the same
    // complaint bulk upgrading answered.
    //
    // Two brushes rather than one with a mode, because they cost different
    // money and mean different things -- but only one can be down at a time:
    // both own the left mouse button.
    enum BulkTarget { BULK_UPGRADE = 0, BULK_SPECIALIZE = 1 };
    int m_bulkTarget = BULK_UPGRADE;
    /**
     * Which resource the specialisation brush paints.
     *
     * Empty means OPTIMAL: each province gets whatever pays best there, which
     * is the setting worth having -- the alternative is reading five numbers
     * off every province before deciding. A named resource is for when the
     * player wants a coherent industrial base rather than the best local
     * return.
     */
    std::string m_bulkSpecResource;
    /** The five a province may specialise in, in the panel's order. */
    static const char* const SPEC_RESOURCES[5];

    // ── Sector taxes: a rate per resource specialisation ──
    //
    // A country sets, for each of SPEC_RESOURCES, a rate in percent: above zero
    // a TAX on the resource income of its provinces specialised in it, below
    // zero a SUBSIDY paid from the treasury. The price runs the other way: a
    // taxed sector's factories cost (1 + kSpecTaxUpkeepK * rate) to run and
    // (1 + kSpecTaxSwitchK * rate) to specialise into, so taxing is money now
    // against a dearer sector, and a subsidy the reverse. How far either way is
    // allowed is a ceiling set by doctrines (levers specTaxRoomPct and
    // specSubsidyRoomPct on kSpecTaxRoomBase, held within 0..kSpecTaxRoomMax),
    // applied when the rate is READ -- a doctrine enacted later narrows a rate
    // already set, rather than leaving it outside what that doctrine allows.
    //
    // A RATE IS A TARGET, NOT A SWITCH. What the player sets is the target;
    // what is charged is the rate in force, which advanceSpecTaxes walks
    // towards it by kSpecTaxDrift points a turn. Both live in m_specTax
    // (SpecTaxBook.h), whose rules are tested without a Game. A 20% tax is 10 turns of rising, and
    // abandoning it is 10 turns of falling -- a sector cannot be taxed for one
    // turn and relieved the next.
    //
    // Only players set these; the AI leaves every rate at 0, where every term
    // below is exactly neutral.
    static constexpr float kSpecTaxRoomBase = 30.0f;
    static constexpr float kSpecTaxRoomMax  = 60.0f;
    static constexpr float kSpecTaxStep     = SpecTaxBook::kStep;
    static constexpr float kSpecTaxUpkeepK  = 2.0f;
    static constexpr float kSpecTaxSwitchK  = 2.0f;
    static constexpr float kSpecTaxDrift    = SpecTaxBook::kDrift;   ///< points a turn the rate in force moves
    /**
     * How hard a tax bites the material, not the money.
     *
     * 0.5, so the ceiling -- a 60% tax, which needs a doctrine to reach -- costs
     * 30% of the flow, and the ordinary 20% a player sets costs 10%. Chosen to
     * be felt and not to be a cliff: a sector taxed to the limit still produces
     * most of what it did, because the point is a trade the player weighs, not
     * a punishment for touching the dial. Clamped so no combination can take a
     * sector below a fifth of its output or above double it.
     */
    static constexpr float kSpecTaxExtractK = 0.5f;
    SpecTaxBook m_specTax;   ///< target and in-force percent per country and SPEC_RESOURCES
    SpecTaxBook::Room specTaxRoomFor(int cid) const { return {specSubsidyRoom(cid), specTaxRoom(cid)}; }
    static int specResourceIndex(const std::string& resource);
    float specTaxRoom(int cid) const;       ///< highest tax allowed, percent
    float specSubsidyRoom(int cid) const;   ///< deepest subsidy allowed, percent (positive)
    /** The rate in force, as a fraction, clamped to what doctrines allow now. */
    float specTaxRate(int cid, int res) const;
    /** Set a target rate (percent), clamped and snapped to kSpecTaxStep. */
    void setSpecTaxPct(int cid, int res, float pct);
    /** The target, as set (percent, unclamped by a later doctrine). */
    float specTaxTargetPct(int cid, int res) const;
    /**
     * Set a sector rate AND put it in force at once, skipping the walk.
     * Clamped and stepped exactly as setSpecTaxPct is. For a map's starting
     * state: a scenario that opens with an oil tax has had it for years, and
     * a rate that walked in over its first turns would be a different start.
     */
    void setSpecTaxInForce(int cid, int res, float pct);
    /** Turn step: every rate in force moves kSpecTaxDrift points to its target. */
    void advanceSpecTaxes();
    /** Turns until the rate in force reaches the target as it stands now. */
    int specTaxTurnsLeft(int cid, int res) const;
    struct SpecTaxSector { int provinces = 0; int levels = 0; float income = 0.0f; };
    /** What `cid` holds specialised in resource `res`: provinces, levels, resource income. */
    SpecTaxSector specTaxSector(int cid, int res) const;
    /** Per turn, before resourceModPct: taxes collected and subsidies paid, both >= 0. */
    void specTaxMoneyRaw(int cid, float& collected, float& paid) const;
    /** Multiplier on the country's whole industry upkeep, by level share. */
    float specTaxUpkeepMul(int cid) const;
    /** Multiplier on the price of specialising a province into `resource`. */
    float specTaxSwitchMul(int cid, const std::string& resource) const;
    /**
     * Multiplier on what a province specialised in `resource` DIGS UP.
     *
     * THE HALF THAT WAS MISSING. A player asked for taxes that make a sector's
     * goods "more expensive to buy from", and until now a tax only moved the
     * producer's costs -- upkeep and the price of specialising in -- while the
     * material itself arrived in the same quantity. So a tax was money for
     * nothing in any world where money was not the binding constraint.
     *
     * A tax takes its cut out of the FLOW: tax oil and less oil reaches the
     * national pool, so the fuel made from it is scarcer, and scarcity in a
     * goods world is exactly what "dearer" means -- it lands on living
     * standards, on what an army can be given, and on what is left to sell.
     * A subsidy runs the other way and buys material with money.
     *
     * Only bites with the goods economy on, because outside it nothing reads
     * extraction: in the money economy this returns a number nobody multiplies.
     */
    float specTaxExtractMul(int cid, const std::string& resource) const;

    bool m_bulkPaint = false;
    /**
     * Pan instead of paint while the mode is on.
     *
     * The map editor's compromise, and for the same reason: a mode that owns
     * the left button owns panning too, and a player who cannot move the map
     * cannot reach the provinces they meant to paint. One toggle, same row.
     */
    bool m_bulkPanMode = false;

    /** Painted, costed, and not yet bought. */
    std::unordered_set<int> m_bulkSelection;
    /**
     * Provinces already touched during THIS press.
     *
     * A drag crosses the same province on many frames; without this a sweep
     * would toggle it on and off again as fast as the game draws.
     */
    std::unordered_set<int> m_bulkPaintStroke;
    // Pending-order queues moved into m_world (REWORK_PLAN item 4); reference-alias.
    std::vector<PendingSpecialization>& m_pendingSpecializations = m_world.pendingSpecializations;
    std::vector<PendingRecruitment>& m_pendingRecruitments = m_world.pendingRecruitments;

    std::vector<PendingMoveOrder>& m_pendingMoveOrders = m_world.pendingMoveOrders;
    std::vector<PendingDisbandOrder>& m_pendingDisbandOrders = m_world.pendingDisbandOrders;
    std::vector<PendingShipBuild>& m_pendingShipBuilds = m_world.pendingShipBuilds;
    std::vector<PendingScrapShip>& m_pendingScrapShips = m_world.pendingScrapShips;
    std::vector<PendingEmbark>& m_pendingEmbarkations = m_world.pendingEmbarkations;
    std::vector<PendingArtilleryOrder>& m_pendingArtilleryOrders = m_world.pendingArtilleryOrders;
    std::vector<PendingShipMoveOrder>& m_pendingShipMoveOrders = m_world.pendingShipMoveOrders;
    std::vector<PendingShipEngageOrder>& m_pendingShipEngageOrders = m_world.pendingShipEngageOrders;
    std::vector<PendingShipBombardOrder>& m_pendingShipBombardOrders = m_world.pendingShipBombardOrders;
    std::vector<PendingShipDisembark>& m_pendingShipDisembarks = m_world.pendingShipDisembarks;

    bool isProvinceCoastal(int pid) const;

    // ── Monuments ───────────────────────────────────────────────────────────
    //
    // One great work per province. The RULES -- the catalogue, the slot series,
    // what one gives and how the tenth is worth less than the first -- are in
    // src/Monuments.h and have no world in them. Everything below needs a map
    // and lives in src/Game_Monuments.cpp.
    //
    // THESE ACCESSORS ARE THE INTERFACE, and there are four callers with the
    // same right to an answer: the panel, a map script (province.<id>.monument
    // and friends), a mod through the Gearbox ABI, and the AI. None of them may
    // work an effect out from the catalogue itself; see Monuments.h.
    std::unordered_map<int, odmon::Holding> m_monuments;   ///< provinceId -> what stands there

    /** The kind in a province, or -1 for none. */
    int   monumentKindAt(int pid) const;
    /** Its level, or 0 for none. */
    int   monumentLevelAt(int pid) const;
    /** Whether it is switched on, and so taking a slot. */
    bool  monumentActiveAt(int pid) const;
    /** Everything `countryId` holds, by province id. */
    std::vector<odmon::Holding> monumentsOf(int countryId) const;
    /** How many of them are switched on, which is how many slots are charged. */
    int   monumentSlotsUsed(int countryId) const;
    /** What they cost per turn, all summed: each one's own running cost plus
     *  its slot's surcharge (odmon::upkeep). */
    float monumentUpkeep(int countryId) const;
    /** The next slot for a monument of average running cost. Kept for mods and
     *  scripts; the panels quote monumentSwitchOnCost, which knows the kind. */
    float monumentNextSlotCost(int countryId) const;
    /** What switching on (or building) `kind` at `level` would add per turn. */
    float monumentSwitchOnCost(int countryId, odmon::Kind kind, int level) const;

    /** Why a monument cannot go here, in a sentence a player can act on. */
    bool  canBuildMonument(int countryId, int pid, int kindIndex, std::string& whyNot) const;
    bool  buildMonument(int countryId, int pid, int kindIndex);
    bool  upgradeMonument(int countryId, int pid);
    bool  dismantleMonument(int countryId, int pid);
    bool  setMonumentActive(int countryId, int pid, bool active);
    /** The two movable kinds, to any land the country holds. At once: mods. */
    bool  moveMonument(int countryId, int fromPid, int toPid);
    /**
     * The same as an ORDER, which is what a player gives: paid now, carried out
     * when the turn is processed, and cancelled for the money back until then.
     * One per monument; another replaces it.
     */
    struct MonumentMove { int countryId = 0, from = 0, to = 0; float paid = 0; };
    std::vector<MonumentMove> m_pendingMonumentMoves;
    const MonumentMove* monumentMoveFrom(int fromPid) const;
    /** Why it cannot go there, in English, or nothing. `money` asks that too. */
    std::string monumentMoveProblem(int countryId, int fromPid, int toPid, bool money = true) const;
    bool  orderMonumentMove(int countryId, int fromPid, int toPid);
    bool  cancelMonumentMove(int countryId, int fromPid);
    void  resolveMonumentMoves(int countryId);
    void  loadMonumentsJson(const nlohmann::json& j);
    /** OD_POP_AUDIT: a move order, carried through a save and back, and out. */
    void  auditMonumentMoves();
    /** The map is picking where this one goes; 0 for none. */
    int   m_monumentMovePick = 0;
    void  updateMonumentMovePick();
    void  drawMonumentMoves(const std::function<Vector2(Vector2)>& worldToScreen);
    /**
     * A scenario's monument: PLACED, not bought. Applies where one may stand
     * (an owned province, one per province, the coast when the kind needs a
     * port) and none of what buying costs -- no treasury, no research -- because
     * a map that starts 1962 with a missile silo in place is describing the
     * world, not playing it. Replaces whatever stood there. Map scripts only.
     */
    bool  placeMonument(int pid, int kindIndex, int level, std::string& whyNot);
    /** Remove a province's monument without the dismantling bill. Map scripts only. */
    bool  clearMonument(int pid);
    /** Ordnance heavier than heavy artillery, on a fragile one. True if it went. */
    bool  destroyMonumentByOrdnance(int pid);

    /** The whole country's share of `kind`, after radius and stacking. */
    float monumentEffect(int countryId, int kindIndex) const;
    /** What province `pid` feels of `kind`, after radius and stacking. */
    float monumentEffectAt(int countryId, int pid, int kindIndex) const;

    /**
     * What every province feels, built once instead of per question.
     *
     * Rebuilt when a monument changes and at the start of a turn. See the note
     * in Game_Monuments.cpp about why it is built outward from the monuments
     * rather than answered per province.
     */
    struct MonumentEffects {
        std::array<std::unordered_map<int, float>, odmon::kKindCount> byProvince;
        std::array<float, odmon::kKindCount> national{};
    };
    std::unordered_map<int, MonumentEffects> m_monumentEffects;   ///< cid -> what it gets
    void  rebuildMonumentEffects();
    /** Once per country per turn: the effects that are a change, not a rate. */
    void  processMonumentTurn(int countryId);
    /** The Monuments screen: which of them are switched on this turn. */
    bool  m_inMonuments = false;
    void  drawMonumentsPanel();

    // ── THE ARMY PANEL AND THE MILITARY BUDGET ──
    //
    // Sidebar tab 6. What each branch strictly needs, what is being paid, and
    // the slider between them. See src/MilitaryBudget.h for every rule and
    // docs/design/military-budget-and-air-plan.md for why.
    bool  m_inArmyPanel = false;
    void  drawArmyPanel();
    /** Which slider is being dragged: -1 none, else an odmil::Branch. */
    int   m_armyBudgetDrag = -1;
    int   m_armyPanelScroll = 0;      ///< the panel body's scroll, in points
    int   m_armyPanelContentH = 0;    ///< last frame's body height, which bounds it
    /** cid -> budget. Absent is 100% on every branch, which is the old game. */
    std::unordered_map<int, odmil::Budget> m_countryMilitaryBudget;
    /** One country's funding for one branch, 0.5..1.5; 1.0 when never set. */
    float militaryFunding(int countryId, int branch) const;
    void  setMilitaryFunding(int countryId, int branch, float f);
    /** pid -> unrest left by deserters. Decays every turn; empty in a world nobody underfunds. */
    std::unordered_map<int, float> m_provinceDesertionUnrest;
    /** Men who deserted from each country last turn, for the panel. */
    std::unordered_map<int, long long> m_countryDesertersLastTurn;
    /** The overfunding bonus that applies to `effectField` for `cid`, or 0. */
    float militaryFundingEffect(const std::string& effectField, int cid) const;
    /** Once per turn, every country: desertion, hull wear, port repair. */
    void  processMilitaryBudgets();
    /** Is this ship within reach of a port's yard? Fills the yard's level and owner. */
    bool  shipInFriendlyYard(const NavyShip& s, int& portLevel, int& portOwner) const;

    // ── AIRFIELDS AND AA SITES (src/AirStructures.h) ──
    //
    // pid -> the one air structure standing there. Belongs to whoever owns the
    // province, so a conquest takes it whole. Empty in every world nobody has
    // built in, and every rule that reads it is then a no-op.
    std::unordered_map<int, odair::Structure> m_provinceAir;
    const odair::Structure* airStructureAt(int pid) const {
        auto it = m_provinceAir.find(pid);
        return it == m_provinceAir.end() || it->second.kind == odair::NONE ? nullptr : &it->second;
    }
    /** The highest airfield / AA level this country has researched, 0..3. */
    int   researchedAirLevel(int countryId, odair::Kind k) const;
    /** What AA sites (only) give `countryId` over `pid`, 0..0.95. */
    float aaShieldAt(int countryId, int pid) const;
    /** Running cost of a country's air structures, before the air budget. */
    float airUpkeepRequired(int countryId) const;
    /** `pid` and everything within `steps` of it, over the province graph. */
    std::vector<int> provincesWithin(int pid, int steps) const;

    // ── AIRCRAFT: DESIGNS, PRODUCTION, BASING (src/AirParts.h) ──
    //
    // A country's designs are lists of part ids; every number is derived by
    // odair::designStats. Aircraft exist only as Squadrons parked at an
    // airfield the country owns, and arrive there only through an Order. All
    // three are empty in every world nobody has designed in, and every rule
    // below is then a no-op -- including the upkeep sums.
    std::unordered_map<int, std::vector<odair::Design>> m_countryAirDesigns;   ///< cid -> designs
    std::unordered_map<int, std::vector<odair::Squadron>> m_provinceAircraft;  ///< airfield pid -> based
    std::vector<odair::Order> m_airOrders;
    int   m_nextAirOrderId = 1;
    const odair::Design* airDesign(int countryId, int designId) const;
    /** A design as the save and the wire carry it, and back. False for anything malformed. */
    static nlohmann::json airDesignJson(const odair::Design& d);
    static bool airDesignFromJson(const nlohmann::json& e, odair::Design& d);
    /** Has this country researched what part research id `r` names? */
    bool  airResearchHas(int countryId, const std::string& r) const { return r.empty() || hasResearched(r, countryId); }
    /** A design nobody has built and nobody is building can be changed or deleted. */
    bool  airDesignInUse(int countryId, int designId) const;
    /** Save `d` as a new design (id 0) or over an unused one. "" on success. */
    std::string saveAirDesign(int countryId, odair::Design d, int* idOut = nullptr);
    bool  deleteAirDesign(int countryId, int designId);
    /** On a client, write a saved design down for the host. */
    void  recordMpAirDesign(int countryId, const odair::Design& d);
    /** This country's design for a role: the one named "<Role> Mk 1" if it
     *  exists, else made by odair::autoDesign from its research and saved.
     *  0 when its research builds nothing for the role. Used by the maps'
     *  starting air forces and the mod ABI, so they make the same aircraft. */
    int   airDesignForRole(int countryId, odair::Role r);
    /** Aircraft based at `pid`, and on order for it. */
    int   aircraftBasedAt(int pid) const;
    int   aircraftOrderedFor(int pid) const;
    /** Why this order cannot be placed, or "". Fills the price. */
    std::string airOrderProblem(int countryId, int designId, int qty, int pid, float* costOut = nullptr) const;
    bool  queueAirOrder(int countryId, int designId, int qty, int pid);
    /** queueAirOrder's two halves, for the AI's order stream (src/sim/Order.h):
     *  PREPARE checks it, takes the money and gives it its id; ADD is only the
     *  push, which is all sim::apply may do. queueAirOrder is the two in a row. */
    bool  prepareAirOrder(int countryId, int designId, int qty, int pid, odair::Order& out);
    void  addAirOrder(const odair::Order& o);
    /** Cancel one of this country's orders; refunds what it paid. A rebase
     *  goes back to the airfield it left, if that is still an airfield of ours. */
    bool  cancelAirOrder(int countryId, int orderId);
    /** Why `qty` of a design at `fromPid` cannot fly to `toPid`, or "". */
    std::string airRebaseProblem(int countryId, int fromPid, int designId, int qty, int toPid) const;
    /** Move aircraft between two of this country's airfields: they leave now
     *  and land next turn, as an Order with fromPid set. */
    bool  rebaseAircraft(int countryId, int fromPid, int designId, int qty, int toPid);
    /** Scrap up to `qty` free aircraft of a design at `pid`. No refund; the
     *  upkeep stops at once. Returns how many were scrapped. */
    int   scrapAircraft(int countryId, int pid, int designId, int qty);
    /** Once per turn: deliver orders, and lose aircraft whose airfield was lost. */
    void  processAirProduction();
    /** cid -> running cost of its aircraft, before the air budget. */
    void  addAircraftUpkeep(std::unordered_map<int, float>& into) const;
    float aircraftUpkeepRequired(int countryId) const;

    // ── AIR MISSIONS (src/AirMissions.h, src/Game_AirMissions.cpp) ──
    std::vector<odair::Mission> m_airMissions;
    int   m_nextAirMissionId = 1;
    std::unordered_map<int, int> m_airLostThisTurn;     ///< cid -> aircraft lost on missions this turn
    std::vector<std::string> m_airMissionReports;       ///< the player's, for the notification feed
    bool  provinceLonLat(int pid, float& lon, float& lat) const;
    /** Provinces a straight flight from `from` to `to` crosses, in order. Map pixels. */
    std::vector<int> routeProvinces(Vector2 from, Vector2 to) const;
    Vector2 missionTargetPoint(const odair::Mission& m) const;
    float missionDistanceKm(const odair::Mission& m) const;
    /** Aircraft of a design at `pid` not already committed to a mission (other than `exceptMission`). */
    int   aircraftAvailable(int pid, int countryId, int designId, int exceptMission = 0) const;
    odair::PackageStats missionPackage(const odair::Mission& m) const;
    std::string missionProblem(const odair::Mission& m) const;
    // Whether aircraft at basePid reach targetPid. A neighbouring province
    // always counts, whatever the centres say.
    bool airReaches(int basePid, int targetPid, float km, float range, bool patrol) const;
    int   shipNearForStrike(const odair::Mission& m) const;
    bool  queueAirMission(odair::Mission m);
    /** queueAirMission's two halves, as for orders: normalise, check and give
     *  it its id; then push. */
    bool  prepareAirMission(odair::Mission& m);
    void  addAirMission(const odair::Mission& m);
    /** The free aircraft at `basePid` that suit mission type `t`, one flight
     *  per design: what the planner proposes, and what a mod's mission flies. */
    std::vector<odair::Flight> defaultAirPackage(int countryId, int basePid, odair::MissionType t) const;
    bool  cancelAirMission(int countryId, int missionId);
    std::vector<int> patrolCover(const odair::Mission& m) const;
    std::unordered_map<int, std::vector<int>> patrolsByProvince() const;
    /** The fraction of package `p` lost crossing `pid`. seenOnly: what the planner can see. */
    float crossingLoss(int attackerCid, int pid, const odair::PackageStats& p, bool seenOnly,
                       const std::unordered_map<int, std::vector<int>>* patrolsOver,
                       std::vector<std::pair<int, float>>* patrolHits) const;
    float routeLossEstimate(int countryId, int basePid, Vector2 target, const odair::PackageStats& p,
                            const std::unordered_map<int, std::vector<int>>& patrols) const;
    void  removeAircraft(int pid, int countryId, int designId, int n);
    void  loseFlights(odair::Mission& m, int lost);
    /** Once per turn, after production: patrols up, strikes out, losses, effects. */
    void  resolveAirMissions();
    static nlohmann::json airMissionJson(const odair::Mission& m);
    static bool airMissionFromJson(const nlohmann::json& e, odair::Mission& m);

    // Planning a mission (Air view). The package is picked from the base's
    // free aircraft; the target is clicked on the map.
    bool  m_airPlanning = false;
    odair::Mission m_airPlan;                ///< the mission being assembled
    std::string m_airPlanMsg;
    std::unordered_map<int, float> m_airHeat;   ///< pid -> expected loss, for the plan as it stands
    std::string m_airHeatKey;                   ///< what m_airHeat was computed for
    void  beginAirPlanning(int basePid);
    /** Set the plan's mission and fill its package with the free aircraft suited to it. */
    void  fillAirPlanPackage(odair::MissionType t);
    /** Map clicks while planning. True if the click was taken. */
    bool  updateAirPlanning();
    void  drawAirPlanningWindow();
    /** Mission arrows, patrol rings and the heatmap, in the Air view. */
    void  drawAirMissionOverlay(const std::function<Vector2(Vector2)>& worldToScreen);
    Rectangle airPlanningWindowRect() const;

    // The Army panel's pages and the designer's working copy.
    int   m_armyPanelTab = 0;               ///< 0 budgets, 1 aircraft designs, 2 production
    odair::Design m_airDraft;               ///< what the designer is editing
    int   m_airDraftFrom = 0;               ///< the saved design it was loaded from, or 0
    std::string m_airDesignMsg;             ///< the last save/delete verdict, shown under the buttons
    int   m_airOrderQty = 4;
    int   m_airOrderField = 0;              ///< chosen destination airfield, 0 = first eligible
    int   m_airRebaseTo = 0;                ///< the sheet's "Rebase to" airfield, 0 = first other one
    struct { int designId = 0, qty = 0, pid = 0; } m_airLastOrder;   ///< for "same again"
    /** Choose an airfield in the production page (the Air view's shortcut). */
    /** Open the Army panel on an air page (2 production, 1 designer) with this airfield chosen. */
    void  openAirProductionFor(int pid, int page = 2);
    /** The Army panel's air pages. Each draws from y and returns where it stopped. */
    bool  airPartsAvailable(std::vector<const odair::Part*> (&avail)[odair::P_KIND_COUNT]) const;
    void  ensureAirDraft(const std::vector<const odair::Part*> (&avail)[odair::P_KIND_COUNT]);
    void  suggestAirDraft(int role, odair::Design d);
    const odair::Design* airSuggestion(int role);
    odair::Design m_airSuggest[odair::R_COUNT];
    bool  m_airSuggestOk[odair::R_COUNT] = {};
    std::string m_airSuggestParts;   ///< the country and parts those were worked out from
    void  saveAirDraft(bool asNew);
    void  deleteAirDraft();
    int   drawAirDesignPage(int x0, int y, int panelW, int clipTop);
    int   drawAirProductionPage(int x0, int y, int panelW, int clipTop);
    int   monumentOwnerOf(int pid) const;
    /** Great-circle kilometres between two provinces' centres. */
    float provinceDistanceKm(int a, int b) const;
    /**
     * May a gun in `fromPid` hit `toPid`?
     *
     * Adjacency, or a switched-on missile silo standing in `fromPid` whose
     * level reaches that far over the curve of the planet. ONE answer, because
     * the preview line and the order that follows it must agree -- they were
     * two copies of the neighbour test before this existed.
     */
    bool  artilleryCanReach(int fromPid, int toPid) const;
    /**
     * Answers for isProvinceCoastal, which the province panel asks every frame.
     *
     * The answer cannot change while a map is loaded -- it is a question about
     * the land/sea image, not about anything the player does -- but working it
     * out means walking every pixel of the province and flood-filling the water
     * around it. Cheap once, wasteful sixty times a second on a large province.
     *
     * Cleared with m_provincePixels when a map loads; see Game_Loading.cpp.
     */
    mutable std::unordered_map<int, bool> m_coastalCache;
    /**
     * Where a province's harbour is, as against where its middle is.
     *
     * The navy view drew the anchor at m_provinceCenters, and a province
     * centroid is not a harbour. For a province wrapped around a bay the
     * centroid is in the bay, so roughly thirty anchors per map floated in open
     * water with no land under them -- most visibly around the Baltic -- and a
     * handful landed inside the neighbouring country instead. It is the same
     * mistake the ship generator used to make, one layer up: a centroid is a
     * convenient point, not a place anything happens.
     *
     * Same lifetime and same reasoning as m_coastalCache: a question about the
     * land/sea image, which cannot change while a map is loaded, and expensive
     * enough to be worth not asking every frame.
     */
    mutable std::unordered_map<int, Vector2> m_portAnchorCache;
    Vector2 portAnchor(int pid) const;
    void processArtilleryOrders(int countryId);
    void processShipBombardOrders(int countryId);
    void processShipDisembarks(int countryId);
    void processRecruitments(int countryId);
    void processDisbandOrders(int countryId);
    void traceDisband(const char* origin, int pid, int count, int countryId) const;
    void processEmbarkations(int countryId);
    void processScrapShips(int countryId);

    // UI state for action buttons
    int m_diplomaticActionScroll = 0;
    /**
     * The recruit slider, ONE PER KIND.
     *
     * It was a single number shared by every kind, so choosing militia and then
     * looking at mechanised showed the militia percentage against a mechanised
     * ceiling four times smaller, and moving it moved both. A province cannot
     * raise "50%" -- it raises 50% of a pool, for one kind, and the other kinds
     * are still owed their own answer.
     */
    int m_armyRecruitPct[TROOP_TYPE_COUNT] = {50, 50, 50, 50};
    /** Its own slider is the one for the kind currently selected. */
    int& recruitPct() { return m_armyRecruitPct[(int)m_recruitType]; }
    int m_armySplitPct = 50;    // slider for split percentage
    int m_specDropdownProvince = -1; // province id with open specialization dropdown
    int m_specDropdownHover = 0;
    bool m_armySliderActive = false;

    // Army move order state (right-click drag based)
    int m_armyMoveDragSource = -1;  // source province during drag (-1 = inactive)
    bool m_armyMoveDragActive = false; // drag in progress (button was pressed)
    bool m_armyMoveDragBtnDown = false; // button currently held (tracks press/release for keyboard keys)
    int m_armyMoveDragHoverPid = -1;   // province under cursor during drag
    bool m_armyMoveDragValidDest = false; // whether hover destination is valid for movement

    /**
     * Province armed by the army panel's Move button (-1 = not armed).
     *
     * The same order, reached by clicking instead of dragging. Dragging with a
     * key nobody was told about was the ONLY way to move an army: the panel
     * offered Recruit, Disband and Cancel Orders, so the one action the tab
     * exists for was the one with no button. A player who never found the
     * keybind concluded armies could not be moved at all.
     *
     * Armed, not modal: it survives exactly one click. That click is either the
     * destination or, anywhere else, thinking better of it. Escape, a second
     * press of the button and leaving the tab all back out too. Clicking the
     * source province only backs out -- unlike ending a DRAG there, it does not
     * wipe that province's orders; the panel has a button that says so.
     */
    int m_armyMovePickFrom = -1;

    // ─── WHO IS ACTUALLY STANDING HERE ─────────────────────────────────────
    //
    // The army view showed a single number and three buttons. It could not say
    // what the garrison was made of, whose allied stacks were sharing the
    // ground, or -- once soldiers have kinds -- which of yours an order would
    // move. A list is not a nicety here; it is the only way the rest of the
    // feature is usable.
    float m_armyListScroll = 0.0f;      ///< pixels, clamped to the content
    /**
     * Which kind the next order applies to, or -1 for the whole garrison.
     *
     * "Command them both by type and by province as a whole" is exactly this
     * one filter: -1 is the province, a type is the type. It rides on the move
     * order rather than being read at execution time, so an order given for the
     * militia still moves militia if the player changes the selection before
     * pressing the turn button.
     */
    int m_armyTypeFilter = -1;
    /**
     * Which kind the recruit button raises.
     *
     * Separate from m_armyTypeFilter, which aims MOVE orders at troops that
     * already exist. Recruiting and commanding are different questions and
     * sharing one selection would mean picking the militia row to move them
     * also silently changed what the next levy was made of.
     */
    TroopType m_recruitType = TROOP_LINE;
    /** Rows the army list drew last frame, for hit-testing clicks. */
    struct ArmyRowHit { Rectangle rect; int type; };
    std::vector<ArmyRowHit> m_armyRowHits;

    /** Whether two provinces share a border, per the adjacency graph. */
    bool provincesAdjacent(int a, int b) const;

    /** Whether `to` is somewhere `from`'s army may legally be sent. */
    bool canArmyMoveTo(int fromPid, int toPid) const;

    /**
     * Add the move order, or remove it if that exact one already exists.
     *
     * Splits what is left rather than what there is: several orders may leave
     * one province, and their percentages are of the same army.
     */
    void queueArmyMove(int fromPid, int toPid);

    /** Take back every move order leaving this province. */
    void cancelArmyMovesFrom(int fromPid);
    // ─── WHAT HAPPENED, AFTER YOU COMMITTED TO IT ──────────────────────────
    //
    // The map will now tell a player what a fight WOULD be (see the forecast
    // drawn on an attack drag). The other half was missing: once the turn
    // resolved, an army had simply moved or simply not, and nothing said
    // whether it was repulsed, how close it was, or how much of it came back.
    // A forecast you cannot check against an outcome teaches nobody anything.
    //
    // The SAME numbers as the forecast, so the two can be compared directly --
    // that is the whole point of keeping them rather than a prose summary.
    //
    // NOT SAVED, and that is deliberate: it is a view of the turn just
    // resolved, it is rebuilt every turn, and keeping it out of the save means
    // no format change, nothing for an older build to choke on and nothing for
    // the multiplayer host to validate.
    //
    // ONLY FIGHTS THE PLAYER WAS IN. A record of two neighbours fighting each
    // other is information the player has no way to observe, and putting it on
    // the map would be a fog-of-war hole dressed as a feature.
    struct BattleRecord {
        int  turn = 0;
        int  provinceId = 0;
        int  attackerCid = 0;
        int  defenderCid = 0;
        long long sent = 0;        ///< men who marched
        long long engaged = 0;     ///< how many of them the ground allowed on
        long long defenders = 0;
        long long width = 0;
        long long survivors = 0;
        double atkPower = 0.0;
        double defPower = 0.0;
        bool captured = false;
        bool walkIn = false;       ///< nobody was home
    };
    std::vector<BattleRecord> m_lastTurnBattles;

    // ─── Battle replays (Game_BattleReplay.cpp) ───
    //
    // Every real fight of the turn, anywhere, as the resolver weighed it --
    // so the close ones can be shown as a short cutscene the player may
    // choose to watch. A VIEW, like m_lastTurnBattles: rebuilt every turn,
    // never saved, read by nothing that decides anything, and not recorded at
    // all where nobody is watching (replayWanted()).
    struct NotableBattle {
        /// How the attack arrived. A landing comes ashore from a hull at sea, a
        /// paradrop from an airfield; an air raid has no ground fight at all.
        enum Kind : unsigned char { LAND = 0, LANDING, PARADROP, AIR };
        Kind kind = LAND;
        Vector2 origin{0, 0};      ///< map pixel the attack came from (hull, airfield)
        bool hasOrigin = false;
        /// Every province the attack came from this turn: the assault's own and
        /// any whose columns joined it as reinforcements. Filled when picked.
        std::vector<int> fromProvinces;
        std::string shipType;      ///< the landing's hull, or the struck ship
        // An air raid's numbers (kind == AIR).
        int airMission = 0;        ///< odair::MissionType
        int planesOut = 0, planesLost = 0, interceptorsLost = 0;
        bool intercepted = false;  ///< a patrol came up, not only the guns
        int airResult = 0;         ///< 1 bombs on target, 2 ship damaged, 3 ship sunk
        long long troopsKilled = 0;
        float tonnes = 0.0f;
        Vector2 target{0, 0};      ///< map pixel the raid was aimed at
        int turn = 0;
        int provinceId = 0;
        int fromProvince = -1;     ///< where the attack came from; -1 from the sea
        int attackerCid = 0;
        int defenderCid = 0;
        int round = 0;             ///< 0 = the assault itself, N = round N of a standing battle
        int fort = 0;
        long long atkMen[TROOP_TYPE_COUNT] = {};
        long long defMen[TROOP_TYPE_COUNT] = {};
        long long atkLosses = 0;
        long long defLosses = 0;
        double atkPower = 0.0;
        double defPower = 0.0;
        bool captured = false;
        /// Taken when the fight is recorded, not when it is shown: a country
        /// wiped out by the very battle being replayed is gone by then.
        std::string attackerName, defenderName, place;
        Color attackerColor{200, 80, 80, 255}, defenderColor{80, 120, 200, 255};
        /// |atk - def| / max(atk, def): 0 is a dead heat.
        double margin() const;
        long long atkTotal() const;
        long long defTotal() const;
    };
    std::vector<NotableBattle> m_turnFights;     ///< this turn's, all of them
    /// (province << 16 | attacker) -> every province a column marched from
    /// into that fight this turn. Only written while a replay could be wanted.
    std::unordered_map<long long, std::vector<int>> m_turnFeeds;
    std::vector<NotableBattle> m_replayBattles;  ///< the ones picked to show
    struct ReplayState {
        bool active = false;
        int index = 0;
        float t = 0.0f;            ///< seconds into the current battle
        float bars = 0.0f;         ///< letterbox, 0..1
        bool closing = false;
        Vector2 camTarget{0, 0};
        float camZoom = 1.0f;
    } m_replay;
    float m_replayOfferT = 0.0f;   ///< > 0 while the "watch?" banner is up
    /// Set around a resolveAssault call that is not a march across a border, so
    /// the record knows it was a landing or a paradrop and where it came from.
    struct ReplayAssaultContext {
        bool on = false;
        NotableBattle::Kind kind = NotableBattle::LAND;
        Vector2 origin{0, 0};
        std::string shipType;
    } m_replayAssaultCtx;
    bool replayWanted() const;
    void recordFight(const NotableBattle& b);
    void pickReplayBattles();
    void startBattleReplay();
    /**
     * "Battles this turn": every fight the player took part in, one line each,
     * clickable to the province, with Watch where a replay was picked. Built
     * from m_lastTurnBattles and the standing battles, so it shows what the
     * resolver recorded and adds no state but a dismissal.
     */
    struct BattleSummaryRow {
        int provinceId = 0;
        std::string text;
        Color color{200, 200, 210, 255};
        bool replay = false;
    };
    std::vector<BattleSummaryRow> battleSummaryRows() const;
    Rectangle battleSummaryBox(int rows) const;
    bool updateBattleSummary();
    void drawBattleSummary();
    /// A troop kind beside line infantry, bottom edge at `bottomY`: what it
    /// does per metre of front and what it costs. Drawn while its recruit tab is hovered.
    void drawTroopCard(TroopType t, int x, int bottomY, int w) const;
    int m_battleSummaryClosedTurn = -1;   ///< the turn whose summary the player closed
    void endBattleReplay();
    void replayFlyTo(int index);
    /// The province's shape and how far each pixel is from where the attack
    /// came in, for the battle being shown (Game_BattleReplay.cpp).
    void buildReplayField(int index);
    void freeReplayField();
    bool updateBattleReplay();     ///< true = it has the input this frame
    void drawBattleReplayUI();
    /** The record for a province, or nullptr. */
    const BattleRecord* battleAt(int pid) const {
        for (const auto& b : m_lastTurnBattles)
            if (b.provinceId == pid) return &b;
        return nullptr;
    }

    /** The share a NEW move order from this province would take. */
    int plannedMovePct(int fromPid, int type) const;
    /** The men such an order would send -- `type` < 0 is the whole garrison. */
    ForceComposition garrisonForce(int pid, int cid, int type, int pct) const;
    int m_armyMovePctSliderFrom = 0;  // from province of order whose slider is being dragged
    int m_armyMovePctSliderTo = 0;      // to province of order whose slider is being dragged

    // ─── Artillery UI state ───
    int m_artillerySourceProvince = -1;  // source province with open artillery UI (-1 = none)
    int m_artilleryTargetPid = -1;       // target province for pending artillery order
    std::string m_artillerySelectedType; // currently selected ammo type
    int m_artilleryDragSource = -1;      // source province during artillery drag (-1 = inactive)
    bool m_artilleryDragActive = false;  // drag in progress
    int m_artilleryWheelProvince = -1;   // province the wheel is open for (-1 = closed)
    int m_artilleryWheelHover = -1;      // hovered sector index (-1 = none)

    // ─── Navy ship action mode ───
    int m_shipActionMode = 0;  // 0=none, 1=move, 2=engage, 3=bombard
    // This frame's move aim is water a few pixels from land, read as land.
    bool m_shipActionLandSnap = false;
    int landProvinceNear(int px, int py, float screenRadius) const;
    int m_shipActionShipIdx = -1; // which ship is being ordered
    int m_shipActionHoverShipIdx = -1; // ship under cursor during engage targeting
    int m_shipActionHoverProvince = -1; // province under cursor during bombard/disembark targeting
    bool m_shipActionValidDest = false; // whether hover target is valid
    // Why a landing under the cursor is refused, for the message a refused
    // click shows: "" when it is not refused, or not a landing at all.
    const char* m_shipLandingRefusal = "";
    std::string m_shipBombardAmmo;      // selected artillery type for carrier bombardment
    bool m_shipBombardDropdownOpen = false;
    int m_shipWheelShipIdx = -1;        // ship the wheel is open for (-1 = closed)
    int m_shipWheelHover = -1;          // hovered sector index (-1 = none)
    std::string m_keybindFilter;         // search filter for keybinds tab
    bool m_keybindFilterActive = false;  // whether search box has focus
    std::unordered_set<int> m_collapsedSections; // indices of collapsed category headers
    int m_artilleryDragHoverPid = -1;    // province under cursor during drag
    bool m_artilleryDragValidDest = false;

    // Navy filter: 0=All, 1=Own, 2=Allies, 3=Enemies, 4=Neutral
    int m_navyFilter = 0;

    // ─── Province panel cached aggregates (recomputed when selected country changes) ──
    int m_lastPanelCountryId = -1;
    int m_lastPanelFogTurn = -1;
    int m_cachedProvCount = 0;
    float m_cachedCountryIncome = 0;
    int m_cachedIndustryCount = 0;
    long long m_cachedCountryPop = 0;
    Vector2 m_cachedAvgCompass{0,0};
    int m_cachedAvgCompassCount = 0;

    // Cached computeCountryIncome (recomputed when player country changes)
    mutable int m_lastIncomeCountryId = -1;
    mutable CountryIncomeSnapshot m_cachedIncome;
    std::set<int> m_simulIncomeDrops;   // see dropIncomeSnapshot
public:
    /**
     * DROP THE INCOME SNAPSHOT, because something just changed what it
     * measures. The cache above was written for the HUD, where one country's
     * finances are drawn per frame and the only thing that invalidates them is
     * the player switching country -- which is why the sole invalidation in the
     * game was in map loading. The AI then began asking the same question per
     * country per ACTION, and a module now gets several actions in one turn, so
     * every affordability check after the first was answered against the world
     * as it stood before any of them: a country could sign for eight recurring
     * bills while being told eight times that it could afford the first.
     * See AISystem::runModule.
     */
    void invalidateIncomeCache() const;
    // Drop cid's turn snapshot in m_countryIncomeCache (its finances changed).
    // Inside a simultaneous decision the drop is the deciding thread's own,
    // and reaches the shared map when the decisions end (applySimulIncomeDrops).
    void dropIncomeSnapshot(int cid);
    // Phase A: a decision starts with no income of its own cached; afterwards
    // the drops its decisions made reach the shared map, in id order.
    void beginSimulIncome() const;
    void applySimulIncomeDrops();
private:

    // ─── Ceasefire / Peace negotiation state ───
    bool m_inCeasefireScreen = false;
    /**
     * The negotiation screen is showing a TRADE, not a ceasefire.
     *
     * The two are the same screen because they are the same act: provinces,
     * money and claims moving both ways, agreed by both sides. A ceasefire is
     * that plus an end to a war, which is the only thing this flag changes --
     * the wording, the action queued, and whether applyCeasefireTerms() runs
     * its war-ending tail. Reusing CeasefireTerms and the same pending map
     * keeps one code path for the part that actually moves territory.
     */
    bool m_tradeMode = false;
    /** Set by the state loader when it restyles a country; consumed once the
     *  map archive is available and flags can actually be drawn. */
    bool m_identityFlagsDirty = false;
    std::string m_ceasefireTargetIso;   // ISO of country we're negotiating with
    // Which money slider the mouse grabbed, or -1. A slider that only tracks
    // while the cursor is inside its bar cannot be dragged to zero: the value
    // stops updating the moment the cursor crosses the left edge, which is the
    // exact gesture for emptying it. See drawMoneySlider().
    int m_ceasefireMoneyDrag = -1;      // 0 = we offer, 1 = we demand

    int m_ceasefireOurMoney = 0;        // money we offer
    int m_ceasefireTheirMoney = 0;      // money we demand
    std::vector<int> m_ceasefireOurProvs;   // province IDs we cede
    std::vector<int> m_ceasefireTheirProvs; // province IDs they cede
    /**
     * A nation freed as part of the deal, chosen province by province.
     *
     * The TAG is fixed by the first province picked -- it names which
     * releasable region is being carved -- and cleared when the last one is
     * taken back. That is what stops a settlement made of two different
     * peoples' land being sent as one country.
     */
    std::string m_ceasefireOurReleaseTag;
    std::vector<int> m_ceasefireOurReleaseProvs;
    std::string m_ceasefireTheirReleaseTag;
    std::vector<int> m_ceasefireTheirReleaseProvs;
    /** Who each side's ceded provinces go to, as an ISO; empty = the other
     *  party. See CeasefireTerms::ourProvsTo. */
    std::string m_ceasefireOurProvsTo;
    std::string m_ceasefireTheirProvsTo;
    bool        m_ceasefirePopExchange = false;   // the deal includes a population exchange
    float       m_dealGoods[2][4] = {};           // goods given [0] and asked for [1], in a goods world
    int   m_dealRecipientPick = 0;      ///< 1 or 2 while choosing the recipient for our / their provinces
    float m_dealRecipientScroll = 0.0f;
    std::string m_dealRecipientQuery;   ///< typed into the chooser's search box
    /** The recipient chooser, over whichever deal screen is open. True while it is up. */
    bool  drawDealRecipientPicker();
    std::vector<int> m_ceasefireOurDropClaims;  // claims we drop (province IDs)
    std::vector<int> m_ceasefireTheirDropClaims; // claims they drop (province IDs)
    // Inline map state for ceasefire screen
    int m_ceasefireMapSrcX = 0, m_ceasefireMapSrcY = 0;
    float m_ceasefireMapZoom = 1.0f;
    bool m_ceasefireMapDragging = false;
    int m_ceasefireMapDragPrevX = 0, m_ceasefireMapDragPrevY = 0;
    int m_ceasefireSelectMode = 0; // 0=idle, 1=cede ours, 2=drop our claim, 3=demand theirs, 4=demand they drop a claim, 5=free a nation from ours, 6=demand they free one

    // Cached overlay buffer for ceasefire screen (rebuilt only when dirty)
    std::vector<Color> m_ceasefireOverlayBuf;
    bool m_ceasefireOverlayDirty = true;
    Texture2D m_ceasefireOverlayTex{};

    // Pending ceasefire offers sent by the player with terms.
    // Keyed by "sourceIso|targetIso". When the recipient accepts (next turn),
    // the offer is held one extra turn so effects apply on the turn after,
    // matching the request → review → apply flow described in the design.
    std::unordered_map<std::string, CeasefireTerms> m_pendingCeasefireTerms;
    // Pending ceasefire offers received and accepted by the player that are
    // now waiting to be applied on the next turn (turnsRemaining=1 → 0 then
    // applied). We store a parallel copy of the terms because the popup is
    // dismissed once the player clicks Approve.
    std::unordered_map<std::string, CeasefireTerms> m_acceptedCeasefireTerms;
    // Pulls each side's armies out of the other's territory when a war ends.
    // Returns the number of provinces cleared. See Game_TurnLogic.cpp.
    int  withdrawArmiesAfterPeace(int cidA, int cidB);
    // Backstop sweep, run once at the end of every turn: send home any stack
    // standing in a country that is not its own and not an ally's, whatever
    // transition left it there. An assault is settled the turn it is made (see
    // resolveAssault), so ground held without owning it is always a leftover.
    void expelStrandedArmies();
    /**
     * Move the provinces, claims and money a set of terms describes.
     *
     * endsWar tells it whether this is a peace. A ceasefire passes true and
     * gets the withdrawal at the end -- nobody's troops may still be standing
     * on the other's soil once the war is over. A trade passes false: no war
     * ended, so the armies stay exactly where they are, and sending them home
     * would be a free retreat bought with a province.
     */
    void applyCeasefireTerms(const std::string& sourceIso, const std::string& targetIso, const CeasefireTerms& terms, bool alreadyDeducted = false, bool endsWar = true);

    void drawCeasefireScreen();
    // A thumbnail of the political map cropped to the land an offer touches,
    // with every province in the terms shaded by who ends up holding it. Used by
    // the incoming-offer popup, which otherwise showed only province numbers.
    // `cacheKey` identifies the offer (the popup's id): the shading is rastered
    // once per offer and reused for every frame the panel stays open.
    void drawCeasefireTermsMap(const CeasefireTerms& terms, unsigned long long cacheKey,
                               int x, int y, int w, int h);
    // Wheel-zoom and drag-pan for the map above. Handled from updatePopup(), so
    // it reads the same view rect the last frame drew.
    void updateCeasefireTermsMap(Rectangle slot);
    // The part of the province texture the terms map is currently showing, in
    // texture pixels, for a given on-screen slot. Fills the slot exactly (the
    // auto-fit crop is widened to the slot's aspect), so zoom and pan have no
    // letterbox to fight with.
    Rectangle ceasefireTermsMapView(Rectangle slot) const;
    // Shading for the map above, plus the crop it was built for. Sized to the
    // crop rather than the whole world -- a full-map buffer is tens of millions
    // of pixels, and this one is on screen at thumbnail size.
    std::vector<Color> m_popupTermsMapBuf;
    Texture2D m_popupTermsMapTex{};
    unsigned long long m_popupTermsMapKey = 0;   // popup id the cache belongs to
    bool m_popupTermsMapEmpty = false;           // key resolved to nothing drawable
    int m_popupTermsMapSrcX = 0, m_popupTermsMapSrcY = 0;
    int m_popupTermsMapSrcW = 0, m_popupTermsMapSrcH = 0;
    // View on top of that crop. The centre is absolute (texture pixels) rather
    // than an offset, because clamping the view to the map's edges has to be
    // able to stop the centre moving without leaving a stale offset behind.
    float m_popupTermsMapZoom = 1.0f;
    float m_popupTermsMapCx = 0.0f, m_popupTermsMapCy = 0.0f;
    bool m_popupTermsMapDragging = false;
    Vector2 m_popupTermsMapDragPrev{0, 0};
    void updateCeasefireScreen();

    // ─── WHAT PART OF THE TURN WE ARE IN ────────────────────────────────────
    //
    // ONE VARIABLE DECIDES FOR EVERYBODY, which is the whole point of the
    // refactor that added the second value. Thirteen places already asked
    // `m_turnState == TURN_NORMAL` before deciding whether a control was live;
    // the enum simply had nothing else to be, so it decided nothing. Giving it
    // a second state turns every one of those into a phase check for free --
    // no button had to learn about the new phase, they had all already been
    // written to ask.
    //
    // This is the shape Greater Diplomacy 4 uses, read from its project: a
    // single `Screen Type` that every sprite compares against, so a phase is
    // entered by setting one string rather than by hiding controls one at a
    // time. The failure mode of the alternative is visible in this very file's
    // history -- a cap written in the diplomacy panel bound the player and not
    // the AI, and a limit written in the renderer bound the mouse and not the
    // game.
    enum TurnState {
        TURN_NORMAL,          ///< playing: orders may be given
        /**
         * The turn has resolved and the map is showing what everybody did.
         *
         * A BEAT IN THE LOOP, not a lens: it is entered automatically when a
         * turn finishes and left by a deliberate press, the way GD4's
         * "Watching AI Moves" is. Nothing takes orders while it is up -- which
         * costs no code, because the thirteen callers above already refuse
         * anything that is not TURN_NORMAL.
         */
        TURN_VIEWING_ORDERS,
    } m_turnState = TURN_NORMAL;
    /** Whether the phase is skipped, remembered between sessions. */
    bool skipViewingOrders() const { return m_config.skipViewingOrders; }

    /**
     * The political map owes the screen a repaint, and has not been given one.
     *
     * THE LAND MUST NOT MOVE WHILE THE ORDERS ARE BEING READ. The phase shows
     * what everyone did to bring the new turn about, so a border that has
     * already snapped to its new owner is showing the answer beside the
     * question. Nothing needs to be snapshotted to prevent that: the map on
     * screen is a texture, and it only changes when something re-uploads it.
     * So the turn stops asking for the upload and leaves a note instead, and
     * the note is honoured on the first frame after the phase ends.
     *
     * It also collapses a real duplication. Both the end of processTurn and
     * every applyCeasefireTerms used to regenerate the whole 8192x4096 buffer
     * outright, so a turn with four ceasefires paid for five full-raster
     * passes to show one final picture. Now it pays for one.
     */
    bool m_politicalRepaintPending = false;
    /** Same note, for the country labels: they are placed from the borders. */
    bool m_labelRepaintPending = false;
    /** Honour both, unless the orders are still being read. */
    void flushMapRepaint();
    /** Draw the phase's banner and its one button; true if it consumed a click. */
    void drawViewingOrdersPhase();
    // Turned off by a map script with `set rules.rebellions false`. A
    // generated world can be built around a premise that revolts contradict,
    // and the tutorial already suppresses them the same way -- this gives a
    // mapmaker the switch the tutorial has.
    // The last world frame, kept while a popup is up.
    //
    // The popup branch in run() cannot call drawInner(): that function draws
    // AND takes clicks, so the world behind would answer presses meant for the
    // popup. It therefore cleared to black and drew only the popup -- and the
    // popup is a small dialog, not a full-screen overlay, so what the player
    // actually got was a black screen with a box on it. That reads as a
    // crash, and was reported as the game freezing on Process Turn.
    //
    // So the frame BEFORE the popup is captured once and blitted behind it:
    // the world is visible, and it is a picture, so it cannot take a click.
    Texture2D m_popupBackdrop{};

    bool m_scriptRebellionsOff = false;

    // ─── Campaign state a map script drives (OD/MapEngine/6) ───
    //
    // docs/design/campaigns-plan.md. All of it is saved in state.json under
    // "campaign", beside the script engine's own state, so a campaign resumes.
    struct ScriptObjective {
        std::string key, text;
        int state = 0;              ///< 0 open, 1 done, 2 failed
    };
    struct ScriptMeter {
        std::string key, label;
        double value = 0.0, max = 100.0;
    };
    std::vector<ScriptObjective> m_scriptObjectives;   ///< in the order added
    std::vector<ScriptMeter> m_scriptMeters;
    /// (lower cid, higher cid) -> the first turn on which war may be declared again.
    std::map<std::pair<int, int>, int> m_scriptTruces;
    /// True while a script itself is declaring a war: a script outranks its own
    /// truce, the AI and the player do not.
    bool m_scriptDeclaring = false;
    /// +1 won, -1 lost, 0 still going. Set by `win` / `lose`, once.
    int m_scriptOutcome = 0;
    std::string m_scriptOutcomeText;
    /// A campaign's own words in the active language: lang/<code>.json in the
    /// map, {"english": "translation"}, for the text its script and cast
    /// carry -- objectives, meters, endings, messages, speaker names. The
    /// dialogue itself is dialog/<code>/*.oddlg. Missing a string, it falls
    /// back to the game's table and then to the English.
    std::string mapText(const std::string& english) const;
    mutable std::string m_mapLangFor;             // the language m_mapLang holds
    mutable std::unordered_map<std::string, std::string> m_mapLang;
    /// The map dialogue a script opened: every option key taken in it, in
    /// order, and whether it has closed. Reset when the next one opens.
    std::vector<std::string> m_mapDialogChoices;
    bool m_mapDialogActive = false;
    bool m_mapDialogDone = true;
    bool m_mapDialogAsks = false;    // the open map dialogue has a question in it
    std::string m_reopenMapDialog;   // open in the save; asked again on the first frame
    std::string campaignSaveSig() const;
    void patchSavedCampaignState();
    /// True while the load-time re-run of a save's scripts rebuilds turn 0:
    /// no dialogue, no popup, no message -- the player has seen them.
    bool m_scriptReplaying = false;
    /// Set when a map dialogue closes; the next frame tells the script engine,
    /// outside endDialogue, so a script that opens the next conversation at
    /// once does not open it inside the teardown of the last one.
    bool m_mapDialogNotify = false;
    /// `puppet A of B`: puppet cid -> overlord cid. A puppet declares no war
    /// and signs no alliance of its own, fights its overlord's wars, and is
    /// at peace when its overlord is.
    std::map<int, int> m_scriptOverlord;
    /// `neutral X N`: cid -> first turn it is free again (INT_MAX: until
    /// lifted). A neutral declares no war and joins no alliance; it may still
    /// be attacked, and defends itself.
    std::map<int, int> m_scriptNeutralUntil;
    /// `demilitarize P.. N`: pid -> first turn troops may stand there again.
    std::map<int, int> m_scriptDmz;
    /// `aid A B N [turns T]`: paid each turn, no more than A has.
    struct ScriptAid {
        int from = -1, to = -1;
        double amount = 0.0;
        int until = 0;              ///< first turn it is no longer paid (INT_MAX: until stopped)
    };
    std::vector<ScriptAid> m_scriptAid;
    /// What `secede` names the country createRebelCountry is about to make.
    /// Empty outside that one call.
    std::string m_secedeName, m_secedeIso;
    bool m_secedeHasColor = false;
    Color m_secedeColor{};
    void resetCampaignState();
    /// The overlord of a scripted puppet, or -1.
    int scriptOverlordOf(int cid) const;
    bool scriptNeutralActive(int cid) const;
    /// Once a turn, beside the script engine's tick: aid paid, demilitarised
    /// provinces cleared, puppets brought into line with their overlords.
    void scriptCampaignTurn();
    /// Puppets into their overlords' wars and out of wars their overlords are not in.
    void scriptSyncPuppets();
    /// Everyone standing on demilitarised ground walks off it, or is stood down.
    void scriptClearDmz();
    /// War between a and b just began: puppets follow their overlords in, and
    /// an overlord comes to a puppet's defence.
    void scriptPuppetsJoinWar(const std::string& attackerIso, const std::string& defenderIso);
    /// Peace between a and b: their puppets' wars with the other side end too.
    void scriptPuppetsMakePeace(const std::string& isoA, const std::string& isoB);

    /// Is war between these two forbidden by a script's truce this turn?
    bool scriptTruceActive(int cidA, int cidB) const;
    /// The panel of objectives and meters, top centre of the map.
    void drawCampaignHud();
    /// `win` / `lose`: the outcome, once, and the popup that announces it.
    void scriptEndCampaign(bool won, const std::string& text);
    nlohmann::json campaignStateJson() const;
    void loadCampaignStateJson(const nlohmann::json& j);

    // Moved into sim::WorldState (REWORK_PLAN item 4); this is a reference-alias
    // into m_world so existing m_turnNumber call sites are unchanged. m_world is
    // declared before this member, so the reference binds to a live object.
    int& m_turnNumber = m_world.turnNumber;

    // ─── Script engine ───
    ScriptEngine* m_scriptEngine = nullptr;
    std::vector<ScriptError> m_scriptErrors;
    float m_scriptErrorTimer = 0.0f;
    void runMapScripts();
    void drawScriptErrors();

    // ─── Mail ───
    //
    // One box per country, each holding both sides of every correspondence it
    // is part of. Per country rather than one global log because that is what
    // makes isolation structural: handing a language model "Britain's box" is
    // the whole of what Britain can see, with no filter to forget.
    std::unordered_map<int, mail::Box> m_mail;

    // ─── The language-model module, if one is loaded ───
    //
    // False until the module exists and answers. Every bot path reads this, so
    // an absent module makes them dead rather than broken: no Mail button
    // claiming advisors, no country listed that can never reply.
    bool m_llmAvailable = false;
    /// Which countries it speaks for. Empty with the module loaded means "every
    /// country not held by a person", which is the ordinary single-player case.
    std::set<int> m_llmCountries;
    /// Each country's own door, for countries that are not the player. In
    /// multiplayer this is filled from the roster; a bot's is always Open.
    std::unordered_map<int, mail::Lock> m_mailLocks;

    bool llmConfigured() const;
    void rebuildLlmCountries();
    /// Recompute m_llmAvailable when the configuration has moved. Per frame.
    void refreshLlmAvailability();
    /// Ask once, off the game thread, whether the release host answers.
    void probeLlmNetwork();
    /// 0 not yet known, 1 online, 2 offline.
    int  llmNetworkState() const;
    /// Fingerprint of the fields refreshLlmAvailability watches.
    std::string m_llmConfigSeen;
    /// Whether the endpoint answers -- ANY runner, not only one we started.
    bool m_llmAlive = false;
    /// What the runner says it has pulled. Empty when it is not answering.
    std::vector<std::string> m_llmModels;
    double m_llmProbeAt = 0.0;       ///< next status probe
    double m_llmNextStartAt = 0.0;   ///< backoff, so a failing start is not respawned every tick
    /// Ask one advisor to answer. `groupId` non-zero means answer a room, in
    /// which case `toCountry` is unused -- the reply goes to every member.
    void askAdvisor(int fromCountry, int toCountry, int groupId = 0);
    void runAdvisors();
    void collectAdvisorAnswers();
    /**
     * How long a turn may wait for advisors before going on without them.
     *
     * Long enough for a local model to finish a letter it has already started
     * (measured at roughly one to four seconds warm, more on a cold load), and
     * short enough that a runner which has died costs one pause rather than the
     * game. See the note in processTurn.
     */
    static constexpr double kAdvisorTurnWait = 10.0;
    std::string llmRelativeStrength(int fromCountry, int toCountry) const;
    /// Fill in what a foreign ministry would plausibly know, in words.
    void describeSituation(int me, int them, llm::Situation& out) const;
    /// Answer one thing an advisor asked to look up. Words only.
    std::string answerAdvisorTool(int me, const std::string& tool,
                                  const std::string& argument) const;
    /**
     * What `iso` claims but does not hold, and who holds it, in words.
     *
     * `mine` only changes the voice -- "you claim" against "they claim" -- so
     * that our_claims and claims_of cannot drift apart in what they actually
     * count. Both are public knowledge: a claim is a thing a country declares.
     */
    std::string llmDescribeClaims(const std::string& iso, int me, bool mine) const;
    /// Province counts as of last turn, for "has this been going well".
    std::unordered_map<int, int> m_llmLastHoldings;
    /**
     * How each advisor has been left disposed toward each correspondent.
     *
     * Keyed (from << 20 | to) and DIRECTIONAL: Britain warming to France says
     * nothing about France's view of Britain, and one shared number would let
     * a player talk a country round by writing to it in its own voice.
     * Range [-1, 1]; see llmDispositionToward for what reads it.
     */
    std::unordered_map<long long, float> m_llmDisposition;

    /**
     * What each advisor has decided its country is trying to achieve.
     *
     * WRITTEN BY THE COUNTRY, NOT BY THE GAME. A correspondent handed its aims
     * has no aims; one that decided them has something to refuse for. This is
     * the whole of the difference between a country that says "of course, the
     * idea has merit" to every proposal and one that asks what it gets.
     */
    std::unordered_map<int, std::string> m_llmGoal;

    /**
     * How each advisor wants its government to lean, per action.
     *
     * Keyed (country << 20 | globalActionIndex); the value is [-1, 1]. Read as
     * a bounded thumb on the scale where the policy chooses -- it never picks
     * an action, it makes one likelier. See AISystem's qbias.
     *
     * SCOPE, STATED HERE BECAUSE IT IS EASY TO ASSUME OTHERWISE: this reaches
     * the actions the policy SAMPLES. A large part of what the AI does runs
     * through reflexes that never consult the net at all -- garrisoning,
     * fortifying, disbanding, campaigning -- and a lean has no effect on those.
     */
    std::unordered_map<long long, float> m_llmIntent;

    /// Leans against a named reflex, keyed by country then reflex name.
    std::unordered_map<int, std::unordered_map<std::string, float>> m_llmReflexLean;

    /**
     * SCOPED INTENT: what an advisor has named, rather than what it has leaned.
     *
     * A lean says "more attacks"; this says "attack THEM". The difference is
     * the whole design: the advisor names a subject and the AI keeps every
     * tactical decision -- which province, which army, whether the assault is
     * winnable at all. A model that cannot compute a combat margin should not
     * be choosing where to attack, and here it does not.
     *
     * m_llmPress LEANS THE CHOICE AMONG TARGETS THAT ALREADY CLEAR THE BAR.
     * It must never be read as a claim, and the reason is worth the space
     * because the wrong version looks obviously right:
     *
     *   AI_WAR_BAR_CLAIMED    0.85     "reconquest: unchanged"
     *   AI_WAR_BAR_UNCLAIMED  2.00
     *
     * attackCandidates picks the bar with `claimed ? ... : ...`, and the gate
     * is `mySide < theirSide * bar + 200`. Against a defender of strength 1000
     * that is 2,200 unclaimed and 1,050 claimed -- below parity. The low bar is
     * deliberate for taking back YOUR OWN land, a war you are already in the
     * middle of. Treating a pressed country as claimed would hand that
     * reconquest exemption to any country a language model names, and let it
     * start wars it is LOSING. The power check would still run; the number it
     * checks against would drop by a factor of 2.35.
     *
     * So: the set of admissible targets is the AI's, unchanged, and this only
     * orders that set. If the model names somebody the AI cannot beat, nothing
     * happens -- which is the correct behaviour and the one a player can be
     * told about.
     */
    std::unordered_map<int, int> m_llmPress;          ///< country -> country it presses
    std::unordered_map<int, std::string> m_llmDoctrine;  ///< country -> doctrine it wants next

public:
    /// The country `cid` has been told to press, or 0. Zero without the module.
    int  llmPressTarget(int cid) const;
    /// A doctrine id its advisor asked for, or empty. Empty without the module.
    std::string llmPreferredDoctrine(int cid) const;
private:

public:
    /**
     * How warmly `me` regards `them` after their correspondence: [-1, 1].
     *
     * ALWAYS 0.0 WITHOUT THE MODULE, which is what keeps every benched game
     * identical to one played without a language model installed.
     */
    float llmDispositionToward(int me, int them) const;
    /**
     * How strongly this country's advisor wants one action, in [-1, 1].
     *
     * ALWAYS 0.0 WITHOUT THE MODULE, checked here rather than at the call site,
     * for the same reason llmDispositionToward does it: every caller is inside
     * the measured AI.
     */
    float llmIntentFor(int cid, int module, int action) const;

    // ── The surrogate advisor (REWORK_PLAN workstream D) ────────────────────
    // A deterministic stand-in for the language-model advisor, so the steering
    // channel the LLM feeds (m_llmIntent -> llmIntentFor -> the AI's qbias) is
    // exercised and MEASURABLE where no model runs -- the benchmark and the
    // training loop, where llmConfigured() is false and the real advisor is
    // silent. OFF by default (OD_AI_SURROGATE), so a run without it is
    // byte-identical; ON, it emits a few leans from game state each turn and the
    // policy decides with the thumb on the scale, which is what lets a bench arm
    // ask whether the channel is worth anything. See computeSurrogateIntent.
    static bool aiSurrogateEnabled();
    void computeSurrogateIntent(int cid);
    /**
     * Whether this country's advisor has asked, firmly, that a reflex not run.
     *
     * A REFLEX IS A RULE, NOT A CHOICE, so a preference cannot be a thumb on a
     * scale -- the only thing it can mean is "not this turn". That is far
     * blunter than the nudge on a sampled action, and three of these are worth
     * 6 to 14 points of the world by ablation, so it is deliberately hard to
     * reach and deliberately capped:
     *
     *   - it takes TWO consistent asks, not one; and
     *   - at most kLlmMaxSuppressed run at once, so a country cannot be talked
     *     out of its whole defence one reflex at a time.
     *
     * Always false without the module.
     */
    bool llmSuppressesReflex(int cid, const char* reflex) const;
    /**
     * THE CEILING ON HOW MUCH OF THE AI AN ADVISOR MAY SWITCH OFF AT ONCE: one.
     *
     * It was two, chosen because two felt cautious. Measured on hold-out set C,
     * 400 turns, against a control of 238 / 52.53%:
     *
     *     -garrison alone      -2.43 land
     *     -campaign alone      -9.37
     *     sum of parts        -11.80
     *     BOTH together       -19.13     62% worse than additive
     *
     * The per-seat shape is the argument, not the total. USA GAINED 5.4 from
     * losing garrison and 5.5 from losing campaign, and lost everything when it
     * lost both. CHN lost 1.1 and 3.0 separately and 11.4 together. Two
     * suppressions each individually harmless composed into a collapse, and no
     * single-rule measurement could have predicted it -- these reflexes are not
     * independent contributors, they are ALTERNATIVES. Garrison holds a
     * threatened border; campaign takes ground back. Lose one and the other
     * compensates. Lose both and nothing defensive is left, because the
     * policy's own attack action is gated on opportunism rather than survival.
     *
     * The triple settled it from the other side. Adding fortify to that pair
     * cost only 1.43 more, against 16.70 for the second suppression -- twelve
     * times less. The third is nearly free because by then the country has no
     * defensive behaviour left and does not miss its forts. So the cliff is
     * between one and two, and a cap of 2 would have sat exactly on it.
     *
     * AND THE DANGER IS NOT "TWO EXPENSIVE RULES", IT IS TWO THAT SUBSTITUTE
     * FOR EACH OTHER. garrison measured -2.43 on that set -- the CHEAPEST of
     * the three -- and is half of the worst pair. Any cheapest-first ordering
     * picks it happily. Nothing in a single-rule table encodes which rules
     * cover for which, so raising this number needs its own pair measurement
     * and cannot be inferred from the costs below.
     */
    static constexpr int kLlmMaxSuppressed = 1;
    /// Two consistent asks. One is a remark; two is a policy.
    static constexpr float kLlmSuppressAt = -0.67f;
private:
    void applyLlmLean(int cid, const std::string& phrase);
    void applyLlmPress(int cid, const std::string& name);
    void applyLlmDoctrine(int cid, const std::string& name);
public:
private:

    // ─── Reporting a letter, and reviewing what was reported ───
    bool m_reportOpen = false;
    int  m_reportMessageId = 0;
    int  m_reportCountry = 0;
    int  m_reportReason = 0;
    std::string m_reportNote;
    bool m_reportWithContext = true;
    bool m_reportNoteFocus = false;

    static const char* reportReasonId(int index);
    static const char* reportReasonLabel(int index);
    void openReportDialog(int messageId, int aboutCountry);
    void closeReportDialog();
    void sendReportToIssuer();
    void sendReportToHost();
    static const std::string& moderationResult();
    std::string mpPsidForCountry(int countryId) const;
    std::string mpServerLabel() const;
    bool canReportToIssuer(int countryId) const;

    /// One complaint a player sent to this host. Held for the host to read.
    struct HostReport {
        uint16_t fromPeer = 0;
        uint16_t aboutPeer = 0;
        std::string reason;
        std::string note;
        std::string message;
        int  atTurn = 0;
        bool dealtWith = false;
    };
    std::vector<HostReport> m_hostReports;
    bool m_hostReportUnread = false;
    bool m_hostReportsOpen = false;
    int  m_hostReportScroll = 0;
    void drawHostReports();
    void updateHostReports();
    /// Names the host has removed. Advisory: a host's own record, kept so a
    /// rejoining name is recognisable, not an enforcement mechanism.
    std::set<std::string> m_hostBanned;

    // ─── The account service's review queue, for a developer-badged account ───
    struct DevReport {
        std::string id, reporter, accused, reason, note, message, server;
        std::string status, outcome;
        std::vector<std::string> context;
        long long at = 0;
    };
    // ─── The admin panel ──────────────────────────────────────────────────
    //
    // Two tabs behind one menu entry: the reports queue that was already here,
    // and the announcement board's editing view. Both are gated by the same
    // badge on the service, so the game asks for no secret and stores none.
    // ─── Chat plays a country ─────────────────────────────────────────────
    //
    // See src/Game_ChatPlays.cpp. The rules live in stream/ChatVote.h and
    // stream/IrcParse.h, which have no socket and no Game in them.
    static constexpr int CHAT_ACT_NONE  = 0;
    static constexpr int CHAT_ACT_WAR   = 1;
    static constexpr int CHAT_ACT_PEACE = 2;

    void startChatPlays(const std::string& channel, int countryId);
    void stopChatPlays();
    bool chatPlaysActive() const;
    void openChatVote();
    void applyChatWinner();
    void pumpChatPlays();
    void drawChatVotePanel(int x, int y, int w);
    /// Rewrite overlay.txt / overlay.json for OBS. See stream/OverlayFeed.h.
    void writeOverlayFeed();
    /// Tell Discord what the player is doing. See stream/Presence.h.
    void pumpDiscordPresence();
    discordrpc::Rpc m_discord;
    /// The world's own name, for the presence line. Never the save path.
    std::string m_currentWorldName;
    std::vector<chatvote::Option> buildChatOptions(int cid) const;

    std::unique_ptr<chatread::Reader> m_chatReader;
    chatvote::Poll m_chatPoll;
    int         m_chatCountry = 0;
    std::string m_chatNote;
    std::string m_chatLastWinner;

    enum class AdminTab : uint8_t { Reports = 0, Announcements };
    AdminTab m_adminTab = AdminTab::Reports;

    void drawAdminAnnouncements(int x, int y, int w, int h, Vector2 mouse, bool click);
    void updateAdminAnnouncements();
    void fetchAdminAnnouncements();
    void editAnnouncement(const std::string& op, const std::string& id,
                          const std::string& itemJson);
    void postComposedAnnouncement();
    void collectAdminAnnouncements();

    /// Everything on the board, hidden entries included. The editing view.
    std::vector<odnews::Item> m_adminAnnouncements;
    std::vector<bool>         m_adminAnnHidden;   ///< parallel to the above
    std::string m_adminAnnStatus;

    /// The composer. Plain fields; `m_adminField` says which has the caret.
    std::string m_annId, m_annTitle, m_annBody, m_annBtnLabel, m_annBtnParam;
    std::string m_annEventIn;      ///< "3d", "6h 30m" -- how far off the event is
    int  m_annBtnAction = 0;       ///< 0 none, 1 join, 2 community, 3 account
    int  m_annTimeStyle = 0;       ///< 0 none, 1 local, 2 countdown
    int  m_adminField = -1;        ///< which composer field has focus

    std::vector<DevReport> m_devReports;
    bool   m_devReportsOpen = false;
    int    m_devReportScroll = 0;
    int    m_devReportSelected = -1;
    double m_devReportRefetch = 0.0;

    /// How long a timeout lasts, chosen on the screen. Index into
    /// kTimeoutChoices; a week is the default because it is the common answer,
    /// not the only one.
    int m_devTimeoutChoice = 2;
    /// What the moderator typed. The single source of truth for the length;
    /// a chip fills it in rather than being a second setting beside it.
    std::string m_devTimeoutText = "7d";
    bool m_devTimeoutFocus = false;
    /// Which list is showing. Solved reports move out of the way rather than
    /// being deleted -- a decided report is the record of a decision, and the
    /// history is most of what makes the next one easier to judge.
    enum class ReportTab { Open = 0, Solved, Lookup };
    ReportTab m_devTab = ReportTab::Open;

    /// The person being looked up, as typed: a nickname or an account id.
    std::string m_devLookupText;
    bool        m_devLookupFocus = false;
    bool        m_devLookupPending = false;
    struct DevProfile {
        std::string id, nickname, banReason;
        long long created = 0, bannedUntil = 0, bannedAt = 0;
        int  linkedCount = 0;
        bool banned = false;
        bool valid = false;
        std::vector<std::string> badges;
        std::vector<DevReport> against, filed;
    };
    DevProfile m_devProfile;
    void lookUpAccount();
    void actOnAccount(const char* action, double days);
    void parseProfile();
    void drawLookupTab(int x, int y, int w, int h, Vector2 mouse, bool click, Color accent);

    static double parseTimeoutDays(const std::string& text);
    static std::string describeTimeout(double days);
    struct TimeoutChoice { const char* label; int days; };
    static const TimeoutChoice kTimeoutChoices[];
    static const int kTimeoutChoiceCount;

    /// Whether this account carries the developer badge. A CONVENIENCE for
    /// hiding the menu entry -- the service checks it on every request, and is
    /// the thing that actually decides.
    bool isDeveloper() const;
    void openDevReports();
    void closeDevReports();
    void fetchDevReports();
    /// How many accounts exist, for the Admin header. Fails silently.
    void fetchAdminOverview();
    void parseDevReports();
    void decideDevReport(const std::string& id, const char* action, double days);
    void drawDevReports();
    void updateDevReports();
    void drawReportDialog();
    void updateReportDialog();

    bool  m_mailOpen = false;
    int   m_mailThread = 0;        ///< which correspondent is open, 0 = the list
    std::string m_mailDraft;       ///< what is being typed now
    int   m_mailEditing = 0;       ///< id of the pending letter being rewritten
    int   m_mailScroll = 0;
    int   m_mailListScroll = 0;
    bool  m_mailComposeFocus = false;
    int   m_mailPickerScroll = 0;
    bool  m_mailPicking = false;   ///< choosing who to start a letter to
    std::string m_mailNotice;      ///< why the last attempt was refused
    double m_mailNoticeUntil = 0.0;
    /// Letters that arrived on the turn just resolved, for the notice.
    int   m_mailArrived = 0;

    /// The box for a country, created on first use.
    mail::Box& mailbox(int countryId) { return m_mail[countryId]; }
    const mail::Box* mailboxIfAny(int countryId) const;

    /// What the host permits, and whether anyone could answer.
    mail::Rules mailRules() const;
    /// Whether the Mail button should exist at all.
    bool mailAvailable() const { return mail::available(mailRules()); }
    /// Whether this country is played by a language model rather than a person.
    bool mailIsBot(int countryId) const;
    /// That country's own door setting.
    mail::Lock mailLockOf(int countryId) const;

    /// Send everything pending, everywhere. Called once as the turn resolves.
    int deliverMail();
    /**
     * The rooms this game has. Held on the Game rather than in a Box, because
     * a room is shared: every member's box holds its own copy of the LETTERS,
     * and there must be exactly one copy of the MEMBERSHIP or two players can
     * disagree about who is in the conversation.
     */
    std::vector<mail::Group> m_mailGroups;
    int m_nextMailGroupId = 1;
    const mail::Group* mailGroup(int id) const;
    mail::Group* mailGroupMut(int id);
    /// Make a room owned by `owner` with `members` in it. Returns its id.
    int createMailGroup(int owner, const std::string& name, const std::vector<int>& members);
    /// Remove somebody. False when the rules say `who` may not.
    bool removeFromMailGroup(int groupId, int who, int whom);
    /// Leave one yourself. An owner who leaves orphans the room, never kills it.
    bool leaveMailGroup(int groupId, int who);

    void openMail();
    /// Open Mail straight into the module setup, bypassing mailAvailable().
    void openLlmSetup();
    /// Start / stop the runner this game installed. See m_llmServerPid.
    void startLlmServer();
    void stopLlmServer();
    bool llmServerRunning() const;
    /// Whether the configured model is one the runner actually has.
    bool llmModelPresent() const;
    /// Probe the runner and restart it if it is not up. Per frame; self-throttling.
    void pumpLlmServer();
    void closeMailSettings();
    void closeMail();
    void drawMail();
    void updateMail();
    void drawMailNotice();
    bool m_mailSettingsOpen = false;
    /// Mail was opened purely to set the module up, from the settings menu,
    /// with no correspondents yet. Decides where leaving the pane goes.
    bool m_mailSetupOnly = false;
    int  m_mailSettingsScroll = 0;
    /// The "write to..." filter. A hundred and ninety countries is a list
    /// nobody scrolls; it is a list you search.
    std::string m_mailPickerQuery;
    /// The room whose thread is open, or 0 when the open thread is a
    /// correspondence with m_mailThread. Exactly one of the two is set.
    int  m_mailGroupThread = 0;
    /// Picking members for a room rather than one country to write to.
    bool m_mailPickingGroup = false;
    std::vector<int> m_mailGroupPicks;
    /// Which runner field is being typed into: 0 endpoint, 1 model,
    /// 2 API key, -1 none.
    int  m_mailLlmField = -1;
    std::string m_llmTestResult;
    bool m_llmTestOk = false;
    /// Ask the configured runner whether it is there and knows the model.
    void testLlmRunner();
    void pumpLlmTest();
    bool m_llmInstalling = false;
    /**
     * The runner we started, if we started it. 0 when we did not.
     *
     * Only ever a process THIS GAME launched. A runner the player was already
     * running is theirs, and stopping it on our way out would kill something we
     * did not start -- so the Stop button and the shutdown hook both apply to
     * this pid alone.
     */
    long long m_llmServerPid = 0;
    /// Fetch Ollama in the background. See llm/Runner.h for the checks.
    void installLlmRunner();

    // ─── Pulling the weights ───
    bool m_llmPulling = false;
    std::string m_llmPullModel;
    std::string m_llmPullStatus;
    float m_llmPullFraction = 0.0f;
    void pullLlmModel(const std::string& model);
    void pumpLlmPull();
    void drawMailSettings(int x, int y, int w, int h, Vector2 mouse, bool click,
                          Color accent);
    void drawMailThread(int x, int y, int w, int h, Vector2 mouse, bool click,
                        Color accent);
    bool mailSendDraft();

    // ─── Reporting a problem, sending an idea, rating the game ───
    //
    // One form serves all three. It draws over everything, including the map
    // editor, and updateFeedbackForm() takes the keyboard while it is open --
    // see src/Feedback.h for what is sent and what is not.
    bool               m_feedbackOpen = false;
    feedback::Kind     m_feedbackKind = feedback::Kind::Bug;
    feedback::Category m_feedbackCategory = feedback::Category::UI;
    std::string        m_feedbackTitle;
    std::string        m_feedbackBody;
    int                m_feedbackField = 0;      ///< 0 title, 1 description
    bool               m_feedbackAttach = true;  ///< send the diagnostics block
    /// The reporter asked not to be named in what gets published.
    bool               m_feedbackAnonymous = false;
    bool               m_feedbackPreview = false;///< showing that block in full
    int                m_feedbackPreviewScroll = 0;
    /// Built when the form opens and sent verbatim. Not rebuilt at send time:
    /// what leaves the machine has to be exactly what the player was shown.
    std::string        m_feedbackDiag;
    double             m_feedbackSentAt = 0.0;
    /// The click that opened the form is not a click inside it. Without
    /// this, the pause menu's Report item and the form's Title field --
    /// both in the middle of the screen -- are hit by one press.
    bool               m_feedbackSwallowClick = false;
    /// Why a report cannot be sent right now, said before the player types it.
    std::string        m_feedbackNotice;
    double             m_feedbackNoticeUntil = 0.0;

    /// Asked once, in the corner, after long enough to have an opinion. See
    /// maybeOfferRating(); `ratingAsked` in the config makes "not now" mean
    /// never.
    bool  m_ratingPromptOpen = false;
    float m_playedSeconds = 0.0f;   ///< the part of a minute not yet counted
    int   m_playClockUnsaved = 0;   ///< minutes counted but not yet written out

    /**
     * Something just went well for the player, and the prompt may use it.
     *
     * Set where the good thing happens -- currently a war ended on terms that
     * gained the player ground -- and cleared when the prompt spends it. It is
     * a latch rather than an event because the moment it is set is exactly the
     * moment the player is reading a peace deal, and a box in the corner then
     * is an interruption; maybeOfferRating() waits for the next quiet frame.
     */
    bool  m_ratingMoment = false;

    // ─── "this tab will lose your game" ──────────────────────────────────
    //
    // Shown ONLY to a browser player whose storage the browser actually
    // refused, which is a real and invisible state -- see odPersistWorking().
    // Runtime-only, and that is not an oversight: a flag saved to the config
    // of a session whose config cannot be saved would be asked again every
    // time regardless, so it is honest about being per-session.
    bool m_persistWarnOpen = false;
    bool m_persistWarnDone = false;
    void maybeWarnAboutThisTab(float dt);
    void drawPersistWarning();
    /** @return true when the pointer is over the warning. */
    bool updatePersistWarning();
    void backUpStateNow();
    Rectangle persistWarnRect() const;
    Rectangle persistWarnGetRect() const;
    Rectangle persistWarnBackupRect() const;
    Rectangle persistWarnDismissRect() const;

    /**
     * The usage-reporting question, asked once and early.
     *
     * EARLY BECAUSE IT IS CONSENT, NOT A FAVOUR. Nothing is sent until this is
     * answered yes, so every minute it waits is data that was never collected
     * and cannot be. The rating prompt waits for an opinion to exist; this one
     * only waits long enough to be sure somebody is actually playing.
     *
     * It is deliberately the FIRST of the two to appear, and the two never
     * overlap: maybeOfferRating() holds off while this is open and vice versa.
     * Two boxes in one corner is how both get dismissed unread.
     */
    bool  m_usagePromptOpen = false;

    /// The frame the form opened on, kept so the player can still see what they
    /// are reporting. Same trick as m_popupBackdrop, and for the same reason:
    /// the world behind is a picture, so it cannot take a click meant for the
    /// form.
    Texture2D m_feedbackBackdrop{};
    /// Whether the capture has been attempted for this opening. The grace frame
    /// below must happen at most once: if LoadImageFromScreen ever fails, an
    /// untried flag would leave the form permanently non-modal.
    bool      m_feedbackBackdropTried = false;

    std::string feedbackDiagnostics() const;
    void openFeedbackForm(feedback::Kind kind, feedback::Category category);
    void closeFeedbackForm();
    void submitFeedbackForm();
    void drawFeedbackForm();
    void drawFeedbackNotice();
    void updateFeedbackForm();
    void drawRatingPrompt();
    bool updateRatingPrompt();
    /**
     * The tip jar, mentioned once, on the main menu after a long enough game.
     *
     * NOT a fourth box during play. The in-game corner already carries the
     * usage question, the lost-tab warning and the rating prompt, and a money
     * ask is the one of the four that costs goodwill if it lands at a bad
     * moment. It takes the main-menu corner instead, behind the same door the
     * multiplayer invitation uses: the player has just finished playing and the
     * next thing in front of them is a menu.
     */
    void drawSupportPrompt();
    /** @return true when the pointer is over the prompt. */
    bool updateSupportPrompt();
    void offerSupportAfterGame();
    Rectangle supportPromptRect() const;
    Rectangle supportGoRect() const;
    Rectangle supportDismissRect() const;
    bool m_supportOpen = false;
    Rectangle ratingPromptRect() const;
    Rectangle ratingRateRect() const;
    Rectangle ratingWrongRect() const;
    Rectangle ratingDismissRect() const;
    bool promptsAreHidden() const;
    void tickPlayClock(float dt);
    void maybeOfferRating(float dt);
    void maybeOfferUsage(float dt);
    void drawUsagePrompt();
    bool updateUsagePrompt();
    Rectangle usagePromptRect() const;
    Rectangle usageYesRect() const;
    Rectangle usageNoRect() const;

    // ─── Map Editor ───
    MapEditor* m_mapEditor = nullptr;
    void drawMapEditor();
    void updateMapEditor();

    void processTurn();
    // The turn's resolution mechanics, lifted out of processTurn as the first
    // slice of REWORK_PLAN item 5 (a pure step()). It runs the whole turn --
    // income, every country's turn, navy, diplomacy, population, policies,
    // eliminations, fog -- on m_world, and does nothing else: processTurn keeps
    // the snapshot/delta/save, the repaint, mail, chat, achievements, bench and
    // multiplayer, which are the side effects item 5 separates from resolution.
    // Loading frames are injected as `progress` so a headless caller passes a
    // no-op. Still lazily creates m_ai; that moves out in a later slice.
    void resolveTurnCore(const std::function<void(float, const char*)>& progress);

    // The turn resolver's PRNG, drawing from m_world.simRng (REWORK_PLAN item 3,
    // formerly a file static with free accessors in GameInternals.h). Members so
    // a copied world rolls its own dice. simRand is non-negative, like rand();
    // seedSimRng reseeds per map; simRngState/setSimRngState save and restore the
    // whole stream so a reload resumes it rather than rewinding to the seed.
    int simRand();
    void seedSimRng(unsigned int seed);
    int simRandShared();
    std::string simRngState();
    void setSimRngState(const std::string& st);

    void processCountryTurn(int countryId);
    // ── SIMULTANEOUS DECISIONS (OD_AI_SIMULTANEOUS, experimental) ──
    // Phase A: every country's economy and decision, orders held, in id order.
    // Phase B is the ordinary loop; processCountryTurn applies a held country's
    // orders instead of deciding again. What threads will later run in
    // parallel; this is the single-threaded version, to measure the rule.
    void decideSimultaneously(const std::vector<int>& cids);
    void decideCountry(int countryId);
    struct SimulHold;                         // Game_TurnLogic.cpp
    std::shared_ptr<SimulHold> m_simulHold;   // shared_ptr: deleter fixed where the type is complete
    void processArmyMovement(int countryId);
    void processNavyMovement(int countryId);
    void processNavyCombat(int countryId);
    void cleanupSunkShips();
    void eliminateDefeatedCountries();
    void processDiplomaticRequests();
    /**
     * Walk a stack home when a treaty leaves it standing somewhere it has no
     * standing to be.
     *
     * A ceasefire or a broken alliance can end with one country's army sitting
     * inside another's borders with neither a war nor an alliance between them
     * -- a position no order the game accepts can produce, and one nothing else
     * cleans up, so the stack sits there indefinitely as a garrison nobody
     * agreed to. This marches it to the nearest province its owner holds, by
     * the province graph rather than by map distance, because armies walk.
     *
     * Rebels are exempt both ways: rebel-held land is a war zone whatever the
     * relations table says, and a rebel stack inside a country IS the revolt.
     */
    void repatriateStrandedArmies();
    void processUpgrades();
    // Refloat a hull that is sitting on land. False if none was found nearby.
    bool nudgeShipToWater(NavyShip& s);

    // ── Sea routing ──
    //
    // A COARSE MAP OF WHERE WATER CONNECTS TO WHAT. The land raster is
    // 8192x4096, far too fine to search per ship per turn, but ocean topology
    // is a large-scale fact: whether the Mediterranean reaches the Atlantic
    // does not depend on 16-pixel detail. This downsamples hard, keeps one real
    // water pixel per navigable cell so every waypoint is guaranteed to be at
    // sea, and labels connected components so "can this fleet even get there"
    // is an O(1) question.
    //
    // Built once per map load; ocean shape does not change during a game.
    struct NavGrid {
        int w = 0, h = 0;                 // cells
        int cell = 0;                     // raster pixels per cell
        std::vector<uint8_t> navigable;   // 1 = has water
        std::vector<int32_t> px, py;      // a real water pixel inside the cell
        std::vector<int32_t> component;   // -1 = land

        /**
         * Which of the 8 neighbours this cell can actually be SAILED to.
         *
         * Bit (dy+1)*3 + (dx+1). A cell is navigable if it holds any water,
         * and its remembered pixel can sit anywhere in it -- so two adjacent
         * navigable cells on opposite shores of a peninsula were joined by an
         * edge whose straight line goes overland. That is how Russian hulls
         * came to cross Crimea: both cells hold Black Sea water, the Black Sea
         * is one body, so every check passed and the leg between them was
         * never looked at.
         *
         * This is the same mistake the component pass above documents, one
         * level down: connectivity was made honest, adjacency was not.
         */
        std::vector<uint16_t> link;
        bool linked(size_t i, int dx, int dy) const {
            return (link[i] >> ((dy + 1) * 3 + (dx + 1))) & 1u;
        }
        bool ready() const { return w > 0 && h > 0; }
    };
    /** One hull has left m_ships: drop every order that named it and shift
     *  the indices of every order that named a later one. See the definition. */
    void forgetShipOrders(int removedIdx);

    // ─── Ship routes, for looking at ────────────────────────────────────────
    //
    // DISPLAY ONLY. Nothing in here is ever read by processShipMovement, and it
    // must stay that way: the resolver plans its own route and is the only
    // authority on where a hull goes. This exists because the overlay used to
    // draw a STRAIGHT LINE from the hull to its destination -- the one path a
    // ship never sails, since the router goes around land -- so a player
    // watching a boat leave that line had no way to tell a working voyage from
    // a broken one.

    /**
     * A route computed for the overlay, for an order the resolver has not
     * planned yet.
     *
     * An order is queued with a destination and an EMPTY route; the route is
     * filled in when the turn resolves. So between issuing an order and
     * pressing the turn button -- exactly when a player most wants to see where
     * the boat is going -- there is nothing to draw. This fills that gap and is
     * thrown away the moment the real route exists.
     *
     * Cached on what it was computed FOR, so a route is planned once per order
     * rather than once per frame; navRoute is a BFS over the coarse nav grid,
     * which is cheap enough once and not cheap enough sixty times a second.
     */
    struct ShipRoutePreview {
        double fromLon = 0, fromLat = 0, destLon = 0, destLat = 0;
        std::vector<std::pair<double, double>> route;
        bool reachable = false;
    };
    std::unordered_map<int, ShipRoutePreview> m_shipRoutePreview;

    /**
     * The legs this order will sail, real if the resolver has planned it and
     * previewed if it has not. `reachable` is false when the router cannot get
     * there at all, which the overlay draws differently rather than hiding.
     */
    const std::vector<std::pair<double, double>>* shipDisplayRoute(
        const PendingShipMoveOrder& mo, bool& reachable);

    /**
     * Draw one voyage: the route it will actually walk, with the part this
     * turn's range reaches drawn solid and the rest of the voyage faint.
     *
     * Takes a colour so the middle-state overlay can draw other countries'
     * voyages in their own colours with the same code.
     */
    void drawShipRoutePath(const PendingShipMoveOrder& mo, Color col, float alpha);
    bool projectRoutePoint(Vector2 w, float shift, Vector2& out) const;
    bool drawShellArc(Vector2 wa, Vector2 wb, Color col, float bodyW,
                      Vector2& headFrom, Vector2& headAt) const;
    void drawMapSegment(Vector2 a, Vector2 b, float shift, float thick, Color col) const;

    // ─── The middle state: what every country ordered this turn ─────────────
    //
    // WHY THIS IS A RECORD AND NOT A LIVE PEEK. The obvious reading of "show
    // me what the other countries are doing" is an overlay on the live map of
    // everyone's pending orders. That cannot be built, because those orders do
    // not exist yet: an AI country thinks inside processCountryTurn, and
    // processArtilleryOrders erases each shot as it fires it. While the player
    // is looking at the map between turns, the order queues hold the player's
    // own orders and nothing else.
    //
    // So the orders are recorded as they are about to resolve, and the view
    // shows the turn that just happened. That is the only implementable
    // version -- and it is also the only one that is safe in multiplayer,
    // since it reveals only what the results of the turn already reveal. A
    // live overlay of enemy intentions would decide games.

    struct TurnOrderMark {
        // WHAT A COUNTRY DID THIS TURN, not only where it went. A middle
        // state that shows movement and nothing else says what the armies did
        // and stays silent on what produced them; the build-up IS the news in
        // most turns of this game.
        // NavalBombard is separate from Artillery because it starts at a
        // HULL, not a province: a carrier standing off a coast has no province
        // centre to draw from, and giving it one would put the shell's flight
        // over whichever province the ship happened to be nearest.
        enum class Kind : uint8_t { Artillery, ArmyMove, ShipVoyage, Recruit, Build,
                                    NavalBombard };
        Kind kind = Kind::ArmyMove;
        int countryId = 0;
        int fromProvince = -1;
        int toProvince = -1;
        /// Where the hull was when it was given the order, and where it was
        /// sent. Recorded rather than looked up later: by the time this is
        /// drawn the ship has already moved.
        double fromLon = 0, fromLat = 0, destLon = 0, destLat = 0;
        std::vector<std::pair<double, double>> route;
        /**
         * How far this hull can sail in one turn, in degrees.
         *
         * Recorded so the overlay can show ANOTHER country's ship only as far
         * as it actually got. Where a foreign fleet is ultimately headed is a
         * PLAN, not an observation: a fleet six turns out from a landing would
         * announce that landing five turns early, every turn, to everybody.
         * A turn's worth of steaming reveals a direction, which is what
         * watching a fleet actually tells you.
         */
        double turnRangeDeg = 0.0;
        std::string detail;      ///< ammo type, the share of the garrison, or what is being built
    };
    // Under fog, was this order seen? Always for the player's own and without fog.
    bool fogMarkSeen(const TurnOrderMark& m) const;
    bool fogMarkSeenBy(int cid, const TurnOrderMark& m) const;
    std::vector<TurnOrderMark> m_turnOrderLog;
    /// Standing orders the current zoom cannot legibly carry; named in the banner.
    int m_ordersHiddenByZoom = 0;
    int m_turnOrderLogTurn = -1;   ///< which turn m_turnOrderLog describes

    // m_showMiddleState is gone. It was a second answer to a question
    // Config::skipViewingOrders already answered -- "does this player want to
    // see the orders" -- and the two could disagree: the tick could be off
    // while the phase still ran, or on while it did not. One fact, one home.

    /**
     * Copy this country's queued orders into m_turnOrderLog.
     *
     * Called from processCountryTurn after the country has decided and before
     * anything it decided has been consumed, which is the only moment when a
     * country's whole turn is on the table at once.
     */
    void recordTurnOrders(int countryId);

    /** Draw the recorded turn: every country's orders, in their own colours. */
    /**
     * The glyphs a province wears when something is being done to it.
     *
     * These already existed, drawn one-off in four places for the LOCAL
     * player: a green plus for an industry, fort or port going up, an orange
     * S for a specialisation, a green plus above the stack for a levy, a
     * yellow B for a hull on the slipway. Each appears only in the view its
     * subject belongs to, so the industry map is not also an army map.
     *
     * The orders phase needs exactly the same marks for exactly the same
     * facts, about everybody -- so rather than invent a second visual language
     * for it (which it had: a labelled text box on every province, which at
     * world zoom covered the map), the drawing moved here and both callers use
     * it. A player who has learnt what a green plus means has learnt it once.
     */
    enum class ActionCue { Upgrade, Specialise, Recruit, ShipBuild };
    void drawActionCue(Vector2 provinceScreenPos, ActionCue kind, float sz,
                       Color tint, float zoom) const;
    /// Which view tab a cue belongs in, so nothing is drawn where it does not fit.
    static int actionCueTab(ActionCue kind, const std::string& detail);

    void drawMiddleStateOverlay();

    /**
     * m_turnOrderLog on and off the wire, for multiplayer.
     *
     * The host records the log as it resolves the turn (it is the only machine
     * that runs every country); a client applies whatever it is sent. The
     * format is private to these two functions -- the protocol layer carries it
     * as an opaque blob, exactly as it carries a player's orders.
     *
     * FAIL-CLOSED AND CONSEQUENCE-FREE. A payload that does not parse leaves
     * the log untouched and returns false: the worst outcome is a turn with no
     * overlay, because nothing else in the game reads this.
     *
     * It is NOT in saveStateJson, deliberately. The log is a few hundred
     * entries a turn with a route attached to every voyage, and state.json is
     * rewritten into the archive on every single turn -- that write is what
     * caused the 1.1.2a freeze, and this would have been several times the size
     * of the thing that caused it, for a display overlay.
     */
    // fogSeat > 0: only the marks that seat saw (fog of war); see fogMarkSeenBy.
    std::vector<uint8_t> mpSerializeTurnOrders(int fogSeat = 0) const;
    bool mpApplyTurnOrders(const std::vector<uint8_t>& payload, int turnNumber);
    /**
     * WHAT THIS COUNTRY WILL BE EARNING IN `turns` TURNS, given only what it
     * has ALREADY committed to.
     *
     * computeCountryIncome answers for right now, and right now is the wrong
     * question for any decision that takes more than one turn to pay off. A
     * factory ordered eight turns ago is not in this turn's income and will be
     * in the income of the turn it lands; a carrier under construction costs
     * nothing yet and 25 a turn for ever afterwards. A player reads both off
     * the build queue without thinking about it. The AI had no way to.
     *
     * Deterministic and cheap: it walks the pending queues, not the map, and
     * asks nothing about what anybody might decide next. Population growth,
     * conquest, war and every other source of change are deliberately absent --
     * this is "what have I already bought", not a forecast.
     */
    CountryIncomeSnapshot projectIncome(int countryId, int turns) const;
    void buildNavGrid();
    // Nearest navigable cell index to a raster pixel, or -1.
    static int navCellNear(const NavGrid& g, int px, int py);
    // Is there a sea route between these two points at all?
    bool navReachable(double lon1, double lat1, double lon2, double lat2) const;
    // Is the straight segment between these two points all water? Used to skip
    // ahead along a route only where the shortcut is genuinely sailable.
    bool navLineClear(double lon1, double lat1, double lon2, double lat2) const;
    // Waypoints from->to, in lon/lat, each guaranteed to be water. Empty if
    // unreachable. The first element is the next place to steer for.
    // ── LONGITUDE WRAPS; THE MAP DOES NOT END AT 180 ────────────────
    //
    // Every sea distance in this file was `to - from` on raw longitude. That is
    // right everywhere except across the antimeridian, where a one-degree hop
    // from 179.5E to 179.5W reads as 359 DEGREES -- and the direction vector
    // built from it points the long way round the world. A hull near the
    // Aleutians therefore measured a short leg as most of a planet, burned its
    // whole turn's range sailing the wrong way, and was reported as "stuck".
    //
    // navRoute's BFS already wraps (`if (nx < 0) nx += m_nav.w`), so the ROUTE
    // was correct and only the movement along it was not -- which is why the
    // symptom looked like bad pathfinding rather than bad arithmetic.
    //
    // NO cos(latitude) TERM, DELIBERATELY. These maps are equirectangular with
    // w = 2h, so one degree of longitude and one of latitude are the same
    // number of map pixels, and a hull's range is defined in pixels
    // (shipMaxRangePx). Degrees are therefore already proportional to map
    // distance, and "correcting" them would make range mean something different
    // at every latitude from the circle the player is shown.
    /** Shortest signed longitude difference from `a` to `b`, in [-180, 180]. */
    static double lonDelta(double a, double b) {
        double d = b - a;
        while (d >  180.0) d -= 360.0;
        while (d < -180.0) d += 360.0;
        return d;
    }
    /** Longitude folded back into [-180, 180) after a move that crossed. */
    static double wrapLon(double lon) {
        while (lon >= 180.0) lon -= 360.0;
        while (lon < -180.0) lon += 360.0;
        return lon;
    }
    /** Map-space distance in degrees, honest across the antimeridian. */
    static double seaDistanceDeg(double lon1, double lat1, double lon2, double lat2) {
        const double dLon = lonDelta(lon1, lon2), dLat = lat2 - lat1;
        return std::sqrt(dLon * dLon + dLat * dLat);
    }

    bool navRoute(double fromLon, double fromLat, double toLon, double toLat,
                  std::vector<std::pair<double, double>>& out) const;
    /**
     * WHERE A FLEET ACTUALLY SITS WHEN IT VISITS A HARBOUR.
     *
     * A port's province centre is a land pixel -- centres are anchored inside
     * the province, which is the whole point of them -- so ordering a hull to
     * one is ordering it ashore. The resolver then clamps the move at the last
     * water on the line, the hull ends up pressed against the beach, and next
     * turn the same order is issued down the same blocked line. Measured on
     * the shipped 1914 map: 38% of all moves that went nowhere had been aimed
     * at dry land in the first place.
     *
     * This answers with the nav grid's own water pixel nearest that province --
     * a point the router has already proven is at sea and in a real body of
     * water. False when the province has no navigable water anywhere near it.
     */
    bool portApproach(int provinceId, double& lon, double& lat) const;
    /**
     * WHICH SEA a province's harbour sits on, as a nav-grid component id, or -1.
     *
     * navReachable answers for a PAIR of points. This answers for one province,
     * so a caller that needs "can any of my harbours reach any of theirs" can
     * intersect two small sets of body ids instead of running a pairwise test
     * over every combination of ports on the map.
     */
    int seaBodyOfPort(int provinceId) const;
    NavGrid m_nav;
    // How far this hull may move or shoot in one turn, in map pixels, and the
    // same figure in degrees for the lon/lat resolvers. THE one definition:
    // the player's range circle, the AI's step and every resolver read it, so
    // no side can quietly get a different rule from another.
    float shipMaxRangePx(const NavyShip& s) const;
    double shipMaxRangeDeg(const NavyShip& s) const;
    // ── WHOSE ORDERS THE MAP SHOWS ──────────────────────────────────
    //
    // Every queued order used to be drawn for every country: the sky-blue line
    // of an AI fleet's next move, the green + over a province some foreign
    // power was recruiting in, "Disbanding..." over another country's
    // garrison. A player could read the AI's whole turn off the map before
    // taking their own -- and the army move arrows are interactive, so they
    // could drag the percentage on somebody else's attack.
    //
    // A spectator is the deliberate exception: nobody is playing, so there is
    // nothing to keep from them, and watching what the AI intends is the point
    // of the mode.
    bool provinceIsPlayers(int pid) const;
    bool shipIsPlayers(int shipIndex) const;

    // Are these two countries at war? Resolvers need this to refuse a shot at
    // somebody nobody declared on; the UI already refused to aim it.
    bool atWarCids(int a, int b) const;
    /**
     * How much of its land a country has lost to the countries it is at war
     * with: its claims on ground an enemy holds, over that plus what it still
     * owns. captureProvince gives every loser a claim on what it lost, so this
     * needs no record of its own. 0 for a country that owns nothing (an exile
     * is not capitulating; it is waiting to be restored). See the capitulation
     * rules in AISystem.
     */
    float territoryLostShare(int cid) const;
    // The same question about an alliance. Reads BOTH rows -- a scenario's
    // relations.json routinely fills in only one, and the two copies of this
    // that used to live as lambdas in the movement code read one row each.
    bool alliedCids(int a, int b) const;

    // ── ONE ASSAULT, ONE PLACE ──────────────────────────────────────
    //
    // A province was taken in two places that had drifted apart: the land
    // move in processArmyMovement and the landing in processShipDisembarks.
    // Both fought the FIRST hostile stack they found and ignored the rest, so
    // a province held by two enemies changed hands while one of their armies
    // was still standing on it -- the "enemy troops on my land that never took
    // it" the player sees -- and the defence was counted short into the
    // bargain. They also disagreed: a repulsed landing left a tenth of the
    // invaders squatting inside the defender's province forever, a repulsed
    // land attack left nobody, and a landing on an ALLY's coast annexed it.
    //
    // One function now, so an assault is the same event however the troops
    // arrived. `survivors` comes back with what is left of the attacking
    // force, already placed on the ground it ended up holding.
    // `fallbackPid` is where men who never got into the fight go when the
    // assault is repulsed -- the province they marched from. Combat width means
    // a large force commits only part of itself, and annihilating the reserve
    // of a failed attack would turn every repulse into a national catastrophe.
    //
    // IT DEFAULTS TO -1, MEANING NOWHERE, AND THE AMPHIBIOUS PATH PASSES
    // NOTHING. A failed landing still drowns exactly as it did: there is no
    // ground behind it to fall back to, and that is the rule the amphibious
    // doctrine was measured against.
    /**
     * Fight for a province.
     *
     * `attackers` is a COMPOSITION, not a headcount: once soldiers have kinds,
     * both sides of the comparison need to know what they are made of, and it
     * has to be both -- typed defence against untyped attack would quietly give
     * one half of every fight the good numbers.
     *
     * `survivors` comes back as the composition that is left, so the men who
     * walk into a captured province are the same kinds that took it.
     */
    bool resolveAssault(int attackerCid, int pid, const ForceComposition& attackers,
                        ForceComposition& survivors, int fallbackPid = -1);
    /** The old headcount form: raises line infantry, for callers that have no kinds. */
    bool resolveAssault(int attackerCid, int pid, int attackers, int& survivors,
                        int fallbackPid = -1);
    // Ownership plus every book that follows from it: conquest counters, the
    // pixel and index maps, minority drift, the loser's new claim and the
    // winner's spent one.
    void captureProvince(int newOwner, int pid, bool contested);
    // May `cid` take this province by standing on it? Own and allied ground
    // never changes hands, unclaimed land is colonised, and everything else
    // needs a war -- a rule that lived only in the player's move validator, so
    // a mod or a modified multiplayer client could annex a neutral by walking
    // into it.
    bool mayTakeProvince(int cid, int pid) const;
    /// Whether an army may enter at all -- see the note on the definition.
    bool mayEnterProvince(int cid, int pid) const;
    // Add troops to a province, merging into that country's stack if it
    // already has one. Two stacks with the same owner in one province is a
    // state the movement code cannot read: it moves a percentage of the FIRST
    // one and leaves the other standing.
    /**
     * Put soldiers in a province, merging with what is already there.
     *
     * Merges on (country, TYPE) -- see the definition. The default keeps every
     * existing caller correct: they were all adding line infantry, because
     * until now that is the only kind there was.
     */
    void addTroopsTo(int pid, int cid, int count, TroopType type = TROOP_LINE);
    // Province transfers between REAL countries (rebels excluded), counted for
    // the trainer's stagnation detector. Rebel churn is deliberately not
    // counted: a province flipping between a rebel and its parent every turn
    // is not strategic progress, and treating it as such is what kept dead
    // maps running for thousands of turns.
    void noteRealConquest(int newOwner, int prevOwner);
    long long realConquests() const { return m_realConquests; }
    void resetRealConquests() { m_realConquests = 0; }
    void processEconomy(int countryId);

    /**
     * The cascade that runs when a turn ends with the treasury short.
     *
     * Budgets, then ships, then troops, then unrest for whatever is still
     * unpaid. The order is by what each saves per thing lost, not by what
     * hurts least -- the reasoning, with the numbers, is on the definition.
     */
    void applyBankruptcyPenalties(int countryId, float shortfall,
                                  const CountryIncomeSnapshot& cs);
    void processPopulation();
    /** OD_POP_AUDIT: after every turn, assert what no turn may do to the
     *  population -- see Game_TurnLogic.cpp. Off, it is one branch. */
    void auditPopulation();
    std::unordered_map<int, long long> m_popAuditPrev;   ///< pid -> last turn's population
    long long m_popAuditPrevWorld = -1;
    int m_popAuditFailures = 0;
    int m_popAuditSurges = 0;
    std::unordered_map<int, long long> m_popAuditStart;  ///< pid -> population when the audit began
    std::string saveStateJson();
    void loadStateJson(const std::string& json);
    void loadStateJsonBody(const std::string& json);
};
