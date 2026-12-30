# Environment variables

Every `OD_*` variable the game, its tools and its tests read. Most are
not for players. Each one changes what the program does without changing the
program, so the default (unset) is the only configuration the suite and the bench measure.

`tools/check_env_vars.py` fails the suite when code reads a variable that is not listed
here, or when a listed one is no longer read. Add a row when you add a variable; delete
the row when you delete it. The purposes were written from the code around each read
in Dec 2026, so where one looks wrong, the code is right.

"Read at" is the first place the scan found, not the only one.

## Features

Change the game for players or a server. Prefer a world setting or a config key for anything a player should choose.

| Variable | Read at | What it does |
|---|---|---|
| `OD_ATROCITIES` | `src/Game_Loading.cpp:4496` | enable Atrocities world setting (bench override) |
| `OD_AUTOSELL_PCT` | `src/Game_Loading.cpp:4524` | goods auto-sell percent override |
| `OD_DOCTRINE_TENURE` | `src/Game_Policies.cpp:738` | doctrine tenure strength/price rule (off by default) |
| `OD_EVENTS` | `src/Game_AITrain.cpp:1304` | enable random events in the eval/bench loop |
| `OD_EXILE` | `src/Game_AITrain.cpp:425` | governments-in-exile worlds in training/eval |
| `OD_FOG` | `src/Game_AITrain.cpp:1324` | enable fog of war in eval/train (bench override) |
| `OD_GOODS` | `src/Game_Loading.cpp:4515` | enable goods economy (bench override) |
| `OD_GOODS_AUTOFLOW` | `src/Game_Loading.cpp:4519` | goods redistribution on/off (bench split) |
| `OD_HUNGER_GROWTH` | `src/Game_Policies.cpp:917` | hunger slows growth, default on (=0 for sweep arm) |
| `OD_INDOCTRINATION` | `src/Game_Assimilation.cpp:69` | enable indoctrination assimilation mechanic |
| `OD_MINORITY_WORST` | `src/Game_Policies.cpp:1292` | unrest uses worst minority instead of sum (off by default rule) |
| `OD_NATIONALISATION` | `src/Game_Nationalisation.cpp:43` | nationalisation mechanic, default on (=0 old world) |
| `OD_NO_MAP_AIR` | `src/Game_Loading.cpp:3839` | leave out map air forces (old behaviour) |
| `OD_PACIFICATION_REBATE` | `src/Game_Economy.cpp:1285` | off-by-default pacification rebate economics rule |
| `OD_PARTIES` | `src/Game_Parties.cpp:26` | enable political parties mechanic (off by default) |
| `OD_POLITICAL_CAPITAL` | `src/Game_Policies.cpp:609` | bank unused political room (off by default rule) |
| `OD_RAW_MARKET` | `src/Game_Loading.cpp:4523` | world raw market on/off in goods world |
| `OD_WELLFED_ROOM` | `src/Game_Policies.cpp:671` | well-fed countries get extra political room (off by default rule) |

## Networking

Timing and protocol overrides, for tests and for diagnosing a bad connection.

| Variable | Read at | What it does |
|---|---|---|
| `OD_NET_CLAIM_PROTOCOL` | `src/net/Session.cpp:39` | protocol version claimed in hello (one test) |
| `OD_NET_DEAD_SECONDS` | `src/net/Host.cpp:1439` | peer dead timeout (tests) |
| `OD_NET_KEEPALIVE_SECONDS` | `src/net/Session.cpp:24` | session keepalive interval (tests) |
| `OD_SESSION_RENEW_SECONDS` | `src/net/Host.cpp:839` | session descriptor renew interval (tests) |
| `OD_WS_NO_KEEPALIVE` | `src/net/WsNative.cpp:81` | act as old client without websocket keepalive (test) |
| `OD_WS_PING_MS` | `src/net/WsServer.cpp:96` | websocket server ping interval (tests) |

## Platform and graphics

Workarounds and overrides for one platform, driver or display.

| Variable | Read at | What it does |
|---|---|---|
| `OD_ACHIEVEMENT_KEYS` | `src/achievements/GrantVerify.cpp:54` | override baked achievement grant verification keys |
| `OD_AI_THREADS` | `src/ai/AISystem.cpp:13414` | override AI thread count (parallel vs serial A/B) |
| `OD_ANGLE_BACKEND` | `src/Game.cpp:589` | choose ANGLE backend (metal/gl); affects VSync frame cap |
| `OD_COMPACT_RASTER` | `src/Game_Loading.cpp:2744` | =0 loads full province image instead of compact raster (A/B / fallback) |
| `OD_DOS_FB_BPP` | `src/platform/dos/rcore_dos.c:817` | DOS: framebuffer bits per pixel |
| `OD_GL_SOFTWARE_TRIED` | `src/util/SoftwareGlRelaunch.cpp:119` | guard set by the game when relaunching with software GL |
| `OD_LAUNCHER` | `src/GameUpdates.cpp:404` | started by Unifico launcher: disable self-update |
| `OD_MAP_DIVISOR` | `src/map/RasterScale.cpp:15` | override map raster scale divisor |
| `OD_MAP_TEXCAP` | `src/renderer/MapRenderer.cpp:503` | override max map texture size (test reduced path) |
| `OD_RISCOS_MODE` | `src/platform/riscos/rcore_riscos.c:459` | RISC OS: force screen mode WxH |
| `OD_TOUCH_KEYBOARD` | `src/TouchKeyboard.cpp:122` | force on-screen touch keyboard on/off |
| `OD_VESA` | `src/platform/dos/rcore_dos.c:326` | DOS: force VESA mode WxH |

## Tooling

The screenshot tour, benchmarks, the tutorial walk, data directories and test harnesses.

