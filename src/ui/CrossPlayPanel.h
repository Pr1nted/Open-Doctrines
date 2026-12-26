#pragma once
// Cross-play with Greater Diplomacy 5, through the Mygrant library
// (github.com/Pr1nted/mygrant). A small modal panel opened from the multiplayer
// Join screen ("Join a Greater Diplomacy 5 game") and from the host's console
// ("Seat a Greater Diplomacy 5 player"). Mygrant adds no mechanics to either
// game; this file only drives its four calls: prepare, start, status, stop.
//
// Everything is compiled only with OD_ENABLE_ODMCL (never in the browser build).

#ifdef OD_ENABLE_ODMCL

#include <functional>

#include "raylib.h"
#include <string>

namespace crossplay {

struct Context {
    std::string odDir;                          // the install holding data/STDmaps
    std::string workDir;                        // where prepared data is kept
    std::string gd5Dir;                         // remembered in the config
    int         hostPort = 0;                   // host: the OD host's own port
    std::string playerName;
    std::function<void(const std::string&)> saveGd5Dir;
    std::function<void(const std::string&)> connectLocal;   // join: OD dials this ws:// url
};

enum class Mode { Closed, Join, Host };

/** The panel is open, and so owns the keyboard and the mouse. */
bool isOpen();
bool sessionRunning();
void openJoin(const Context& ctx);
void openHost(const Context& ctx);
/** Draws the panel (when open) and handles its input. Call last in the frame. */
void draw(int screenW, int screenH, Vector2 mouse, bool click);
/** Stops any session and closes the panel. Safe to call at any time. */
void stop();
/** One line for the lobby: the session's state, or "" when none runs. */
std::string statusLine();

}  // namespace crossplay

#endif
