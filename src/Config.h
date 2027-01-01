#pragma once
#include "i18n/Region.h"
#include <string>
#include <vector>
#include "Keybinds.h"

struct Color;

/**
 * The account service this build was compiled against, or "" if none.
 *
 * Defined in Config.cpp, which is where OD_ACCOUNT_ISSUER is visible -- and a
 * function rather than the macro itself so every reader gets the same value
 * whether or not its translation unit was built with the definition.
 */
const std::string& bakedAccountIssuer();
const std::string& bakedDiscordAppId();

struct Config {
    float flySpeed = 2.0f;
    float maxZoom = 5.0f;
    /// How much bigger the whole interface is drawn. 1.0 is the layout the
    /// game was written against; odUi applies it in one place and getMouse()
    /// divides the pointer back down, so no screen knows it exists.
    /// Composed with the platform's own minimum on Android rather than
    /// replacing it -- a phone that needs 1.2x to be legible still gets it.
    float uiScale = 1.0f;
    /// Which colour-blind palette to paint meaning in.
    /// 0 off, 1 deuteranopia, 2 protanopia, 3 tritanopia -- odPalette::Mode.
    /// See src/Palette.h and tools/check_palette.py.
    int colourBlindMode = 0;
    /// Settings -> Accessibility. All off by default; see ACCESSIBILITY.md and
    /// src/Theme.h (high contrast) and src/Access.h (the rest).
    bool highContrast = false;
    /// Country colours on the map lifted toward full brightness. High
    /// contrast implies it; see odTheme::countryColour.
    bool brightCountries = false;
    bool reduceMotion = false;
    /// How destructive buttons confirm: 0 off, 1 hold, 2 a second click.
    /// See src/Access.h. Migrated from the old bool "holdToConfirm".
    int  confirmMode = 0;
    bool longMessages = false;
    bool soundCues = false;
    /// Order wheels and the army-move keybind: false holds (press, aim, release),
    /// true clicks (tap to open/arm, click to confirm). Settings -> Controls.
    bool wheelClickMode = false;
    /// Text size on top of UI Scale: 1.0, 1.1 or 1.2 (see the Text Size row).
    float textScale = 1.0f;
    int screenW = 1600;
    int screenH = 900;
    bool fullscreen = false;
    /**
     * Whether flags are drawn as they really are.
     *
     * Off means the censored build: see docs/flag-censoring.md for the three
     * things that changes. The DEFAULT is region-dependent -- Germany and
     * Austria start censored -- so it comes from one function rather than a
     * literal here and another in Config::load. A value in config.json always
     * wins over both.
     */
    bool showActualFlags = odregion::defaultShowActualFlags();

    /**
     * Playing in front of an audience.
     *
     * Hides the things a stream should not carry -- invite codes, tunnel
     * addresses, the account id, the real name inside a file path -- and forces
     * censored flags regardless of showActualFlags above. See src/StreamSafe.h
     * for what actually leaks and why this is a camera setting rather than a
     * security one.
     */
    bool streamSafe = false;

    /**
     * Chat plays a country: which channel to read, and how long a vote runs.
     *
     * The channel is a public name, not a credential -- the reader is anonymous
     * and can only read. See src/stream/IrcParse.h.
     */
    /**
     * The Discord application id for rich presence. Empty means no presence.
     *
     * Empty by DEFAULT, like the account service: presence is published under
     * somebody's name to everybody they share a server with, and a game that
     * starts announcing that on first run has decided something on the player's
     * behalf. Made at discord.com/developers/applications.
     */
    std::string discordAppId = bakedDiscordAppId();

    /**
     * A Rich Presence art asset key, or empty to use the application's icon.
     *
     * Empty is right for almost everybody: Discord falls back to the icon the
     * application already has. Set this only to show a DIFFERENT picture, and
     * only after uploading it under Rich Presence -> Art Assets.
     */
    std::string discordLargeImage;