| Variable | Read at | What it does |
|---|---|---|
| `OD_AGENT_OWNERS` | `src/Game_Agent.cpp:265` | agent protocol: send whole-map ownership each turn for a live viewer |
| `OD_AI_AIR_GRANT` | `src/ai/AirBrain.cpp:163` | test hook: grant every air research node |
| `OD_AI_TRACE` | `src/ai/AISystem.cpp:1856` | write every AI decision as JSONL for the visualiser |
| `OD_CLOUD` | `tools/globe_preview.cpp:97` | globe_preview cloud opacity |
| `OD_DATA_DIR` | `src/Game.cpp:1308` | use a separate data dir (account/config/saves) for a second instance |
| `OD_DEV_VIEW` | `src/DevLink.cpp:70` | dev-link: path of the editor's live view file to mirror |
| `OD_DEV_WATCH` | `src/DevLink.cpp:115` | dev-link: poll the view file faster while watching |
| `OD_DIALOG_PICK` | `src/Game_Comms.cpp:409` | campaign walk: preferred dialog option keys |
| `OD_DOS_FB_DUMP` | `src/platform/dos/rcore_dos.c:869` | DOS: dump framebuffer to a file (CI check) |
| `OD_DUMP_PROMPT` | `tests/advisor_test.cpp:63` | advisor_test: print prompt |
| `OD_DUMP_SNAPSHOT` | `tests/campaign_client.cpp:254` | campaign_client test: dump world snapshot |
| `OD_DUMP_TOOLS` | `tests/advisor_test.cpp:62` | advisor_test: print tools schema |
| `OD_ECLIPSE` | `tools/globe_preview.cpp:143` | globe_preview eclipse |
| `OD_EDITOR_BENCH` | `src/Game_Screenshots.cpp:1202` | screenshot tour editor district bench shot |
| `OD_EDITOR_BENCH_KEEP` | `src/MapEditor.cpp:1490` | map editor bench: keep output file |
| `OD_EDITOR_PROVINCE_SHOT` | `src/Game_Screenshots.cpp:1206` | screenshot tour editor province shot |
| `OD_EVAL_MAP` | `src/Game_AITrain.cpp:1198` | eval: every map of the run is this .odmap |
| `OD_EVAL_MODEL` | `src/Game_AITrain.cpp:1090` | eval: use this model file instead of data/ai/model.bin |
| `OD_EVENTS_PACK` | `src/Events.cpp:161` | load one random-events pack file instead of the shipped pack |
| `OD_EXILE_SEED` | `src/Game_AITrain.cpp:492` | exile worlds: seed conquests so countries start in exile |
| `OD_FORMAT_TEST_VERBOSE` | `tests/save_format_test.cpp:216` | save format test verbose |
| `OD_FUZZ_ITERS` | `tests/fuzz_parsers_test.cpp:236` | fuzz test iterations |
| `OD_FUZZ_SEED` | `tests/fuzz_parsers_test.cpp:237` | fuzz test seed |
| `OD_HISTORY_DEMO` | `src/Game_History.cpp:886` | history screen demo from a directory |
| `OD_I18N_AUDIT` | `src/i18n/Text.cpp:330` | write untranslated drawn strings to a path |
| `OD_I18N_FIT` | `src/i18n/Text.cpp:383` | write translations that overflow their box |
| `OD_I18N_FIT_MANIFEST` | `src/i18n/Text.cpp:408` | write fit-audit manifest for i18n_fit.py |
| `OD_LIVE_TOKEN` | `tests/net_connect_test.cpp:653` | live smoke test account token |
| `OD_LLM_TOOLS` | `src/Game_Server.cpp:889` | --check runs advisor tools for a country headlessly |
| `OD_LUNAR` | `tools/globe_preview.cpp:126` | globe_preview lunar eclipse setup |
| `OD_MENU_LEGACY` | `src/Game_MenuTheme.cpp:279` | menu theme: drop theme screens, draw legacy menus for comparison |
| `OD_MENU_PREVIEW` | `src/Game_MenuTheme.cpp:846` | draw one theme screen on the main menu |
| `OD_MONTH` | `tools/globe_preview.cpp:103` | globe_preview month |
| `OD_MOON` | `tools/globe_preview.cpp:96` | globe_preview moon |
| `OD_MOONSZ` | `tools/globe_preview.cpp:98` | globe_preview moon size |
| `OD_MORPH` | `tools/globe_preview.cpp:105` | globe_preview unroll frame |
| `OD_NIGHT_FLOOR` | `tools/globe_preview.cpp:89` | globe_preview night floor |
| `OD_OJH` | `src/Game_AITrain.cpp:1497` | print Objective Judge Horizon per-turn timing lines |
| `OD_OJH_NET` | `src/Game_TurnLogic.cpp:865` | OJH: report MP bytes per turn for N clients |
| `OD_OJH_VSYNC` | `src/Game_OjhFps.cpp:72` | OJH fps scenes keep VSync on |
| `OD_ORDERS_ALLZOOM` | `src/Game_Render.cpp:7833` | draw order cues at all zooms (for screenshots) |
| `OD_PAD_SDL_REQUIRE` | `tests/pad_sdl_test.cpp:72` | gamepad SDL test must not skip |
| `OD_REPLAY_DEMO` | `src/Game_BattleReplay.cpp:898` | battle replay demo: show picked battles without playing |
| `OD_REPLAY_DEMO_KIND` | `src/Game_BattleReplay.cpp:922` | recast demo battles as landing/paradrop/air |
| `OD_SAVE_INTERVAL` | `src/ai/AISystem.h:5186` | training checkpoint save interval seconds (default 60) |
| `OD_SCRIPT_COVER` | `src/Game_AITrain.cpp:3151` | campaign route walk: stop when the script outcome is decided |
| `OD_SEED_KINDS` | `src/Game_TurnLogic.cpp:640` | dev aid: seed mixed unit kinds on turn 1 |
| `OD_SHOT_CLAIMS_TAB` | `src/Game_Screenshots.cpp:1101` | screenshot tour claims tab |
| `OD_SHOT_DEAL_EXCHANGE` | `src/Game_Screenshots.cpp:1572` | screenshot tour deal with population exchange |
| `OD_SHOT_DEAL_PICK` | `src/Game_Screenshots.cpp:1573` | screenshot tour recipient chooser open |
| `OD_SHOT_DEAL_TAB` | `src/Game_Screenshots.cpp:1567` | screenshot tour deal tab |
| `OD_SHOT_DEAL_TO` | `src/Game_Screenshots.cpp:1570` | screenshot tour deal recipient ISO |
| `OD_SHOT_DIALOG` | `src/Game_Screenshots.cpp:1592` | screenshot tour open a dialog |
| `OD_SHOT_DIALOG_PAGE` | `src/Game_Screenshots.cpp:1596` | screenshot tour dialog page |
| `OD_SHOT_FX` | `src/Game_Mods.cpp:1788` | allow mod screen effects in screenshot tour |
| `OD_SHOT_GROUND` | `src/Game_Screenshots.cpp:1783` | screenshot tour ground panel (aa) |
| `OD_SHOT_ISO` | `src/Game_Screenshots.cpp:686` | screenshot tour: campaign player ISO |
| `OD_SHOT_MOD_PERMS` | `src/Game_Screenshots.cpp:1144` | screenshot tour mod permissions view |
| `OD_SHOT_MONUMENT_TAB` | `src/Game_Screenshots.cpp:2030` | screenshot tour monument tab |
| `OD_SHOT_ONLY` | `src/Game_Screenshots.cpp:558` | screenshot tour: only these shots |
| `OD_SHOT_PALETTE` | `src/Game_Screenshots.cpp:840` | screenshot tour colourblind palette |
| `OD_SHOT_PID` | `src/Game_Screenshots.cpp:1641` | screenshot tour province id (or fogged) |
| `OD_SHOT_POLICY_TAB` | `src/Game_Screenshots.cpp:1679` | screenshot tour policy tab |
| `OD_SHOT_PROFILE` | `src/Game_Screenshots.cpp:996` | screenshot tour: profile of another ISO |
| `OD_SHOT_RESEARCH_TAB` | `src/Game_Screenshots.cpp:1253` | screenshot tour research tree tab |
| `OD_SHOT_SIZE` | `src/Game_Screenshots.cpp:790` | screenshot tour window size |
| `OD_SHOT_TOUR` | `src/Config.cpp:354` | screenshot tour running: config is not saved |
| `OD_SHOT_ZOOM` | `src/Game_Screenshots.cpp:1589` | screenshot tour zoom |
| `OD_SPLASH_DATE` | `src/Game_Menus.cpp:375` | force splash date MM-DD to see occasions |
| `OD_SPLASH_WARMUP` | `src/Game_Weather.cpp:64` | seconds of menu weather to run before the first frame |
| `OD_SPY_TEST` | `src/Game_Spy.cpp:141` | launch one spy operation on turn 1 for headless check |
| `OD_STARS` | `tools/globe_preview.cpp:95` | globe_preview stars |
| `OD_SUNOFF` | `tools/globe_preview.cpp:79` | globe_preview sun offset |
| `OD_SUN_STRENGTH` | `tools/globe_preview.cpp:85` | globe_preview sun strength |
| `OD_TERMINATOR` | `tools/globe_preview.cpp:90` | globe_preview terminator softness |
| `OD_TOUCH_SDL_REQUIRE` | `tests/touch_sdl_test.cpp:77` | touch SDL test must not skip |
| `OD_UNLIT` | `tools/globe_preview.cpp:92` | globe_preview unlit globe |
| `OD_VERBOSE` | `tools/globe_preview.cpp:39` | globe_preview verbose raylib log |
| `OD_WALK_LANG` | `src/Game_TutorialWalk.cpp:54` | tutorial walk in another language |
| `OD_WALK_ONLY` | `src/Game_TutorialWalk.cpp:687` | tutorial walk only these routes |
| `OD_WORLD_SEED` | `src/Game_Loading.cpp:4549` | pin world seed for reproducible runs |

