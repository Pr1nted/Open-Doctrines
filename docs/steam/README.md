# The Steam page

```
README.md          this
banner-steam-*.png the capsules, from tools/banner.py --out-dir docs/steam
```

The counterpart to `docs/itch/README.md`. Read that one too — the screenshots,
the honest "what is not finished" copy and the reasoning behind them are shared,
and only the mechanics differ.

## Where this actually stands

Filled in as it happens, because the dates matter and nothing else in the
repository records them.

| | |
|---|---|
| Partner account | **443196**, verified 26 Sep 2026 |
| appid | **5334460** |
| Store item id | 1345390 — NOT the appid; see below |
| Packages | 1843321 dev comp, 1843322 beta, 1843323 + 1843324 retail |
| Store admin | `/admin/game/edit/1345390` · Steamworks admin `/apps/view/5334460` |
| App created | **26 Sep 2026** — see the wall below |
| `STEAM_APPID` / `STEAM_USERNAME` | set |
| Builder account | `od_builder` (partner user 676050151), isolated HOME |
| `STEAM_CONFIG_VDF` | set; `check-steam.yml` green 26 Sep 2026, and the same session still authenticated on 6 Dec 2026 |
| Depots | **5334461 Windows, 5334462 Linux + SteamOS.** Both published. `STEAM_DEPOT_WINDOWS` / `STEAM_DEPOT_LINUX` are set, so nothing guesses any more |
| First build | **6 Dec 2026, BuildID 27175677** — v1.3.4b content, both depots, promoted to nothing |
| Packages | 5334462 added to all four (1843321, 1843322, 1843323, 1843324) on 6 Dec 2026, which cleared the "У пакунку відсутні сховища ОС" warning |
| Build review | **not submitted.** The app's release page prices one review at up to **14 business days**; it is a submission, not something that happens to an uploaded build |
| Store page | not built |
| Trailer | **missing.** See section 4 |

**The wall is 21 days, not 30.** The app's landing page states it: at least
21 days from the purchase of the first app credit, and the earliest release
date is two weeks after the store page goes up as "coming soon". So the page
being public is the longer pole, not the credit. This file said 30 days,
which no page in Steamworks says.

**THE BUILD ACCOUNT NEEDS TWO PERMISSIONS, AND ONE OF THEM IS NOT OBVIOUS.**
`docs/sdk/uploading` says it outright: *"you must have a Steam account in your
Steamworks account with the "Edit App Metadata" **and** "Publish App Changes To
Steam" permissions granted."* With only the first, steamcmd logs in cleanly and
then dies on `Failed to initialize build on server (Access Denied)` — which is
byte for byte the error you get when the account is not on the partner account
at all. Both failures were seen here, in that order, and the second looked like
no progress had been made. Valve's own recommendation is a dedicated account
holding exactly those two and nothing else, which is what `od_builder` is.

**Steamworks stages app config; a depot does not exist until you publish it.**
Creating a depot leaves a red "У цьому продукті є неопубліковані зміни" banner
and the Публікація tab un-pressed. Until it is pressed the build server cannot
see the depot. Publishing app config does NOT release the game — the page says
so: *"Ця дія не опублікує саму гру, якщо вона все ще в тестовому режимі."*

**The number the app-creation dialog prints is not the appid.** It says
"Created store item '1345390'", and that is the STORE ITEM. The appid is
5334460 and the dialog never shows it; it is in the title of
`/apps/view/5334460` and in the "Steamworks admin" link on the applications
list. STEAM_APPID was set to the store item id for a week on the strength of
that dialog. A depot id is derived from the appid, and an appid that is not
yours belongs to somebody else's app.

The page has to be public a fortnight before release, so it must be submitted
and through review well inside October for the 26th to be real.

**steamcmd on macOS fails twice before it works**, and neither failure names
its cause. Homebrew's cask arrives quarantined, so the first run aborts with
`Abort trap: 6` and the second with `Fatal Error: Failed to load
steamconsole.dylib` — Gatekeeper refusing to load unsigned frameworks Valve
does not sign for distribution outside the Steam client. Finder offers to move
`Breakpad.framework` to the Bin; do not, that deletes part of the install.

```bash
xattr -dr com.apple.quarantine /opt/homebrew/Caskroom/steamcmd
```

