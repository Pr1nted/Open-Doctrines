#pragma once
// ─── .odmenu <-> JSON ─────────────────────────────────────────────────────
//
// A theme on disk is JSON (theme.json plus one file per screen; MenuArchive
// assembles them into one document with a "screens" object). Three jobs:
//
//   merge()  INHERITANCE. A theme lists only what it changes; everything else
//            comes from its base. Done on the JSON, before parsing, so it
//            needs no "is this field set" bookkeeping in the model:
//              - objects merge key by key, recursively;
//              - "elements" and "children" arrays merge BY "id": a child
//                entry with a base entry's id overrides that entry's fields,
//                a new id is appended (or placed by "after"/"before": an id),
//                and "remove": true deletes the base entry;
//              - any other array is replaced whole.
//   parse()  JSON -> Theme, collecting every problem rather than stopping at
//            the first, each with the path to it. Errors refuse the theme;
//            warnings (an unknown key, say -- a newer theme's field) do not.
//   write()  Theme -> JSON, writing only what differs from the defaults so a
//            saved theme reads like one written by hand. The editor saves
//            through this.
#include "MenuModel.h"
#include "../json.hpp"

#include <string>
#include <vector>

namespace odmenu {

struct Problems {
    std::vector<std::string> errors, warnings;
    bool ok() const { return errors.empty(); }
};

/// `child` over `base`. Neither is modified.
nlohmann::json merge(const nlohmann::json& base, const nlohmann::json& child);

/// One merged theme document -> Theme. False if there was any error.
bool parse(const nlohmann::json& j, Theme& out, Problems& p);

/// The whole theme, defaults omitted. Screens are under "screens".
nlohmann::json write(const Theme& t);
nlohmann::json writeScreen(const Screen& s);
nlohmann::json writeElement(const Element& e);

}  // namespace odmenu