## Diagnostics

Print or dump something. None of these changes a decision.

| Variable | Read at | What it does |
|---|---|---|
| `OD_ACT_HIST` | `src/Game_AirMissions.cpp:553` | action histogram/dumps (19 read sites), registers exit dumps |
| `OD_ACT_HIST_CID` | `src/ai/AISystem.cpp:3857` | restrict OD_ACT_HIST to one country |
| `OD_ACT_HIST_FILE` | `src/ai/AISystem.cpp:16381` | write action histogram to a file (bench discards stdout) |
| `OD_ADJ_VERIFY` | `src/Game_Loading.cpp:2375` | verify fast adjacency against reference per-pixel scan |
| `OD_AIR_AUDIT` | `src/Game_Military.cpp:166` | audit air force state |
| `OD_AI_REL_STATS` | `src/ai/AISystem.cpp:3004` | report means of all relational features |
| `OD_AI_REL_TREASURY_STATS` | `src/ai/AISystem.cpp:2953` | report mean of the treasury feature |
| `OD_ATTACK_CAP_PROBE` | `src/ai/AISystem.cpp:8106` | count whether four-orders attack cap is reached |
| `OD_BOAT_TRACE` | `src/Game_TurnLogic.cpp:3396` | trace boat embark/disembark |
| `OD_CAMPAIGN_PROBE` | `src/ai/AISystem.cpp:4916` | campaign probe counters |
| `OD_CAMPAIGN_TRACE` | `src/Game_TurnLogic.cpp:3664` | trace AI campaigns |
| `OD_DECISION_HASH` | `src/ai/AISystem.cpp:4921` | print FNV hash of all AI decisions |
| `OD_DECL_TRACE` | `src/ai/AISystem.cpp:8397` | trace AI war declarations |
| `OD_DEC_TRACE` | `src/ai/AISystem.cpp:5108` | per country-turn decision trace |
| `OD_DET_TRACE` | `src/Game_TurnLogic.cpp:1141` | per-turn determinism hash trace |
| `OD_DEV_VIEW_DEBUG` | `src/DevLink.cpp:355` | dev-link shim prints what it is told once a second |
| `OD_DISBAND_TRACE` | `src/Game_TurnLogic.cpp:3589` | trace disband orders |
| `OD_DISCLOSE_STATS` | `src/Game_Policies.cpp:4356` | print disclosure statistics |
| `OD_DISCORD_TRACE` | `src/Game_ChatPlays.cpp:331` | trace Discord chat-plays messages |
| `OD_DISCRIM` | `src/ai/AISystem.cpp:14763` | log scorer discrimination vs taken action |
| `OD_DISTRICT_DEBUG` | `src/Game_Policies.cpp:4277` | debug AI district budgeting |
| `OD_DNAME_DEBUG` | `src/Game_Policies.cpp:3186` | debug district naming |
| `OD_DOS_TRACE` | `main.cpp:48` | DOS build: leave a mark that main() was reached (CI sets it) |
| `OD_DPI_PROBE` | `src/Game.cpp:1636` | print DPI/window scale probe values |
| `OD_DYN_DIAG` | `src/ai/AISystem.cpp:12121` | dynamics model action-gain diagnostics |
| `OD_ECON_TRACE` | `src/Game_TurnLogic.cpp:2871` | per-turn ledger for one country id |
| `OD_EXILE_TRACE` | `src/Game_Exile.cpp:130` | trace governments-in-exile events |
| `OD_F24` | `src/ai/AISystem.cpp:3225` | district rebellion factor probe |
| `OD_FDYN_DUMP` | `src/ai/AISystem.cpp:12436` | dump transition tuples for offline planner check |
| `OD_FEATDUMP` | `src/ai/AISystem.cpp:3547` | dump features to a file for delta analysis |
| `OD_FEATDUMP_TAG` | `src/ai/AISystem.cpp:3553` | tag for OD_FEATDUMP rows |
| `OD_FEATSTAT` | `src/ai/AISystem.cpp:3574` | feature variance statistics |
| `OD_FEAT_DUMP` | `src/ai/AISystem.cpp:5120` | dump features turns 1-3 |
| `OD_FOG_DUMP` | `src/Game_Fog.cpp:490` | write fog memory as loaded to a path (round-trip check) |
| `OD_GOODS_RESIDUAL` | `src/Game_Economy.cpp:484` | trace goods trade residuals (friendly/non-friendly) |
| `OD_GRADIENT_FULL` | `src/Game_Loading.cpp:1562` | force full political gradient rebuild (verification) |
| `OD_GRADIENT_VERIFY` | `src/Game_Loading.cpp:1563` | build gradient both ways and abort on any difference |
| `OD_HIST_SCORE` | `src/Game_AITrain.cpp:1543` | score emergent 1939 play against WW2 checkpoints |
| `OD_LANDING_PROBE` | `src/ai/AISystem.cpp:10514` | count landing candidates before filters |
| `OD_LOSTTO` | `src/Game_AITrain.cpp:1570` | eval: record who each country lost land to |
| `OD_MAP_PROBE` | `src/Game_OjhFps.cpp:116` | fingerprint map layers and per-pixel tables (compact vs full raster A/B) |
| `OD_MOD_AUDIO_DEBUG` | `src/Game_Mods.cpp:1906` | report mod audio bus state |
| `OD_MOD_FX_DEBUG` | `src/Game_Mods.cpp:1806` | report which link of a mod screen effect is broken |
| `OD_MP_COUNTRY` | `src/Game_Multiplayer.cpp:1489` | seat the host's own player as this country id before a hosted test game starts |
| `OD_MP_HOST` | `src/Game_Multiplayer.cpp:1482` | start a hosted game automatically from the lobby after a short delay (local and cross-play tests) |
| `OD_MP_WAIT` | `src/Game_Multiplayer.cpp:1495` | with `OD_MP_HOST`, wait until one non-host peer has claimed a country before the countdown |
| `OD_MONEY_LEDGER` | `src/ai/MoneyLedger.h:102` | record per-country money ledger |
| `OD_MONUMENT_REFLEX` | `src/ai/AISystem.cpp:16075` | =2 adds per-event monument reflex trace (journal 435) |
| `OD_NAVY_SPLIT` | `src/ai/AISystem.cpp:4912` | navy split counters |
| `OD_NAV_AUDIT` | `src/Game_TurnLogic.cpp:8272` | audit naval raster/sea data |
| `OD_NAV_STATS` | `src/Game_TurnLogic.cpp:1075` | naval stats every 20 turns |
| `OD_ORDERLOG` | `src/Game_TurnLogic.cpp:1068` | log orders every 10 turns |
| `OD_PERS_DIAG` | `src/ai/AISystem.cpp:581` | personality diagnostics |
| `OD_POINTER_PROBE` | `src/Game.cpp:3565` | log pointer/mouse coordinate probe |
| `OD_POLICY_HIST` | `src/ai/AISystem.cpp:3930` | policy choice histogram |
| `OD_POP_AUDIT` | `src/Game_AITrain.cpp:1626` | audit population invariants after every turn |
| `OD_POP_DIAG` | `src/ai/AISystem.cpp:5435` | population action diagnostics |
| `OD_PROBE_RELEASE` | `src/Game_AITrain.cpp:151` | report how much of the world could be released and why not |
| `OD_QCALIB` | `src/ai/AISystem.cpp:14762` | log realized return vs value head and Q |
| `OD_RCAP` | `src/Game_TurnLogic.cpp:1067` | dump research capacity every 40 turns |
| `OD_REATTACK` | `src/ai/AISystem.cpp:8273` | count re-attacks of the same from->to pair |
| `OD_REBLOC` | `src/Game_AITrain.cpp:1520` | eval: record where reconquered land sits (rebellion location buckets) |
| `OD_REBLOC_WINDOW` | `src/Game_AITrain.cpp:1521` | window in turns for OD_REBLOC (default 20) |
| `OD_REL_DUMP` | `src/ai/AISystem.cpp:3036` | dump relational features turns 1-3 |
| `OD_RESEARCH_PROBE` | `src/Game_Research.cpp:121` | research counters only |
| `OD_ROBUST_DIAG` | `src/ai/AISystem.cpp:660` | assault robustness veto diagnostics |
| `OD_SEARCH_DIAG` | `src/ai/AISystem.cpp:1412` | search diagnostics |
| `OD_SEAT_TRACE` | `src/ai/AISystem.cpp:17004` | bench seat raw province counts trace |
| `OD_SPY_TRACE` | `src/Game_Spy.cpp:190` | trace spy operations |
| `OD_STANCE_DIAG` | `src/ai/AISystem.cpp:4316` | per-decision stance logits |
| `OD_SURR_DIAG` | `src/Game_Llm.cpp:2237` | surrogate lean density probe (journal 551/552) |
| `OD_TIME_PIXELS` | `src/Game_Sheet.cpp:288` | time sheet pixel painting |
| `OD_TRAIN_CURVE` | `src/ai/AISystem.cpp:14761` | log training curve (forces single-threaded update) |
| `OD_TRAIN_PROBE` | `src/ai/AISystem.cpp:4106` | count whether scripted variant mix is reachable in training |
| `OD_TYPE_INVARIANT` | `src/Game_TurnLogic.cpp:7082` | check all-line fights untouched by unit kinds |
| `OD_UNREST_TRACE` | `src/Game_Policies.cpp:1496` | print unrest terms for one country id each turn |
| `OD_UPDATE_TRACE` | `src/ai/AISystem.cpp:14760` | trace training updates (forces single-threaded) |
| `OD_WARLIFE` | `src/ai/AISystem.cpp:16904` | war length census |
| `OD_WARLIFE_CID` | `src/ai/AISystem.cpp:16917` | restrict war census to one country |
| `OD_WARLIFE_FILE` | `src/ai/AISystem.cpp:17185` | write war census to a file |
| `OD_WARMASK_PROBE` | `src/ai/AISystem.cpp:3895` | war mask probe counters |
| `OD_WAR_BAR_PROBE` | `src/ai/AISystem.cpp:6130` | would OD_WAR_BAR_RESEARCH change any war decision (counters) |
| `OD_WIDTH_PAIR` | `src/Game_TurnLogic.cpp:7336` | pair-scoped combat width counters for two countries |