    /**
     * Let the stream's chat vote on this player's orders.
     *
     * A PREFERENCE, not the live state. Chat-plays needs a country, so it can
     * only actually begin once a game is running -- the game starts it when
     * this is on and a channel is set, and stops it when the game ends. Before
     * this existed there was no way to switch the feature on at all: the whole
     * of Game_ChatPlays.cpp was written, tested and unreachable, because
     * startChatPlays() had no caller anywhere in the game.
     */
    bool        chatPlays = false;
    /** The channel to read, without a leading # or a URL. */
    std::string streamChatChannel;
    /// The menu theme (.odmenu) in use: a theme name from data/menus/. Falls
    /// back to Classic when it is missing or does not load.
    std::string menuTheme = "New Age";   // the default since 1.4; Classic stays one click away
    float       streamChatSeconds = 30.0f;
    /**
     * Which language the interface is in: "en", "uk", "ja", ... See
     * src/i18n/Locale.h. Stored as the code rather than as an index, so a
     * language added in the middle of the list does not silently move
     * everybody who had chosen the one after it.
     */
    std::string language = "en";
    /** The account terms and privacy policy have been accepted. */
    bool accountAgreed = false;
    /**
     * Skip the between-turns phase that shows what everybody did.
     *
     * Remembered between sessions because it is a preference about pacing, not
     * a per-game choice -- a player who does not want the beat never wants it.
     * Greater Diplomacy carries the same setting ("Skip Viewing AI Moves?").
     */
    bool skipViewingOrders = false;
    // Hosted games: if I miss a turn's deadline, leave my country idle rather
    // than letting the host's AI play it. Sent to the host (NetMsg::AwayPolicy).
    bool mpAwayIdle = false;
    /**
     * Render at the display's real pixel density.
     *
     * Off, the framebuffer is the window's LOGICAL size and the system stretches
     * it to the panel -- so on a 2x display every pixel of the map, the
     * interface and the text is drawn once and shown as four. That is what
     * "blurry on a big display" is, and it is not a font problem.
     *
     * On, raylib asks for a framebuffer at the panel's own resolution. On macOS
     * that is coordinate-transparent: the ortho projection stays in logical
     * units and only the viewport grows (rcore.c SetupViewport has an __APPLE__
     * branch for exactly this), so nothing in the game has to be laid out
     * differently. Kept as a setting because the machine this was written on
     * reports a scale of 1.00 and cannot exercise the path.
     */
    bool highDpi = true;
    // Which font draws the interface. "readable" (default) is the bundled
    // DejaVuSans vector face; "pixel" is raylib's built-in bitmap (the old
    // retro look); anything else is a filename under data/fonts/custom/ that the
    // player imported, after it passed odfont::validate(). Players reported the
    // bitmap as hard to read, so the vector face is the default. See
    // Game::applyFontStyle() and Game::availableFonts().
    std::string fontChoice = "readable";
    // Screen effects a mod asked for (Gearbox Shaders). The player's switch,
    // and NOT readable through the mod ABI: a mod that could see it could route
    // round it, and the guarantee would be advice. See src/ModEffectLayer.h.
    bool modScreenEffects = true;
    bool debugMode = false;
    bool showFps = false;
    bool showZoom = false;
    bool showConsole = false;
    int fpsTarget = 0; // -1=Unlimited, 0=VSync, 10-120=capped

    /// Which calendar the game date is read in: a token from src/DateSystems.h
    /// ("bc_ad", "bce_ce", "auc", "chinese", "koki", "juche", "hebrew_am",
    /// "holocene"). A token, not the enum value, so the list can be reordered
    /// without breaking saved configs. Unknown tokens fall back to BC/AD.
    std::string dateSystem = "bc_ad";

    // Share of this machine the game is allowed to work at, 0.10..1.00.
    //
    // Two levers, because the two things that actually burn CPU here are not
    // the same thing: it caps the frame rate (the render loop, which otherwise
    // runs flat out at the monitor's refresh or faster), and it duty-cycles the
    // turn loop (the simulation + AI, which is single-threaded and pegs one
    // core solid during self-play training). 1.0 means "no limit" and is the
    // default — nothing is throttled unless the player asks for it.
    float resourceBudget = 1.0f;
    // AI difficulty: 0=Easy 1=Normal 2=Hard 3=Insane. One shared model —
    // difficulty only changes how deterministically countries follow it.
    int aiDifficulty = 1;
    bool aiDebug = false;   // log AI decisions + enable the in-game AI overlay

