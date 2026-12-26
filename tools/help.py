#!/usr/bin/env python3
"""What every tool in tools/ is for.

    tools/help.py                 the index, grouped by what you are trying to do
    tools/help.py release         the full help for one tool
    tools/help.py --check         verify every tool is described (used by CI)

The index is built from each script's own docstring rather than hand-written,
so a tool cannot end up described one way here and behaving another. If you add
a tool, give it a docstring and put its name in a group below; --check fails if
you forget the second part, which is how an undocumented tool gets noticed.
"""

import ast
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOLS = os.path.join(ROOT, "tools")

# Grouped by the question you are trying to answer, not by file type. A flat
# list of forty scripts is not help.
GROUPS = [
    ("Releasing", [
        # release.py takes the decisions as flags and acts on them. The two
        # rules that have cost the most re-cut tags are not among those flags,
        # because neither is about this repository's files: Test on main must be
        # green AT THE COMMIT being tagged, and the SDK goes first when the ABI
        # moved. release_tui.py reads both, prints them beside the versions, and
        # refuses a release that contradicts either -- then hands the work to
        # release.py, so there is still one implementation of a release.
        "release_tui.py",
        "release.py", "odver.py", "package.py", "ci_plan.py", "sign_release.py", "gen_release_key.py", "check_shipped_data.py", "check_registry_modules.py", "check_mod_capability_guards.py", "check_mod_host_signatures.py", "check_relay_limits.py", "check_mp_order_coverage.py", "check_web_font.py", "build.py", "screenshots.sh",
        # The AppImage, the .deb and the .rpm, repackaged from the tarball the
        # build already produced rather than compiled again -- so a package
        # cannot differ from the archive it claims to contain.
        "make_linux_packages.sh",
        # The Tor Project's tor, pinned by sha256, into a release's data/tor
        # (package.py --tor), so onion hosting and "hide my IP" need nothing
        # installed.
        "fetch_tor.py",
        # ANGLE for the experimental OD_ANGLE build: built once per pin by the
        # ANGLE prebuilts workflow, fetched by sha256 at configure time.
        "build_angle.py",
        # Moves the Mygrant FetchContent pin to its newest tag; run by the
        # Bump Mygrant workflow, since Dependabot has no ecosystem for it.
        "bump_mygrant.py",
        "fetch_angle.py",
        # A disposable Linux guest to install those packages INTO. CI proves
        # they build on the machine that built them, which is the condition a
        # packaging bug hides in; this is where one gets installed and started.
        "linux_vm_create.sh",
        # The headless one, and the one a pipeline uses. UTM is a GUI app that
        # registers VMs only at launch, whose attach subcommand is not
        # implemented, and whose sandbox refuses a serial log -- so a guest
        # that will not boot cannot be read. This gives a console on disk and
        # ssh on a port we chose.
        "qemu_guest.sh",
        # And what to do with that guest: build the packages in it, install one
        # where none of its libraries are, run it, remove it, and check it took
        # nothing of the player's with it. CI cannot ask any of that -- it runs
        # on the machine that built the game.
        "linux_vm_test.sh",
        # The runs that gate kept, in a browser, the way CI shows them. A
        # terminal report answers "did it pass"; it cannot answer "did this
        # used to pass" or "which stage is it on now".
        "preflight_dashboard.py",
        # The gate in front of all of it: the suite, a real game, the packages
        # installed in a guest, every guest booted. CI runs on the machine that
        # built the thing, which is the one condition a packaging bug cannot
        # hide in; this runs before anything is pushed.
        "preflight.sh",
        # Which multiplayer sessions actually have to be run. Proving every
        # ordered host/client pair is thirty sessions on six platforms; proving
        # each platform hosts once, with the Mac joining free, is seven. This
        # solves that covering problem against the RAM available.
        "preflight_plan.py",
        # Three hand-kept lists of platforms -- the updater's asset names, the
        # release workflows' artifacts, the download page's buttons -- checked
        # as one, so a new architecture cannot ship un-updatable or un-offered.
        "check_release_names.py",
        # Regex is banned (CONTRIBUTING.md): finds any in Python, JS/TS, shell,
        # workflows, PowerShell, CMake and C++, without using one itself.
        "check_no_regex.py",
        # Dependabot cannot follow a CMake FetchContent tag, so this moves the
        # OD_MYGRANT_REF pin to the newest Mygrant tag; bump-mygrant.yml runs it.
        "bump_mygrant.py",
        # A std::thread in the web build aborts the tab. Every start must be
        # shut out of it at compile time; this reads the #if nesting to check.
        "check_threads.py",
        # Every OD_* variable the code reads must be listed in docs/env-vars.md.
        "check_env_vars.py",
        # The newest Objective Judge Horizon benchmark run, copied in as one
        # JSON for the website's benchmark tab, which cannot reach that repo.
        "ojh_snapshot.py",
        # The Flatpak manifest and its AppStream metainfo pin a published URL
        # and a changelog entry by hand, nothing builds from them, and so both
        # sat two releases stale. This says so, every suite run.
        "update_flatpak_release.py",
        "itch-cover.py", "banner.py", "steam-logo.py", "package_android.sh",
        # And the APK that script builds, INSTALLED on a real emulator and
        # started. CI has only ever inspected the zip and run nm over the .so,
        # so every question a player's first thirty seconds asks -- does it
        # install, does the native activity find its library, does GLES come
        # up, does it draw -- was being answered without running it.
        "android_emulator_test.sh",
        # Builds the web version and puts it on Cloudflare Pages -- the hosting
        # a Discord Activity needs, and the thing that makes the web build
        # update itself for everybody. See docs/discord-activity.md.
        "deploy-web.sh",
    ]),
    ("The mod ABI and SDKs", [
        "gen_bindings.py", "gen_abi_docs.py", "gen_wiki.py", "publish_wiki.py",
        "check_bindings.py", "check_abi_compat.py", "wasm_imports.py",
        # gearbox.h declares the enums a mod compiles against and abi.json
        # describes them; nothing tied the two together, so a value added to
        # one could sit unmatched in the other. This compares them.
        "check_sdk_enums.py",
        # The map-scripting surface has four readers and the engine is one of
        # them: docs/scripting.md, the editor's lint, dragoman's translator in
        # a repository that cannot import this one, and any mod built on the
        # ABI. Adding a statement updates one. This records the surface so the
        # other three cannot go stale unnoticed.
        "script_surface.py",
        # Those three check that every capability is DESCRIBED correctly. This
        # one makes each of them get CALLED: a mod per gearbox module that
        # invokes every import in it and counts what came back, generated from
        # abi.json so it cannot drift from the surface it is testing.
        "gen_capability_mods.py",
        # The research screen's node coordinates are literals in a function
        # that needs the whole game to link, so nothing could check that two
        # boxes did not overlap -- and three monument nodes did. This reads
        # them out of the source and says which pair collides.
        "check_research_layout.py",
        # check_bindings.py is a text lint and says so; this one asks the
        # compiler, which is the only thing that catches a generated call
        # with the wrong arity.
        "check_script_bindings.sh",
        "pack_odmod.sh",
        "sdk_toolchains.sh", "test_all_sdks.sh", "find_python.sh",
    ]),
    ("Testing multiplayer", [
        "playtest.sh", "second_player.sh",
        # Run a dedicated campaign as a service that survives reboots
        # (docs/hosting-a-week.md).
        "host_campaign.sh",
        # Keeps that campaign in a private git repository, so the machine
        # hosting it can be switched off or replaced; host_campaign.sh calls it.
        "campaign_sync.sh",
        # A fresh Linux VM (Oracle's free Arm box) into an always-on server
        # with its own language model (docs/hosting-on-oracle.md).
        "server_box.sh",
        # Puts a version on the Render tournament server -- a release tag, a
        # server hotfix with no release, or a rollback (docs/hosting-on-render.md).
        "deploy_tournament.sh",
    ]),
    ("Qualifying a platform", [
        "qualify.sh", "qualify_docker.sh",
        # Does software OpenGL render with no display at all? OSMesa draws a
        # frame off-screen and the pixels are checked, so a machine with no GPU
        # driver is qualified rather than assumed.
        "osmesa_check.sh",
        # The cross-compile setup CI uses for 32-bit x86, armv7 and riscv64
        # Linux: multiarch -dev packages, the cross gcc and QEMU for the tests.
        "ci_cross_deps.sh",
        # The BSD builds, run inside the FreeBSD/OpenBSD/NetBSD VMs CI boots:
        # install the packages, build the game and play it for a few turns
        # (bsd_game_build.sh), and build the sealed odseal archive a BSD build
        # links (odseal_bsd.sh, for odseal-prebuilts.yml).
        "bsd_game_build.sh", "odseal_bsd.sh",
        # ChromeOS's Linux container is Debian: install the .deb into a clean
        # Debian image, check every library resolves, and play a few turns.
        "chromeos_check.sh",
        "raspios_check.sh",
        # The PS Vita: install the pinned VitaSDK, and build (or check) the
        # .vpk VitaShell installs -- eboot, param.sfo, LiveArea, data.
        "vitasdk_install.sh", "vita_vpk.py",
        # DOS: install DJGPP and CWSDPMI (pinned), run a DOS command in
        # DOSBox-X headless and bring back its output and screen, and check
        # the DOS screen layer shows what the game drew (on a Linux host).
        "dos_toolchain.sh", "dos_run.sh", "dos_framebuffer_check.py",
        # The Wii: build (or check) the Homebrew Channel's SD-card zip --
        # boot.dol, meta.xml, the 128x48 icon, data.
        "wii_package.py",
        # The 3DS: build (or check) the Homebrew Launcher's SD-card zip -- the
        # .3dsx with its SMDH (name, 48x48 icon), data.
        "n3ds_package.py",
        # RISC OS: build (or check) the application zip -- !Doctrines with !Run,
        # !Boot, !Sprites (made from the icon), the AIF !RunImage, filetyped.
        "riscos_package.py",
        # Does run_all.sh build every test it runs? It names its targets twice
        # -- a --target list and one `run` line each -- and nothing made the
        # two agree. Six tests ended up in the second list and not the first,
        # which is invisible on a tree that already has the binaries and fails
        # every clean checkout: the Gearbox 1.3 release went red on it after a
        # green local suite. A test that is run but not built reports as
        # passing, which is worse than one that is missing.
        "check_suite_targets.py",
        # Every tool an advisor is OFFERED must be one the game can ANSWER. A
        # tool in src/llm/Advisor.cpp's catalogue with no answer in
        # Game_Llm.cpp is offered to the model, called, and answered with
        # nothing -- the same shape as a validity mask offering an action the
        # executor refuses, and just as invisible at compile time.
        "check_llm_tools.py",
        # ...and whether the advisor UNDERSTANDS what it is offered, which is a
        # different question from whether the wiring answers. check_llm_tools.py
        # proves every tool has an answer; this scores the answers against
        # ground truth from a loaded world, after journal 436 found the whole
        # our_* family replying "There is no country by that name in this world"
        # while every letter still read plausibly.
        "llm_comprehend.py",
        # The verdict qualify.sh's 5-turn game gets: it played, it could not be
        # tried, or it crashed. Its own file so tests/qualify_play_gate_test.sh
        # can feed it the real logs from the day a segfault was read as a skip.
        "qualify_play_gate.sh",
        # The one surface qualify.sh cannot reach. It proves the Windows BUILD
        # runs, on GitHub's runner through software OpenGL; the NSIS INSTALLER
        # -- Start-menu shortcut, Add-or-remove-programs entry, uninstaller --
        # is a different artifact and no automated check had ever touched it.
        # Drives the UTM VM from macOS through utmctl; the guest half is
        # windows_installer_test.ps1, which .ps1 files are not indexed here.
        "windows_installer_test.sh",
        # Builds that VM from nothing, unattended. The one before it was
        # hand-made in 2024 and rotted invisibly -- an expired evaluation build
        # whose signature checking had broken badly enough that UAC refused
        # mmc.exe. A VM that rebuilds in one command can be thrown away the
        # moment it misbehaves, which is the only real defence against that.
        "windows_vm_create.sh",
        # Runs INSIDE the guest at its first logon, off the answer disc: turns
        # on OpenSSH Server and installs the SPICE guest tools, then writes a
        # report to the desktop so the outcome is readable from a screenshot
        # while nobody can log in yet.
        "windows_first_logon.ps1",
        "gen_server_raylib_stubs.py",
        # Serves the web build and collects the phone's console over the
        # network, because Safari's inspector needs a cable and the failure
        # being chased kills the tab it would be printed in.
        "devlog_server.py",
        # Plays whole games headlessly on generated worlds and reports what
        # broke: a crash, a hang, a world that will not load, or the same seed
        # diverging between two runs. Unit tests check pieces in isolation and
        # qualify.sh plays ONE scripted game; this is the part that plays many
        # and does not know in advance what it is looking for. Refuses to start
        # while a bench is running -- each instance spikes ~2 GB at map load.
        "fuzz.py", "fuzz_parsers.sh",
    ]),
    ("Training the AI", [
        # A comment in src/ai that quotes a constant must quote THIS tree's
        # value -- a revert once restored the values and kept the comments.
        "check_ai_comments.py",
        # Every OD_* switch LOOP.md names must exist: that file is what the next
        # iteration plans FROM, so a phantom instrument costs somebody an
        # experiment. Journal 527.
        "check_ai_instruments.py",
        # Copy the server binary where a concurrent rebuild cannot reach it.
        # A bench is only quotable if both arms ran on one binary, and the
        # shared build tree gets rebuilt under long runs. Journal 532.
        "pin_server.sh",
        # Re-deflates the shipped model container with zopfli. Same format,
        # same weights, ~115 KB smaller; miniz inflates it unchanged.
        "shrink_model.py",
        "train.sh", "train_parallel.py", "kaggle_train.py", "ai_benchmark.sh", "ai_bench.py",
        # The A/B ruler. --eval-ai's ADVANTAGE line is a ratio and explodes
        # when the control cohort is nearly wiped out; this reads land share
        # over several fixed worlds instead, and refuses to call a difference
        # real when it sits inside the spread.
        "ai_ab.py",
        "od_bench.py",
        # Concurrency gate for game processes: each spikes ~2 GB loading the
        # map, and four at once is what put a 16 GB machine into swap.
        "odlock.py",
        # Follows a long run's log until it finishes, and ALWAYS takes its tail
        # down again. The hand-typed version of this leaked one `tail -f` per
        # run whenever the waiting shell was killed first -- 155 of them had
        # accumulated on one machine, each following a log that ended days ago.
        "watchlog.sh",
    ]),
    ("Inspecting game files", [
        "read_odsv.py", "package_odmap.py", "generate_map_thumb.py",
        "generate_sample_odsv.py", "generate_zero_turn_odsv.py",
        # Turning a map into something the TempleOS build can draw and play,
        # and keeping that build's baked tables in step with this one.
        "templeos_map.py", "templeos_world.py", "templeos_data.py",
        "templeos_font.py", "templeos_sync.py", "templeos_release.sh",
        "templeos_collage.py",
        # The FreeRTOS edition: the same world as const C, the kernel it runs
        # on, a scripted game over its serial line, and the board zips.
        "freertos_world.py", "freertos_kernel.sh", "freertos_play.py",
        "freertos_package.py",
        # The Plan 9 edition: that core's source with its world as C, for
        # 9front's mk, and a 9front guest in QEMU that builds and plays it.
        "plan9_package.py", "plan9_9front.py",
    ]),
    ("Building the world data", [
        "run_pipeline.py", "generate_scenario.py", "campaign_routes.py", "overlay_real_data.py",
        "download_external_data.py",
        "province_geo.py", "analyze_provinces.py", "build_iso_map.py",
        "generate_province_populations.py", "generate_minorities.py",
        "generate_minority_policies.py", "generate_political_compass.py",
        "generate_relations.py", "generate_resources.py", "generate_claims.py", "generate_air.py",
        "generate_navy.py", "generate_ships_fast.py", "boost_economies.py",
        "fix_1939_history.py", "fix_map_history.py", "fix_map_colors.py",
        "carve_states.py", "carve_borders.py",
        "check_map_history.py", "reanchor_map_history.py", "fetch_ohm_borders.py",
        "fill_water_speckle.py", "fix_naval_layer.py", "naval_placement.py",
        "rebuild_map_preview.py", "check_map_integrity.py", "make_menu_bg.py",
        # Mars, from real MOLA topography with the basins flooded. Its own
        # generator rather than a scenario: a scenario reassigns the Earth
        # map's provinces, and this builds a base map -- coastline, provinces
        # and countries -- from elevation instead.
        "generate_mars.py",
        "odmap_pack.py", "shrink_maps.py",
        # How both the .odmap archives and the release zip are deflated: an
        # ordinary zip, found by searching much harder for it.
        "zopfli_zip.py",
        # The same lossless re-encode for the images that are NOT inside an
        # archive: the downloaded flags, the app icon, the map thumbnails.
        "shrink_pngs.py",
        "make_tutorial_map.py",
        # Province geometry repair, applied to the archives that already ship
        # rather than only to maps generated from here on.
        "fix_map_geometry.py",
        # A .odmap carries its own copy of the data files a map needs, and the
        # archive's copy wins over data/ -- so a data fix is not shipped until
        # it has been written into every archive too.
        "update_odmap_member.py",
    ]),
    ("Doctrine data", [
        # policies.json is generated, and its advertised numbers are derived
        # from the effects the resolver actually reads -- gen_policies.py
        # authors it, check_policies.py is the gate that keeps the two one fact
        # rather than two that agree today.
        "gen_policies.py", "check_policies.py",
        # check_policies keeps a doctrine's advertised text and its levers one
        # fact; this asks the next question -- whether any resolver reads the
        # lever at all. Four have shipped unread, one of them reported by a
        # player who researched the thing and watched nothing happen.
        "check_effect_fields.py",
        # Whether a new doctrine or regional law changes what the AI does.
        # Two reflexes pick a doctrine by argmax over the whole table and a
        # third picks a regional law the same way, so an entry that beats the
        # incumbent anywhere is a balance change wearing a content change's
        # coat. This replays those three picks over a grid, before and after,
        # and prints the cells whose winner moved.
        "ai_policy_pick.py",
    ]),
    ("Translating the game", [
        "i18n_extract.py", "i18n_sync.py", "i18n_put.py", "i18n_wrap.py",
        "i18n_merge.py", "i18n_quality.py", "i18n_fit.py",
        # Dialogue rather than UI strings, but the job is the same one: check a
        # translation against the English it came from. A .oddlg is prose
        # wrapped around machinery -- page breaks, :: directives, choice keys --
        # and the machinery has to survive translation intact.
        "dialog_check.py", "odmenu_check.py",
        # A campaign's objectives, meters, endings and cast: lang/<code>.json.
        "campaign_strings.py",
    ]),
    ("Licensing and provenance", [
        "gen_notices.py", "audit_flag_licenses.py", "check_data_licences.py",
        # The licence, CLA, AI pledge and the rest, copied into data/docs/
        # for the Pledges & Information screen.
        "sync_docs.py",
        # Both of these compare shipped data against the record and report a
        # backlog rather than failing on it: an unverifiable gap must not read
        # as finished. check_flag_dates does it for flags, check_party_coverage
        # for who governs.
        "check_flag_dates.py", "check_party_coverage.py",
    ]),
    ("Flags, icons and symbols", [
        "download_flags.py", "download_flags_fast.py",
        "download_scenario_flags.py", "attach_scenario_flags.py",
        "patch_flag_images.py",
        "generate_flag_svgs.py", "prerender_problematic_flags.py",
        "fix_censored_flags.py",
        "download_wiki_symbols.py", "download_symbols.py",
        "generate_svg_symbols.py",
        "generate_symbols.py",
        "normalize_symbols.py", "restore_symbols.py", "inline_svg_use.py",
        # How much of its own canvas a symbol covers, measured by the game's
        # own rasteriser rather than by reading path data -- it shells out to
        # SymbolFill (tools/symbol_fill.cpp), which links the same nanosvg
        # header FlagRenderer does, so the box it reports is the one a flag
        # actually shows. normalize_symbols.py reframes against that.
        "svg_fill.py",
        "sync_map_symbols.py",
        "generate_icons.py", "generate_web_favicon.py", "make_watermark.py",
        # The one-colour mark, outlined from the icon's own face so the two read
        # as one identity. Paths rather than a text element, because a logo that
        # changes shape with the viewer's font list is not a logo.
        "make_logo_svg.py",
        "subset_font.py", "optimize_flag_svgs.py",
        # The lossless re-encode for the audio: the same packets in fuller
        # Ogg pages, and OptiVorbis over the bitstream.
        "shrink_audio.py",
        # Which OptiVorbis needs: raylib's stb_vorbis rejects a codebook with no
        # entries, and the shipped audio has them. CMakeLists applies this to
        # the raylib it builds, and fails the build if it cannot.
        "patch_raylib_vorbis.py",
        # The web build's canvas at device pixels, so a phone is neither zoomed
        # in nor blurry. Applied to the raylib the web build compiles.
        "patch_raylib_web_dpi.py",
        # Adds SetFontDefault to rtext.c so the UI can draw through a readable
        # vector font instead of raylib's bitmap one. Applied to the raylib the
        # build compiles; the server stub generator knows it too.
        "patch_raylib_default_font.py",
        # OD_ANGLE only: finds ANGLE beside the game, applies OD_ANGLE_BACKEND
        # where GLFW opens the EGL display, and takes F12 before the swap.
        "patch_raylib_angle.py",
        # A software-rendered build's screen readback (screenshots, feedback
        # pictures) right way up and in RGBA on rlsw. Applied to that build only.
        "patch_raylib_sw_readback.py",
        # raudio picks the sound output and backend from the settings, keeps
        # miniaudio's own errors for the Audio page, and says when it fell back
        # to the silent Null backend. Applied to the raylib the build compiles.
        "patch_raylib_audio_device.py",
        # The relations view says who is at war and who is allied with hue
        # alone, so whether those four can be told apart without normal colour
        # vision is a measurement rather than a claim.
        "check_palette.py",
        # The achievement catalog: one edited file, every copy generated from
        # it -- the table compiled into the game, the icons, the launcher's
        # copy. --check fails when any of them has drifted.
        "gen_achievements.py",
    ]),
    ("The communication window", [
        "kra_export.py", "comms_signal.py", "comms_derive.py", "make_voices.py",
    ]),
    # The trailer is built, not edited: the cut is a table in trailer_build.py
    # and the score is generated to the same cue times, so a beat that moves in
    # one has to move in the other and neither can quietly drift.
    ("The trailer", [
        # The stills it needs -- the wordmark and the platform marks -- taken
        # from the download page's own icons rather than drawn again.
        "trailer_assets.py",
        # The cut itself: 40 shots rendered to one h264 segment each, then a
        # single xfade chain. One shot can be rebuilt without touching the rest.
        "trailer_build.py",
        # And its score, synthesised from nothing, so there is no borrowed
        # material for a storefront's content ID to match against.
        "trailer_music.py",
        # The Steam cut's march.  Public-domain melody (O'Neill's 1903 #468),
        # arrangement written here, for the same reason -- and --cues prints
        # the form without rendering, so the picture can be cut to it first.
        "trailer_march.py",
        # The picture for that march: a second shot list over the same
        # machinery, with the cost/propaganda turn at 0:31.
        "trailer_march_cut.py",
        # And the numbers that turn quotes, read out of a real save so the
        # figures on screen are the game's rather than a copywriter's.
        "trailer_toll.py",
        # The motion. Real map evolution out of a real save, and a 3-D shot
        # modelled from primitives so every frame is this project's own.
        "trailer_timelapse.sh",
        "trailer_blender.py",
        "trailer_blender.sh",
        # The sign-off sting: the wordmark assembling itself out of provinces,
        # with the march's own cadence under it.
        "trailer_outro.py",
    ]),
]