## AI experiments

A/B switches from the AI loop (docs/ai/LOOP.md). Unset is the shipped AI; each one set is a different AI the bench does not measure by default. Delete one when its experiment is closed.

| Variable | Read at | What it does |
|---|---|---|
| `OD_ABLATE` | `src/ai/AISystem.cpp:3836` | skip named AI reflexes for a bench arm |
| `OD_AI_ADAPT` | `src/ai/AISystem.cpp:106` | AI adapts war bar to a warlike human player |
| `OD_AI_AIR` | `src/ai/AirBrain.cpp:65` | enable the (untrained) AI air brain |
| `OD_AI_AIRBORNE` | `src/ai/AISystem.cpp:17239` | AI paratrooper rule (default on; =0 off) |
| `OD_AI_DISCLOSE_OFF` | `src/Game_TurnLogic.cpp:1214` | turn off AI disclosure reflex |
| `OD_AI_DISTRICTS_OFF` | `src/Game_TurnLogic.cpp:1212` | turn off AI district reflex |
| `OD_AI_DLAW_OFF` | `src/Game_TurnLogic.cpp:1217` | turn off AI district laws reflex |
| `OD_AI_FOG_TREASURY_OFF` | `src/ai/AISystem.cpp:2868` | restore perfect treasury info to the AI (control arm) |
| `OD_AI_FOG_WEARINESS_OFF` | `src/ai/AISystem.cpp:2975` | restore perfect weariness info to the AI |
| `OD_AI_MONUMENT_TECH` | `src/ai/AISystem.cpp:17290` | AI monument research rule (default on; =0 off) |
| `OD_AI_FORMATIONS_TECH` | `src/ai/AISystem.cpp` | AI researches the troop-kind nodes: default (=2) only while its campaign army fills the front; =1 whenever at war (cost rating); =0 off |
| `OD_AI_ARMOUR_PROGRAMME` | `src/ai/AISystem.cpp` | AI levies are armour while a campaign's gathered armour would not carry its target (default on; =0 off) |
| `OD_AI_ARMOUR_MASS` | `src/ai/AISystem.cpp` | AI keeps armour out of mixed moves and gathers it at the campaign staging province (default on; =0 off) |
| `OD_AI_BUFFERED_SINK` | `src/Game_TurnLogic.cpp` | Diagnostic: hold each AI country's orders until it has decided, then apply them; must play exactly as without it (groundwork for parallel decisions) |
| `OD_AI_ORDER_TRACE` | `src/Game_TurnLogic.cpp` | Diagnostic: print every order each AI country issues, byte-encoded, in issue order (`[ORD]` lines) |
| `OD_AI_SIMULTANEOUS` | `src/Game_TurnLogic.cpp` | Experimental: every country runs its economy and decides from the same world before any of it resolves; orders applied in id order (single-threaded groundwork for parallel decisions) |
| `OD_AI_SIMUL_CLAIMS_OFF` | `src/Game_TurnLogic.cpp` | With `OD_AI_SIMULTANEOUS`: skip the claims board, so each country decides its war target blind of the others (A/B against the default) |
| `OD_AI_SIMUL_ORDER` | `src/Game_TurnLogic.cpp` | With `OD_AI_SIMULTANEOUS`: `reverse` decides in the opposite order (orders still apply in the usual order). A run that differs from the forward one has decisions sharing state, which threads would race on |
| `OD_AI_SIMUL_THREADS` | `src/Game_TurnLogic.cpp` | With `OD_AI_SIMULTANEOUS`: decide on N threads. **Development only.** ThreadSanitizer-clean on the runs so far and byte-identical to one thread, but population actions and a few other executors are not yet audited (see `docs/ai/REWORK_PLAN.md`, Toward threads). Ignored under fog, the surrogate advisor, learning, the probes a decision reads back (`OD_ACT_HIST`, the reattack and war-bar probes), and in the browser build |
| `OD_AI_SIMUL_TIME` | `src/Game_TurnLogic.cpp` | With `OD_AI_SIMULTANEOUS`: print `[SIMTIME]` per turn -- milliseconds spent deciding (the part threads can split), deciders, threads |
| `OD_AI_SPEARHEAD` | `src/ai/AISystem.cpp` | AI sends armour alone where it carries the attack, so it can exploit (default on; =0 off) |
| `OD_AI_PACIFY_BAR` | `src/Game_Policies.cpp:5189` | move AI pacification unrest bar without rebuild |
| `OD_AI_PACIFY_GROSS` | `src/Game_Policies.cpp:5209` | AI pays pacification from gross income (off until measured) |
| `OD_AI_PACIFY_OFF` | `src/Game_Policies.cpp:5176` | turn off AI pacification spending branch for comparison |
| `OD_AI_PERSONALITIES` | `src/ai/AISystem.cpp:71` | per-country AI personality shifting the war bar |
| `OD_AI_PILEON_CAP` | `src/ai/AISystem.cpp:5847` | refuse opportunistic war on country fighting N others (default 2; 0 off) |
| `OD_AI_POP_ACTIONS` | `src/ai/AISystem.cpp:5446` | ungate population actions for fine-tunes from older models |
| `OD_AI_RECRUIT_CAP` | `src/Game_TurnLogic.cpp:3424` | AI bound by player's recruit ceiling (off by default) |
| `OD_AI_REL_ABLATE_FEATURE` | `src/ai/AISystem.cpp:2764` | ablate one relational feature |
| `OD_AI_REL_ABLATE_MODE` | `src/ai/AISystem.cpp:2801` | =rotate permutes the ablated feature across candidates |
| `OD_AI_REL_ABLATE_TREASURY` | `src/ai/AISystem.cpp:2900` | ablate the treasury relational feature |
| `OD_AI_REL_ABLATE_VALUE` | `src/ai/AISystem.cpp:2766` | value to pin the ablated relational feature to |
| `OD_AI_REL_ABLATE_WHERE` | `src/ai/AISystem.cpp:2943` | which reads the treasury ablation destroys |
| `OD_AI_SURROGATE` | `src/Game_Llm.cpp:2155` | apply LLM surrogate-advisor leans to AI decisions |
| `OD_ANCHOR_K` | `src/ai/AISystem.h:1969` | training anchor regularisation weight (0 off) |
| `OD_ANCHOR_MODEL` | `src/Game_AITrain.cpp:558` | training: anchor to a fixed opponent model file |
| `OD_ATTACK_MAX_COMMIT` | `src/ai/AISystem.cpp:8099` | max share of a garrison sent (default 0.85) |
| `OD_ATTACK_ORDERS` | `src/ai/AISystem.cpp:8127` | AI attack orders per turn cap |
| `OD_ATTACK_SAFETY` | `src/ai/AISystem.cpp:8098` | odds an attack prong is sized to clear (default 1.25) |
| `OD_ATTACK_WARMUP` | `src/ai/AISystem.h:3796` | training attack head warmup updates |
| `OD_AUSTERITY_CASH` | `src/ai/AISystem.cpp:17656` | cash floor for research austerity (default 20) |
| `OD_AUSTERITY_RESEARCH_LAST` | `src/ai/AISystem.cpp:9061` | austerity cuts research last (default on) |
| `OD_BC_FROM_SCRIPT` | `src/ai/AISystem.cpp:14943` | behaviour cloning from scripted rung |
| `OD_BC_MODULES` | `src/ai/AISystem.cpp:14928` | which modules get behaviour cloning |
| `OD_BC_OBSERVE` | `src/ai/AISystem.cpp:14769` | behaviour cloning observe mode |
| `OD_BIG_PROVINCES` | `src/Game_TurnLogic.cpp:3646` | AI second campaign only for countries with N provinces |
| `OD_CALL_REFLEX` | `src/ai/AISystem.cpp:9341` | AI calls allies into wars (off; user decision) |
| `OD_CALM_GATE` | `src/ai/AISystem.cpp:7313` | calm gate on AI politics (bench cannot resolve) |
| `OD_CAMPAIGNS` | `src/ai/AISystem.cpp:9727` | AI twelve-turn campaigns (default on; =0 off) |
| `OD_CAMPAIGN_DEADLINE` | `src/ai/AISystem.cpp:9902` | campaign deadline turns |
| `OD_CAMPAIGN_HOMEFIRST` | `src/ai/AISystem.cpp:7736` | campaign defends home first |
| `OD_CAMPAIGN_MAX` | `src/Game_TurnLogic.cpp:3648` | AI max open campaigns (default 1) |
| `OD_CAMPAIGN_MIN_VICTIM` | `src/ai/AISystem.cpp:9837` | min victim gate for campaigns (default 1 = off) |
| `OD_CAMPAIGN_PROJECT` | `src/ai/AISystem.cpp:9860` | exact lookahead for campaigns (off) |
| `OD_CAMPAIGN_SHARE` | `src/ai/AISystem.cpp:9899` | army share committed to a campaign |
| `OD_CEASEFIRE_CREDIT` | `src/ai/AISystem.cpp:14785` | ceasefire credit term in experience (=0 removes) |
| `OD_CEASEFIRE_STALL` | `src/ai/AISystem.cpp:11918` | accept costless peace in stalled wars after N turns |
| `OD_CEASEFIRE_WINNING` | `src/ai/AISystem.cpp:11880` | refuse repeat costless ceasefire asks while winning |
| `OD_COALITION_BAR` | `src/ai/AISystem.cpp:5979` | coalition-size bar on AI war declarations |
| `OD_COLONIZE` | `src/ai/AISystem.cpp:9681` | AI colonize reflex into unclaimed land (default on; =0 off) |
| `OD_CRASH_CUTS` | `src/ai/AISystem.cpp:9067` | crash cut reflex parameter |
| `OD_DEPTH_MAX` | `src/Game_TurnLogic.cpp:7291` | combat depth reward cap override |
| `OD_DEPTH_SLOPE` | `src/Game_TurnLogic.cpp:7290` | combat depth reward slope override (journal 524 knob) |
| `OD_DIPLO_CEASEFIRE_TRUNK` | `src/ai/AISystem.cpp:14780` | ceasefire trunk gradient scale |
| `OD_DIPLO_PACT_WEIGHT` | `src/ai/AISystem.cpp:14794` | weight of pact reward in diplomacy reward |
| `OD_DIPLO_TRUNK_GRAD` | `src/ai/AISystem.cpp:14774` | diplomacy head trunk gradient scale (1.0 default) |
| `OD_DOCTRINE_CASH` | `src/ai/AISystem.cpp:16764` | cash floor for doctrine reflex (default 50) |
| `OD_DOCTRINE_REFLEX` | `src/ai/AISystem.cpp:16754` | AI doctrine reflex mode (default 3) |
| `OD_FEAT_EFFARMY` | `src/ai/AISystem.cpp:3199` | effective-army feature clamp (for a retrain) |
| `OD_FEAT_RESCALE` | `src/ai/AISystem.cpp:3138` | rescale policy input features (for a retrain) |
| `OD_FEAT_WARAGE` | `src/ai/AISystem.cpp:3389` | write war-age features (payoff needs retrain) |
| `OD_FOCUS_BRANCH` | `src/ai/AISystem.cpp:6970` | force AI research focus branch |
| `OD_FOG_AI_TRUTH` | `src/Game_Fog.cpp:587` | AI sees the truth instead of the fog lens |
| `OD_GUARANTOR_BAR` | `src/ai/AISystem.cpp:6002` | force guarantor bar on all rungs |
| `OD_GUARANTOR_BY` | `src/ai/AISystem.cpp:6008` | =army compares armies instead of provinces |
| `OD_GUARANTOR_CLAIMED` | `src/ai/AISystem.cpp:6007` | apply guarantor bar to claimed wars too |
| `OD_HIST_ONLY` | `src/Game_AITrain.cpp:324` | training: every map is 1939 (Workstream H) |
| `OD_HIST_REWARD` | `src/Game_AITrain.cpp:619` | training: reward matching WW2 course on 1939 (Workstream H) |
| `OD_INDUSTRY_CADENCE` | `src/ai/AISystem.cpp:16592` | turns between industry reflex buys (default 4) |
| `OD_INDUSTRY_REFLEX` | `src/ai/AISystem.cpp:16589` | AI industry investment reflex |
| `OD_LANDING_PICK` | `src/ai/AISystem.cpp:10682` | landing picks weakest target |
| `OD_LEAGUE_EXPLOIT` | `src/ai/AISystem.cpp:14869` | league exploiter cap in training opponent draw |
| `OD_LEAGUE_FIX` | `src/ai/AISystem.cpp:14879` | league draw fix/cap (off = journals 366-368 behaviour) |
| `OD_LEGNECK` | `src/Game_TurnLogic.cpp:8164` | boat routing neck length constant (default 16) |
| `OD_LINEAR_TRUNK` | `src/ai/AISystem.cpp:624` | linear instead of tanh trunk output (workstream E retrain) |
| `OD_LLM_INTENT_W` | `src/ai/AISystem.cpp:1409` | weight of LLM/surrogate intent lean |
| `OD_LOSS_AVERSION` | `src/ai/AISystem.cpp:14862` | asymmetric land-loss term in reward (1.0 = shipped) |
| `OD_LR_SCALE` | `src/ai/AISystem.h:3476` | training learning-rate scale |
| `OD_MAX_WARS` | `src/ai/AISystem.cpp:5907` | override AI max concurrent wars |
| `OD_MCTS_CPUCT` | `src/ai/AISystem.cpp:1514` | override MCTS c_puct |
| `OD_MCTS_SIMS` | `src/ai/AISystem.cpp:1503` | override MCTS simulations |
| `OD_MONUMENT_BUFFER` | `src/ai/AISystem.cpp:17441` | room to spare before building a monument (default 3) |
| `OD_MONUMENT_PATIENCE` | `src/ai/AISystem.cpp:17439` | turns a monument condition must persist (default 5) |
| `OD_MONUMENT_REACTIVATE` | `src/ai/AISystem.cpp:17508` | AI reactivates idle monuments (default on) |
| `OD_MONUMENT_UPGRADE` | `src/ai/AISystem.cpp:17551` | AI upgrades monuments (off) |
| `OD_NAVAL_CADENCE` | `src/ai/AISystem.cpp:16553` | turns between naval reflex buys (default 8) |
| `OD_NAVAL_LAND_NBR` | `src/ai/AISystem.cpp:6572` | naval war mask targets land neighbours (backlog 202) |
| `OD_NAVAL_LAND_NBR_CID` | `src/ai/AISystem.cpp:6590` | which countries get the wider naval mask (backlog 204) |
| `OD_NAVAL_REFLEX` | `src/ai/AISystem.cpp:16550` | AI naval build reflex |
| `OD_NAVSEAS` | `src/Game_TurnLogic.cpp:8254` | =links: alternate sea segmentation for boat routing (over-fragments) |
| `OD_NAVY_BIAS` | `src/ai/AISystem.cpp:14885` | logit bias on navy actions |
| `OD_NO_CAPITULATION` | `src/ai/AISystem.cpp:9587` | disable AI capitulation rule |
| `OD_N_STEP` | `src/ai/AISystem.h:4245` | training n-step return horizon |
| `OD_OPENING_TURNS` | `src/ai/AISystem.cpp:14811` | opening war-bias turns |
| `OD_PACFACTOR_OFF` | `src/Game_Policies.cpp:3130` | neutralise pacification factor (A/B arm) |
| `OD_PACIFY_REFLEX` | `src/ai/AISystem.cpp:9909` | AI pacify reflex |
| `OD_PAC_COOLDOWN` | `src/ai/AISystem.cpp:7139` | turns before AI re-raises pacification after insolvency (default 0) |
| `OD_PEACE_EFFECTIVE` | `src/ai/AISystem.cpp:6509` | clamp peace comparison at saturation (journal 491) |
| `OD_PEACE_REFLEX` | `src/ai/AISystem.cpp:9624` | AI white-peace reflex for side wars (off: measured worse) |
| `OD_PERS_FORCE` | `src/ai/AISystem.cpp:3451` | force personality traits |
| `OD_PERS_TEACH` | `src/ai/AISystem.cpp:87` | training-only trait-conditional teacher for personalities |
| `OD_PLAN_HORIZON` | `src/ai/AISystem.h:2060` | AI income projection horizon |
| `OD_PLAY_EPS` | `src/ai/AISystem.cpp:3647` | bench override of play epsilon |
| `OD_PLAY_TEMP` | `src/ai/AISystem.cpp:3636` | bench override of play sampling temperature |
| `OD_POP_BIAS` | `src/ai/AISystem.cpp:4413` | logit bias on population actions (bench/test) |
| `OD_PPO_ENTROPY` | `src/ai/AISystem.h:4272` | PPO entropy coefficient |
| `OD_PPO_ENTROPY_HEADS` | `src/ai/AISystem.cpp:14823` | PPO entropy bonus per head |
| `OD_Q_WARMUP` | `src/ai/AISystem.h:3800` | training Q head warmup updates |
| `OD_REATTACK_COOLDOWN` | `src/ai/AISystem.cpp:8191` | cooldown on re-attacking the same pair |
| `OD_REATTACK_REPULSE` | `src/ai/AISystem.cpp:8205` | re-attack cooldown only after a repulse |
| `OD_RECRUIT_MASK` | `src/ai/AISystem.cpp:6334` | mask recruit when no province can yield 1000 men |
| `OD_RECRUIT_MUN_CLAMP` | `src/ai/AISystem.cpp:7895` | clamp AI recruit order to munitions stockpile (default on) |
| `OD_RECRUIT_PICK` | `src/ai/AISystem.cpp:7816` | pick recruit province by manpower (neither on) |
| `OD_RECRUIT_SHARE` | `src/ai/AISystem.cpp:7860` | AI recruit manpower share (default 0.20) |
| `OD_REINF_FALLBACK` | `src/ai/AISystem.cpp:8724` | reinforcement fallback source path |
| `OD_REINF_GUARD` | `src/ai/AISystem.cpp:8686` | reinforcement source guard |
| `OD_REINF_SIZED` | `src/ai/AISystem.cpp:8772` | size reinforcement to the deficit (off) |
| `OD_RESEARCH_AUSTERITY` | `src/ai/AISystem.cpp:17647` | AI research austerity rule |
| `OD_RESEARCH_BAR` | `src/ai/AISystem.cpp:5324` | AI research funding offer bar (default 0.45) |
| `OD_RESEARCH_CAP` | `src/ai/AISystem.cpp:6931` | AI research allocation ceiling (default 0.5) |
| `OD_RESEARCH_FOCUS` | `src/ai/AISystem.cpp:7044` | research focus action bug fix (off: costs frozen models; ship with retrain) |
| `OD_RESEARCH_FORK_LAST` | `src/Game_Research.cpp:286` | research fork tie-break rule (backlog 100 / journal 515) |
| `OD_RESEARCH_MUTEX_FIX` | `src/Game_Research.cpp:81` | =0 restores old research mutex rule (on since journal 382) |
| `OD_RGROUPS_OFF` | `src/Game_Research.cpp:253` | turn off AI research groups (control arm) |
| `OD_SEARCH_DEPTH` | `src/ai/AISystem.cpp:3665` | override lookahead depth (search ships off) |
| `OD_SEARCH_LATENT` | `src/ai/AISystem.cpp:1686` | force old latent search path for A/B |
| `OD_SEARCH_RELBLEND` | `src/ai/AISystem.cpp:1398` | search score relative blend factor |
| `OD_SEAT_SCRIPTED` | `src/Game_AITrain.cpp:1383` | bench: the seat also plays the scripted rung |
| `OD_SECOND_FRONT_BAR` | `src/ai/AISystem.h:1245` | AI second-front war bar override |
| `OD_SIEGE_FORT` | `src/ai/AISystem.cpp:9949` | siege reflex buys forts (default on) |
| `OD_SIEGE_REFLEX` | `src/ai/AISystem.cpp:9936` | force siege reflex on/off for measurement |
| `OD_SIEGE_SHARE` | `src/ai/AISystem.cpp:9297` | besieged threshold share of army (default 0.25) |
| `OD_STAGNATION_TURNS` | `src/Game_AITrain.cpp:538` | training: turns without conquest before a map is cut (default 400) |
| `OD_STANCE_FORCE` | `src/ai/AISystem.cpp:4299` | force a fixed AI stance for measurement |
| `OD_TARGET_WARMUP` | `src/ai/AISystem.h:3792` | training target head warmup updates |
| `OD_THREAT_POWER` | `src/ai/AISystem.cpp:8844` | threat-power rule for reinforcements |
| `OD_TRAIN_SCRIPTED_SHARE` | `src/Game_AITrain.cpp:587` | training: fraction of countries playing the scripted rung |
| `OD_TRAIN_UNCLAIMED` | `src/Game_AITrain.cpp:440` | training: scatter unclaimed/blocked land (=0 off) |
| `OD_TROOP_KINDS` | `src/ai/AISystem.cpp:9452` | AI recruits the other troop kinds, sized to the fight (default on; =0 line infantry only) |
| `OD_TRUNK_RESCALE` | `src/ai/AISystem.cpp:15899` | shrink trunk pre-activations in memory to de-saturate |
| `OD_UNCLAIMED_BAR` | `src/ai/AISystem.h:1223` | scale AI unclaimed-war aggression bar |
| `OD_UNREST_UNIT_OLD` | `src/Game.h:5702` | restore old unrest-unit mismatch for A/B (refuted arm: 121 vs 72) |
| `OD_VALUE_MC` | `src/ai/AISystem.cpp:14916` | Monte-Carlo value blend weight |
| `OD_VCALIB_EPS` | `src/ai/AISystem.cpp:3620` | training exploration epsilon for value calibration |
| `OD_VCALIB_TEMP` | `src/ai/AISystem.cpp:3624` | training temperature for value calibration |
| `OD_WAR_BAR_RESEARCH` | `src/ai/AISystem.cpp:6158` | research modifiers move the AI war bar (journal 373) |
| `OD_WAR_BIAS` | `src/ai/AISystem.cpp:14901` | per-action logit bias on war head |
| `OD_WAR_STAGE_BIAS` | `src/ai/AISystem.cpp:14909` | logit bias on war stage action (journal 11 sweep) |
| `OD_WEARY_BLOCK` | `src/ai/AISystem.cpp:5918` | war-weariness level blocking new wars |