    // A small credit in the corner of an exported timelapse GIF.
    //
    // On by default, because the export is the most shareable thing the game
    // produces and it used to travel with nothing on it saying what it was.
    // Off is this one line, and it is honoured everywhere the GIF is written,
    // including --export-timelapse.
    bool timelapseWatermark = true;
    // The timelapse's look: 0 Classic (the flat map), 1 War map (fronts,
    // arrows, names and a ranked chart). The chart: 0 army, 1 territory,
    // 2 population, 3 navy (0 is the army pie with income per turn under it).
    // timelapseStats false draws no chart.
    int timelapseStyle = 1;
    int timelapseChart = 0;
    bool timelapseStats = true;

    // Audio, 0..1. What reaches the device is master * category, so pulling
    // master to zero silences the game without disturbing the two settings
    // under it. Music sits below effects by default because it plays
    // continuously and the effects do not.
    float masterVolume = 0.8f;
    float musicVolume  = 0.6f;
    // 0.45, not 0.8. At the old default a sound effect played at
    // master*sfx = 0.64, and the loudest shipped effects peak at -0.0 dBFS --
    // so the browser build, which a lot of people meet in a tab they opened
    // on a whim, greeted them at about -4 dBFS unprompted. See Audio.cpp:
    // there is no per-sound gain, so this one number is the only ceiling.
    float sfxVolume    = 0.45f;

    // Announce each new track in a corner toast. On by default: the music picks
    // itself now, and without this there is no way to tell what was chosen or
    // to find a piece again by name.
    bool nowPlayingToast = true;

    // Make the map sound like a different place from the menus: the music drops
    // a few dB and picks up a small room reverb once you are looking at the
    // world. On by default — it is what stops the menu music from following you
    // onto the map at full level, sitting in front of the game.
    bool mapAtmosphere = true;

    // Where the sound goes (Settings -> Audio). Empty = what the system picks.
    // Names, not indices: an index means a different output once a headset is
    // unplugged. A name that is gone falls back to the default (Audio::init).
    std::string audioDevice;    // e.g. "Built-in Audio Analog Stereo"
    std::string audioBackend;   // miniaudio's name: "PulseAudio", "ALSA", "JACK", ...

    // Online reinforcement learning during a normal session (Experimental tab).
    // Off by default: it costs time on every AI decision and writes
    // data/ai/model.bin, so a single play session can overwrite progress that a
    // long self-play training run has accumulated in the shared model.
    bool aiLearning = false;

    // The Greater Diplomacy 5 translation layer (Experimental tab).
    //
    // Off by default. It converts a world into a second game's map format, and
    // the conversion is lossy in ways that depend on the map -- so it is opt-in
    // and every use of it warns before it writes anything. Only meaningful in a
    // build made with -DOD_ENABLE_GDTL=ON; without that the option is still
    // stored but the feature reports itself unavailable.
    /// Bots lean towards what their country actually did, where the map says.
    /// OFF by default and deliberately so: the AI's rating is measured with it
    /// off, and a scenario's history is a different game from the balanced one.
    bool historicalAi = false;
    bool gdtl = false;

    // The goods economy (Experimental tab).
    //
    // Off by default, and the default is load-bearing: every price in the game
    // was tuned against an economy where industry emitted money, so a world that
    // opts in is a different balance. OD_GOODS overrides it for the bench. When
    // on, deposits produce consumer/machinery/fuel/munitions goods that feed
    // population and gate building, and the goods UI and tutorial become
    // reachable.
    bool goodsEconomy = false;
    // Player opt-in: auto-trade our surplus goods to allies each turn.
    //
    // Off by default -- a human's goods never leave the country on their own.
    // Only meaningful with goodsEconomy on. Friendly-only, surplus-only; the
    // player's country simply joins the AI countries that already redistribute.
    bool autoTradeSurplus = false;
    /// The fog-of-war tutorial has been shown (once, on the first fog world).
    bool fogTutorialSeen = false;
    // Experimental: offer "Fog of War" in the New World map popup. Hidden until
    // the display, AI and save-sealing phases land (docs/design/fog-of-war-plan.md).
    bool fogOfWarWorlds = false;
    // New worlds let a fallen country fight on as a government in exile
    // (src/Game_Exile.cpp). Read when a world is created; a world keeps its rule.
    bool exileWorlds = true;
    // Now and then a newspaper at the start of a turn (src/Game_News.cpp).
    bool breakingNews = true;
    // After a turn with close battles: 0 never offer the replay, 1 offer it
    // (a banner; nothing plays unless asked), 2 play it straight away.
    // src/Game_BattleReplay.cpp.
    int battleReplays = 1;