One `Permission denied` on `.homebrew-command-wrappers/steamcmd` is expected
and harmless: the file is read-only and carries no quarantine flag to remove.

---

## Read this first: Steam is not itch, in three ways that cost time

**It costs $100 per app.** Recoupable against $1,000 of revenue, which a free
game will never reach, so treat it as spent. Valve also requires bank details
and tax forms (a W-8BEN if you are outside the US) before the app can be
released **even though the game is free**. There is no way to skip that step and
no donate button on Steam to justify it — funding stays on GitHub Sponsors and
itch.

**There is a 30-day wall.** Steam will not let an app release until 30 days
after the app fee clears, and the store page has to be public for at least two
weeks before the release date. So the *next* version cannot be the Steam launch.
What it can be is the first build sitting on a private Steam branch while the
page is in review — which is worth doing, because the first upload is the first
real proof the depots are configured correctly.

**Valve reviews things.** The store page and the first build both, a few
business days each. Neither is a formality and both can come back with notes.

Add it up: from paying the fee to a public page is about six weeks of calendar,
most of it waiting. Nothing in this repository shortens it.

---

## 1. Become a Steamworks partner

Your ordinary Steam account is the right starting point — partner signup runs on
top of it rather than beside it.

1. <https://partner.steamgames.com/> → **Sign up**, using the Steam account you
   already have.
2. Digital distribution agreement, identity verification, then the tax and bank
   sections. All of it is yours to fill in; none of it can be automated and none
   of it should be shared.
3. Pay the $100 app fee. An **appid** appears once it clears.

Write the appid down. Everything below refers to it.

---

## 2. Create the app and its depots

**Steamworks → your app → Edit Steamworks Settings.**

| Depot | Name | OS | Suggested id |
|---|---|---|---|
| Windows | OpenDoctrines Windows | Windows | `appid + 1` |
| Linux | OpenDoctrines Linux | Linux | `appid + 2` |

`appid + 1` is the depot Steamworks creates for a new app on its own; the second
you add. If yours came out in another order, set `STEAM_DEPOT_WINDOWS` and
`STEAM_DEPOT_LINUX` (below) rather than renumbering anything — a depot id that
is not yours belongs to somebody else's app, and the push fails outright.

**For this app they came out as the table says: 5334461 Windows, 5334462 Linux
+ SteamOS**, and both variables are set, so the workflow no longer derives them.
It used to default to appid+1 / appid+2 and that guess is what this file warned
about: 5334462 did not exist until 5 Dec 2026, and a build script naming a depot
the app does not own is refused as a unit, because "initialize build on server"
covers the whole appbuild rather than one depot.

Give each depot an OS (the dropdown, not the name) or every player downloads
every platform's binaries, and remember a new depot belongs to **no package**
until you add it to one — Steamworks says so on the depots page, and a depot
outside every package uploads fine and installs nowhere.

### Launch options

**Installation → General Installation → Launch Options.** Without these Steam
installs the game and has no idea how to start it.

| Executable | Arguments | OS |
|---|---|---|
| `OpenDoctrines.exe` | *(none)* | Windows |
| `OpenDoctrines` | *(none)* | Linux |

The depot root is the install directory, so those are the paths exactly as
`package.py` lays them out — no subfolder.

### No macOS, no browser build, no Android

Say this out loud on the store page rather than letting a Mac owner find out
after buying in:

- **macOS** — Steam requires macOS builds to be signed *and* notarized, and this
  project ships neither. It also wants one universal binary where we build arm64
  and x64 separately, so the two would need `lipo`-ing together first. Both are
  solvable; neither is solved. Mac players keep the zips and the `.dmg` from
  GitHub and itch.io.
- **The browser build** has no Steam equivalent at all. It stays on itch, which
  is the only place anyone can try the game without downloading it.
- **The APK** likewise.

---

## 3. The CI credential

itch needs one API key. Steam needs a **sealed login session**, which is fussier
and expires on Valve's schedule rather than yours.

Make a **separate builder account** — not the partner account you log into the
website with. Give it access to this app only, in **Users & Permissions**. A CI
credential that can publish one app is a much smaller problem than one that can
publish everything and change the bank details.

Grant it exactly two permissions, both of which the uploading doc requires:

| | |
|---|---|
| **Edit App Metadata** | Зміна метаданих застосунку |
| **Publish App Changes To Steam** | Публікація змін застосунку в Steam |

Nothing else — not Generate Steam Keys, not View Financial Info, and none of the
three publisher-wide permissions. The second one does mean a leaked token could
promote a build as well as upload one; the workflow passes an empty `setlive`
so CI never does, and the permission is not optional.

An invited user also has to accept from the **right Steam account** — the invite
binds to whoever is signed in when the link is opened — and then be approved by
an administrator. `/pub/userinvitehistory/<pub>` shows both states, and
`/pub/user/<pub>/<id>/` confirms the account id, which must match the
`[U:1:<id>]` steamcmd prints on login.

Then, once, on your own machine — **and not into the Steam directory you
already have**:

```bash
mkdir -p ~/.steam-od-builder
HOME=~/.steam-od-builder steamcmd +login od_builder +quit
```

Type the password and the Steam Guard code. On success steamcmd writes a
`config.vdf` holding a refresh token, and the secret is that file:

```bash
base64 -i ~/.steam-od-builder/Library/Application\ Support/Steam/config/config.vdf \
  | gh secret set STEAM_CONFIG_VDF
```

**Why the separate HOME, and not the default path.** steamcmd shares its
directory with the desktop Steam client. On a machine where you are also
signed in to Steam normally, `~/Library/Application Support/Steam/config/config.vdf`
holds *your own* account — its SteamID, its sentry file, its session — and
base64ing the whole thing into a repository secret uploads that too. Which is
precisely the blast radius the separate builder account exists to avoid, so
the two instructions were cancelling out. A clean HOME gives steamcmd a root
of its own, and the resulting file has one account in it and nothing else.
Check before you upload:

```bash
grep -c '<your own steam login>' ~/.steam-od-builder/Library/Application\ Support/Steam/config/config.vdf
```

Zero, or start again. On Linux the isolated path is
`~/.steam-od-builder/Steam/config/config.vdf`.

**It will expire.** Not on a schedule you control, and the symptom is a release
whose very last step fails after everything else has published. That is exactly
what `.github/workflows/check-steam.yml` is for — run it before you tag, the way
`check-itch.yml` exists for the same reason. If it reports a Steam Guard prompt,
redo the two commands above.

### Variables and secrets

| Name | Kind | Example | Absent means |
|---|---|---|---|
| `STEAM_APPID` | variable | `3401230` | Steam step skips with a warning |
| `STEAM_USERNAME` | variable | `od_builder` | Steam step skips with a warning |
| `STEAM_CONFIG_VDF` | **secret** | base64 blob | Steam step skips with a warning |
| `STEAM_DEPOT_WINDOWS` | variable | `3401231` | defaults to appid + 1 |
| `STEAM_DEPOT_LINUX` | variable | `3401232` | defaults to appid + 2 |
| `STEAM_BRANCH` | variable | *(empty)* | uploads without promoting |

```bash
gh variable set STEAM_APPID --body 3401230
gh variable set STEAM_USERNAME --body od_builder
```

Missing Steam configuration **warns and does not fail the release**, the same
bargain the itch push makes: a storefront that is not set up yet is not a reason
to withhold a GitHub release that has already been built, tested and approved.

---

## 4. Store art

Steam has no theme panel. There are no colours to pick, no fonts, no background
behind the text column — the capsules and the screenshots are the whole of the
page's appearance, which makes them matter more here than the equivalents do on
itch.

Every size below is **required and exact**. Steam rejects a capsule that is one
pixel out rather than scaling it.

| Capsule | Size | Where it appears |
|---|---|---|
| Header | 460×215 | search, library, wishlists — the one seen most |
| Small | 231×87 | search results |
| Main | 616×353 | front page, "more like this" |
| Vertical | 374×448 | front-page carousel |
| Library | 600×900 | the player's own library grid |
| Library hero | 3840×1240 | across the top of the library page |
| Library logo | 1280×720 | the wordmark, **transparent**, over the hero |
| Page background | 1438×810 | behind the store page |

`tools/banner.py` builds all but the logo, and `tools/steam-logo.py` builds
that one — it is the wordmark on transparency rather than a map crop, so it
does not belong in the same tool:

```bash
python3 tools/banner.py --size steam-header   --region europe --out-dir docs/steam
python3 tools/banner.py --size steam-main     --region europe --out-dir docs/steam
python3 tools/banner.py --size steam-hero     --region atlantic --out-dir docs/steam
python3 tools/banner.py --size steam-vertical --region atlas --out-dir docs/steam
python3 tools/banner.py --size steam-library  --region atlas --out-dir docs/steam
```

`--region atlas` for the two portrait capsules — the North Cape down to the Gulf
of Guinea, cut to roughly the shape of the 374×448 capsule already. Ask for a
portrait capsule from `europe` instead and the aspect trim throws away the outer
columns, leaving a sliver of the Baltic; ask for one from a region far *taller*
than the capsule and it trims the top and bottom instead, which is how the first
attempt at this came out as a picture of the Sahara with Europe cut off.

Each command writes two files — `banner-<size>.png` with the wordmark and
`-plain.png` without. Use the titled one everywhere except the library hero,
which sits *behind* the separate logo and must not have a second wordmark on it.

For the **231×87 small capsule**, check it at actual size before uploading.
The wordmark used to be the illegible part rather than the map: it is a pixel
font lifted from the menu, and the 42%-of-width rule gave it eleven pixels of
height for thirteen glyphs, at which point the strokes fall between output
pixels and no resampling filter can save them. `banner.py` now floors the mark
at 22 pixels tall, which moves the small and vertical capsules and leaves
every larger one identical. If it still does not read, crop tighter rather
than shipping something illegible.

For the **library logo**, run `python3 tools/steam-logo.py`. It imports
`tools/itch-cover.py`, which lifts the wordmark pixel-for-pixel out of the
game's own menu and masks every pixel that is not a gold stroke to
transparent, and centres it on the 1280×720 canvas at two thirds width. The
margin is deliberate: Steam scales and places the logo over the hero from the
library settings, and a wordmark that already fills its canvas can only be
made smaller there.

### Screenshots

The same seven from `docs/img/` that `docs/itch/README.md` lists, in the same
order, `world-map.png` first. Steam wants at least five and prefers 1920×1080.
Regenerate with `tools/screenshots.sh` when the UI changes; the page and the
game do not otherwise stay in step.

### A trailer

Steam pages without one convert badly, and `docs/img/timelapse-political.gif` is
the most persuasive thing this project has. Steam takes video, not GIF.

---

## 5. The description

**Not `docs/itch/description.html`.** Steam's editor is **BBCode** — `[h2]`,
`[list]`, `[b]` — so pasted HTML arrives as literal tags. The copy is worth
keeping identical in substance; only the markup is rewritten.

Keep the "What is not finished" section. It is the part of the page that earns
trust, and it earns more of it on a storefront than on itch.

Add one line the itch page does not need: **macOS is not on Steam**, per section
2 above.

---

## 6. What CI does on release day

`.github/workflows/release-game.yml` gains a `steam` job after `publish`:

1. Extracts the Windows and Linux zips and drops a `MANAGED` marker in each —
   Steam owns the install and updates it, so the in-game updater must hold off.
   Same reasoning as the itch push. See `GameUpdates::managedInstall()`.
2. Substitutes the appid, depot ids and content paths into
   `packaging/steam/app_build.vdf`.
3. Runs `steamcmd +run_app_build`.

**It uploads; it does not promote.** The build lands in Steamworks and sits
there. You set it live on a branch by hand, which is one step less automatic
than the itch push on purpose: Valve reviews the first build before it can go
anywhere, and a build set live on `default` reaches every owner within minutes
with no undo except shipping again.

Once the app is out of review and you want promotion in CI, set `STEAM_BRANCH`.
Use `beta` first. `default` only when you mean it.

---

## 7. Before you release

- Run `check-steam.yml` — before tagging, not after.
- Push a build to a **beta branch** and install it through the Steam client on a
  machine that has never had the game. That is the only way to catch a depot
  whose root is one level off: the upload succeeds, and Steam installs a folder
  the launch option cannot start.
- Confirm the in-game update screen says updates are managed. If it offers to
  update itself, the `MANAGED` marker did not reach the depot.
- Check `data/audio/` is in the install. It is on the allowlist, but a silent
  game is the failure that does not announce itself.
- Read "What is not finished" once more and make sure it is still true.