def first_line(path):
    """The summary line, taken from the script itself."""
    # encoding="utf-8" EXPLICITLY, on every read below.
    #
    # Without it Python uses the locale's codec, which on a Windows runner is
    # cp1252. Two of these files carry UTF-8 further down; ast.parse died on
    # the decode, the except swallowed it, and the tool was reported as having
    # no docstring at all -- so CI failed the tool index on Windows and passed
    # everywhere else. The repository is UTF-8; say so rather than asking the
    # machine.
    try:
        if path.endswith(".py"):
            with open(path, encoding="utf-8") as f:
                doc = ast.get_docstring(ast.parse(f.read())) or ""
            return doc.strip().split("\n")[0]
        # Shell scripts: the first comment line after the shebang that says
        # something. A bare "#" spacer above the summary is ordinary style, and
        # reading it as "no header" would only force every script into one
        # layout to satisfy the checker.
        with open(path, encoding="utf-8") as f:
            for line in f:
                if line.startswith("#!"):
                    continue
                if line.startswith("#"):
                    text = line.lstrip("# ").strip()
                    if text:
                        return text
                    continue
                if line.strip():
                    break
    except Exception:
        pass
    return ""


def full_doc(path):
    if path.endswith(".py"):
        return ast.get_docstring(ast.parse(open(path).read())) or "(no docstring)"
    out = []
    with open(path) as f:
        for line in f:
            if line.startswith("#!"):
                continue
            if line.startswith("#"):
                out.append(line.lstrip("#").rstrip())
            elif line.strip():
                break
    return "\n".join(out) or "(no header comment)"