    // Where Greater Diplomacy 5 lives, if the player has told us.
    //
    // Empty by default and NEVER filled in by guessing: the game does not look
    // for other software on the disk unless a player asks it to, from the
    // translate dialog, and what the search finds is shown before it is saved.
    std::string gd5Path;

    // Ask each mod's declared updateUrl whether a newer version exists.
    //
    // OFF BY DEFAULT, and it stays that way unless the player turns it on. This
    // is the only outbound request the game ever makes, and it is to a URL a
    // MOD AUTHOR controls -- so switching it on tells every such author that
    // this player runs their mod, roughly when, and from which IP. That is a
    // real disclosure and not one to make on someone's behalf.
    //
    // Even when on, the game only ever LOOKS. It never downloads or installs a
    // mod: the button it enables opens the author's page in a browser.
    bool modUpdateChecks = false;

    // Whether the game asks its own release host whether a newer OpenDoctrines
    // exists. ON by default, unlike modUpdateChecks above, and the difference
    // is deliberate: a mod check tells a stranger which mods this player runs,
    // while this one asks the game's own host about the game. Players who want
    // no outbound traffic at all can switch it off in Settings > Advanced.
    bool gameUpdateChecks = true;

    // Whether the main menu says so when no sound system could be loaded
    // (miniaudio fell back to its silent Null backend). A player who is fine
    // without sound turns it off from the panel itself.
    bool warnNoSound = true;

    // Linux/BSD: whether an unzipped copy writes its own launcher entry, so
    // GNOME shows its icon and the menu lists it (util/DesktopEntry.h). The
    // second remembers it once existed, so an entry the player deleted is not
    // put back.
    bool desktopEntry = true;
    bool desktopEntryWritten = false;

    /**
     * Whether the game says how long a play session lasted.
     *
     * OFF, and it stays off through every update: this is the one piece of
     * usage reporting in the game, and the policy that describes it only holds
     * while it is something a player chose rather than something they failed
     * to notice.
     *
     * What it sends is one message at the end of a session: a duration as one
     * of five coarse ranges, and whether this was web, desktop or Android.
     * Nothing identifies the player or the installation, and nothing links two
     * reports -- which is why there is no "delete mine", and why PRIVACY.md
     * says so rather than offering a button that could not work.
     */
    bool usageReports = false;

    // Where the account service lives, e.g.
    // "https://opendoctrines-net.example.workers.dev".
    //
    // Defaults to whatever this build was compiled against -- empty for a
    // source build, so it offers no sign-in rather than guessing at a host,
    // because whoever built it may be running their own service and a
    // hardcoded fallback would quietly send their players' logins to ours.
    //
    // INITIALISED HERE, not only in load(). load() returns early when there is
    // no config.json, so a build that set an issuer still came up with an empty
    // one on any copy that has no such file -- which is EVERY web build, where
    // config.json is user data and is deliberately not in the preload, and every
    // fresh desktop install before its first save. The Account screen then said
    // no service was configured and told the player to edit a file they do not
    // have. A value in config.json still wins, so a player can point at another.
    std::string accountIssuer = bakedAccountIssuer();

    /**
     * Where in-game bug reports, suggestions and ratings are sent.
     *
     * Defaults to the account service, because a fork that has one has the
     * relay too -- they are the same Worker. Empty disables reporting outright
     * and the menu entry says so rather than failing on send: a fork with no
     * service of its own should not be sending its players' bug reports to
     * somebody else's channel.
     */
    std::string feedbackEndpoint = bakedAccountIssuer();

    /**
     * A random, meaningless id for this installation, minted on first use.
     *
     * It exists so the service can cap reports per copy of the game without
     * knowing who anybody is: not derived from hardware, not tied to an
     * account, and worth nothing to anyone who reads it. See Feedback.h.
     */
    std::string installId;