## Removed in Dec 2026

AI experiments that were off and measured as losses, and switches whose only use
was to put back an old rule or a fixed bug. The reasoning stays as a comment where each one was read. Removing them changed no
decision: the AI decision hash (`OD_DECISION_HASH=1`) was identical before and after.

| Variable | Result |
|---|---|
| `OD_SUPPLY_MARGIN`, `OD_SUPPLY_GATE` | supply in the attack margin did not pay (journals 443-444) |
| `OD_STALL_SUE` | forced ceasefire after a stalled war: RED (journal 564) |
| `OD_REINFORCE_GATE`, `OD_BOMBARD_GATE` | masking no-op actions measured worse (journal 52) |
| `OD_NO_OPP_UNDER_SIEGE`, `OD_SIEGE_MULT` | refusing opportunistic wars while besieged: -94 rating |
| `OD_CAMPAIGN_GUNS` | shell the campaign target first: N24 265 -> 234 (journal 66) |
| `OD_CAMPAIGN_RECALL` | abandon a campaign when home is threatened: mean 229 -> 215 |
| `OD_LOSS_FREEZE` | freeze doctrine upkeep after a loss: -71.7 rung rating (journal 428) |
| `OD_WITHDRAW_REFLEX`, `_ROUNDS`, `_GRIND` | withdraw from losing battles: a loss on both models (journal 46) |
| `OD_PEACE_WARS`, `OD_PEACE_BAR` | gates on the peace reflex: five narrowings, five losses (journal 225) |
| `OD_WIDTH_MARGIN` | width-capped assault score: -15 mean once depth paid for the reserve (journal 43a) |
| `OD_CAMPAIGN_ECON` | a campaign chooses where factories go: mean 229 -> 189 |
| `OD_CAMPAIGN_LABS` | a campaign holds research: 349/96/74 -> 274/87/29 at 400 turns |
| `OD_CAMPAIGN_DEFENSIVE` | campaigns while threatened at home: -31.4, same sign as an earlier -53 |
| `OD_THREAT_POWER_RECRUIT` | power-ranked recruiting: 41 rating worse than reinforcement-only |
| `OD_SIEGE_RESEARCH` | restored the besieged research cut that shipping removed (+71/+42, journal 239) |
| `OD_CALL_PICK=army` | restored asking the biggest ally every turn, which halved the answer rate |
| `OD_SCRIPT_DECLARE_FIX`, `OD_SCRIPT_LOOM_FIX` | `=0` restored a scripted-rung bug fixed by decision on 2026-09-04 |
| `OD_ALLOC_PLAN` | `=0` restored the old goods rule, under which every factory made consumer goods |