def all_tools():
    return sorted(f for f in os.listdir(TOOLS)
                  if (f.endswith(".py") or f.endswith(".sh"))
                  and f != "help.py")


def resolve(name):
    """Accepts 'release', 'release.py' or a path."""
    for cand in (name, name + ".py", name + ".sh"):
        p = os.path.join(TOOLS, cand)
        if os.path.exists(p):
            return p
    return None


def index():
    print(__doc__.strip().split("\n")[0])
    grouped = {t for _, ts in GROUPS for t in ts}
    for title, names in GROUPS:
        print(f"\n{title}")
        for n in names:
            p = os.path.join(TOOLS, n)
            if not os.path.exists(p):
                print(f"  {n:34s} (missing)")
                continue
            print(f"  {n:34s} {first_line(p)[:60]}")

    rest = [t for t in all_tools() if t not in grouped]
    if rest:
        print("\nUngrouped")
        for n in rest:
            print(f"  {n:34s} {first_line(os.path.join(TOOLS, n))[:60]}")

    print("\nFor one tool:  tools/help.py <name>")


def check():
    """CI gate: every tool is grouped and has a summary line."""
    grouped = {t for _, ts in GROUPS for t in ts}
    problems = []
    for t in all_tools():
        if t not in grouped:
            problems.append(f"{t} is not in any group in tools/help.py")
        if not first_line(os.path.join(TOOLS, t)):
            problems.append(f"{t} has no docstring or header comment")
    for _, names in GROUPS:
        for n in names:
            if not os.path.exists(os.path.join(TOOLS, n)):
                problems.append(f"{n} is listed in a group but does not exist")
    if problems:
        print("tools/help.py is out of date:")
        for p in problems:
            print(f"    {p}")
        return 1
    print(f"ok    all {len(all_tools())} tools are grouped and described")
    return 0


def main():
    args = [a for a in sys.argv[1:]]
    if "--check" in args:
        return check()
    if not args:
        index()
        return 0

    p = resolve(args[0])
    if not p:
        print(f"no such tool: {args[0]}\n", file=sys.stderr)
        index()
        return 1

    print(f"=== tools/{os.path.basename(p)} ===\n")
    print(full_doc(p))
    # Scripts with real argument parsing can say more than their docstring.
    if p.endswith(".py"):
        r = subprocess.run([sys.executable, p, "--help"],
                           capture_output=True, text=True, cwd=ROOT)
        if r.returncode == 0 and "usage:" in r.stdout:
            print("\n--- arguments ---\n")
            print(r.stdout.strip())
    return 0


if __name__ == "__main__":
    sys.exit(main())