    /// Reports sent today, and the day they were counted for (YYYY-MM-DD).
    int         feedbackSentToday = 0;
    std::string feedbackCountedOn;

    /**
     * Rating prompt state.
     *
     * `ratingAsked` is set the first time the prompt is shown and never
     * cleared: a player who ignored it once has answered. `ratingGiven` is set
     * when they rate, and either one stops the prompt forever.
     */
    bool        ratingAsked = false;
    bool        ratingGiven = false;

    /**
     * Whether the "play this with people" invitation has been put.
     *
     * Same rule as `ratingAsked`, and for the same reason: it is offered once,
     * when a player comes out of a solo game with enough hours behind them to
     * want another one, and "not now" means never. A second ask is worse than
     * the first, and a prompt that keeps coming back is a prompt people learn
     * to click away without reading.
     */
    bool        mpInviteAsked = false;

    /**
     * Whether the tip jar has been mentioned, once, on the way out of a game.
     *
     * Same rule as `ratingAsked` and `mpInviteAsked`, and the reason is sharper
     * here than for either of them: this is the only prompt in the game that
     * asks for money, and a free game that asks twice stops reading as free.
     * Set when it is SHOWN, never cleared.
     */
    bool        supportAsked = false;
    /// Whether the usage-reporting question has been put to the player. Set
    /// the first time the prompt is shown, whichever way they answer, so it is
    /// asked once and never again. Separate from `usageReports`, which is the
    /// answer: asked-and-declined and never-asked have to be distinguishable,
    /// or declining would make the prompt come back forever.
    bool        usageAsked = false;
    /// Minutes of play, accumulated across sessions. The prompt waits for some.
    int         minutesPlayed = 0;

    // ── Mail ──
    //
    // `mailPolicy` is the HOST's setting: a host sends it to every player in
    // NetSessionInfo, and a player in somebody else's game obeys that copy
    // (Game::mailRules), not this one. Here it is what a single-player game and
    // a host use. See mail::Policy.
    //   0 nobody   1 players only   2 advisors only   3 everyone
    int         mailPolicy = 3;
    /// This player's own door. See mail::Lock: 0 open, 1 advisors only, 2 shut.
    /// A host can narrow who may write; nothing a host permits overrides this.
    int         mailLock = 0;
    /// Words the host will not carry. Blunt on purpose -- see mail::blacklisted.
    std::vector<std::string> mailBlacklist;

    // ── Load World browser preferences ──
    /// How the save list is ordered: 0 = last played, 1 = name, 2 = turns.
    /// Pinned saves always float above the rest whatever this is.
    int saveSortMode = 0;
    /// Filenames the player has pinned to the top of the Load World browser.
    std::vector<std::string> pinnedSaves;

    // ── The age prompt ──
    //
    // WHAT THIS IS: a local, self-declared question, asked once, stored here,
    // and never transmitted anywhere. WHAT IT IS NOT: a verified age check.
    // Self-declaration is not "highly effective age assurance" under the UK
    // Online Safety Act, so nothing in the game claims that it is -- the prompt
    // says what it does and the terms say the same. A host who needs a real
    // check needs a real provider, and that is a decision with legal advice
    // behind it rather than a checkbox here.
    //
    // Off by default: a prompt that appears for everybody, everywhere, in a
    // game that mostly has no chat in it at all, would be theatre.
    bool        agePromptOn = false;
    /// Set once the player has answered. 0 = unanswered, 1 = said adult,
    /// 2 = said under age, which locks mail to nobody.
    int         ageAnswer = 0;

    // ── The language-model module ──
    //
    // Off unless a player turns it on. `llmEndpoint` is a chat-completions base
    // URL: a runner on this machine, or a remote API. `llmApiKey` is only ever
    // sent to a NON-local endpoint the player typed themselves -- see
    // Game_Llm.cpp, which refuses to attach it otherwise.
    /**
     * Whether the lobby chat panel is shown to THIS player.
     *
     * Local and personal: it hides a window and never stops anybody else
     * talking. Whether chat exists in a game at all is the HOST's switch, and
     * lives in LobbySettings on the host.
     */
    bool        lobbyChatShown = true;
    /**
     * Route every connection the game makes through Tor, so a host (and the
     * account service) sees a Tor relay instead of this player's IP. Needs a
     * Tor client running here; see src/net/Socks5.h. Onion addresses go
     * through Tor whether or not this is set.
     */
    bool        torRouteAll = false;
    /** Tor's SOCKS port; 0 tries 9050 (the tor service) then 9150 (Tor Browser). */
    int         torSocksPort = 0;

