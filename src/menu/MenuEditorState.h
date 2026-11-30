#pragma once
// The visual menu editor's state (src/Game_MenuEditor.cpp). In a header only so
// Game's destructor, in Game.cpp, can see the type it owns.
#include "../json.hpp"
#include "MenuModel.h"
#include "raylib.h"

#include <set>
#include <string>
#include <vector>

struct MenuEditorState {
    std::string themeName;
    std::string screenId = "main";
    std::string sel;                     // selected element id
    std::set<std::string> baseIds;       // ids the base theme defines, per screen "screen/id"
    std::vector<nlohmann::json> undo, redo;        // snapshots of the edited screen
    bool dirty = false;
    bool dirtyBefore = false;            // before a press that may turn out to be only a selection
    // Dragging: 0 none, 1 move, 2 resize.
    int drag = 0;
    Vector2 dragFrom{};
    odmenu::Len x0, y0, w0, h0;
    float parentW = 0, parentH = 0;
    // The inspector's text field being typed in, and its text.
    int field = -1;
    std::string fieldText;
    std::string note;
    bool noteBad = false;
    float noteT = 0;
};
