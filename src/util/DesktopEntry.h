#pragma once
#include <string>

namespace od {

// The game's freedesktop launcher entry, for a copy that was unzipped rather
// than installed: ~/.local/share/applications/io.github.Pr1nted.OpenDoctrines.desktop
// (under $XDG_DATA_HOME if set), naming this binary and its icon.
//
// WHY. A Wayland compositor finds a window's icon and name through the desktop
// entry whose name matches the window's app id. KDE also accepts an icon sent
// by the window itself (xdg-toplevel-icon, see Game::init); GNOME does not, so
// without an entry an unzipped copy shows a generic icon there. The entry also
// puts the game in the application menu, which a zip otherwise never does.
//
// What it will NOT do:
//  - write inside Flatpak or Snap, whose packages carry their own entry;
//  - shadow a system-wide entry (a distro or user-installed package);
//  - overwrite an entry it did not write (no X-OpenDoctrines-Generated line);
//  - put back an entry the player deleted (`alreadyWritten` says it existed).
// It rewrites only when the text changed, e.g. the game folder moved.
//
// Linux and the BSDs only; a no-op elsewhere. Returns true when it wrote the
// file this call, so the caller can remember that it once existed.
bool ensureDesktopEntry(const std::string& exePath, const std::string& iconPath,
                        bool alreadyWritten);

}  // namespace od