    bool        llmEnabled = false;
    /**
     * EMPTY UNTIL SET, and that is load-bearing rather than tidy.
     *
     * These shipped as "http://127.0.0.1:8080/v1" and "local-model", which are
     * not placeholders -- they are stored values, and every piece of code that
     * asks "has the player configured this yet?" asks whether they are empty.
     * So: the endpoint was never auto-filled after an install because it was
     * never empty; the "pull a model" step was skipped because a model name was
     * already present; and llmConfigured() returned true, so the game believed
     * it had a working advisor while pointing at a port nothing listens on --
     * 8080 is llama.cpp's, and the runner this game installs serves 11434.
     *
     * The field hints in the mail settings show what to type. A hint belongs in
     * the placeholder, where it cannot be mistaken for an answer.
     */
    std::string llmEndpoint;
    std::string llmModel;
    std::string llmApiKey;
    /**
     * Models to fall back to, in order, comma-separated, at the same endpoint
     * and with the same key. A free API limits each model per DAY (Groq: 200k
     * tokens), separately; when one is spent, the next is asked, and the spent
     * one rests until the API says it may be used again. Empty: just llmModel.
     * Kept apart from llmModel, which the local-runner setup pulls by name.
     */
    std::string llmFallbackModels;

    /**
     * Proves WHICH server this machine is, when hosting.
     *
     * Issued once by the account service and then kept. It is what makes the
     * per-player pseudonyms on this server stable, so registering again would
     * make every returning player look like a stranger to it -- which is why
     * this is stored rather than fetched each time.
     *
     * Not a credential for the account: it names a server, and the account
     * session token is required alongside it to open a session.
     */
    std::string serverCredential;
    // Greater Diplomacy 5 install, for cross-play (Mygrant). Forward slashes.
    std::string gd5Dir;

    int keybinds[ACTION_COUNT];

    int accentColor = 0xFFD700; // default gold, hex 0xRRGGBB

    /**
     * A mod's accent colour, or -1 for none. NEVER WRITTEN TO DISK.
     *
     * The accent is read at over a hundred sites -- every heading, highlight and
     * selection in the game -- which makes it the cheapest full reskin lever
     * there is, and exactly why a mod must not be able to keep it. Writing
     * accentColor directly would have been enough: save() is called whenever the
     * player touches any setting, so the mod's colour would land in the config
     * file and outlive uninstalling the mod, with no way back but the reset
     * button. A separate field that save() ignores gives a mod the whole
     * interface while it runs and gives it back the moment it stops.
     *
     * Read through accent(). accentColor itself remains the player's own choice
     * and is what the settings screen writes.
     */
    int accentOverride = -1;
    int accent() const { return accentOverride >= 0 ? accentOverride : accentColor; }

    /**
     * Which interface skin is active: 0 = Current (today's look, the default and
     * inert), 1 = Classic, 2 = Modern (see UiTheme.h / enum UiStyle). Persisted.
     * 1.4.0b adds the settings picker and the real palettes; for now this is the
     * groundwork lever and only Modern previews a provisional, distinct look.
     * Kept as a plain int so Config.h stays free of raylib and UiTheme.h.
     */
    int uiStyle = 0;            // UI_CURRENT

    /// A mod's style override, or -1 for none. NEVER WRITTEN TO DISK -- same
    /// reasoning as accentOverride: a mod gets the interface while it runs, and
    /// gives it back the moment it stops. Read through uiStyleActive().
    int uiStyleOverride = -1;
    int uiStyleActive() const { return uiStyleOverride >= 0 ? uiStyleOverride : uiStyle; }

    Config() {
        for (int i = 0; i < ACTION_COUNT; ++i)
            keybinds[i] = DEFAULT_KEYBINDS[i];
    }

    bool load(const std::string& path);
    bool save(const std::string& path);
};
