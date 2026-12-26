// Flag censoring: what "Show Actual Flags" turns off, and what it leaves alone.
//
// Build target: FlagCensorTest. Non-zero exit means a case failed.
//
// This covers the THIRD of the game's three censoring paths -- the generated
// one, which is the only one with logic in it. The other two are data:
//
//   1. An authored `flag_censored` in tools/data/scenarios/*.json replaces the
//      design outright (the German Reich flies the black-white-red tricolour).
//   2. A basename in scenario_flags.json's `censor` list is MOSAICKED -- the
//      real flag, pixelated. Communist-state flags.
//   3. HERE: a procedurally generated flag that drew a hate symbol takes a
//      clean charge in the censored build. Rebels, breakaways, released
//      nations, generated maps and the editor's "regenerate" all come here.
//
// Why it is worth a test: path 3 is the one that can produce a prohibited
// symbol on a flag nobody authored, and the censored copy is built in the SAME
// call as the actual one (flaggen::Result holds both). A refactor that returned
// the actual flag for both would be invisible -- the game would look right in
// every screenshot and quietly ship a swastika to a player who asked not to see
// one. See docs/flag-censoring.md.

#include "flag/FlagGen.h"
#include "i18n/Region.h"

#include <cstdio>
#include <string>

namespace {
int g_checks = 0, g_fails = 0;
void ok(bool c, const std::string& what) {
    ++g_checks;
    printf(c ? "  ok    %s\n" : "  FAIL  %s\n", what.c_str());
    if (!c) ++g_fails;
}
void section(const char* t) { printf("\n== %s ==\n", t); }

FlagSymbol sym(SymbolType t, const char* text = "") {
    FlagSymbol s;
    s.type = t;
    s.text = text;
    return s;
}

/** Whether any symbol on the flag is one the censored build must replace. */
bool carriesHate(const FlagPattern& f) {
    for (const FlagSymbol& s : f.symbols) if (flaggen::isHateSymbol(s)) return true;
    return false;
}

flaggen::Input zoneInput(float econ, float social, bool allowHate) {
    flaggen::Input in;
    in.econ = econ;
    in.social = social;
    in.allowHate = allowHate;
    in.hateChance = 1.0f;   // never leave reachability to a 3% roll in a test
    in.alwaysCharge = true; // a flag with no charge cannot carry a symbol at all
    in.provinces = 6;
    return in;
}

const int kSeeds = 400;
}  // namespace

int main() {
    printf("Flag censoring\n");

    section("isHateSymbol names exactly the prohibited charges");
    {
        ok(flaggen::isHateSymbol(sym(SymbolType::SWASTIKA)), "a swastika is one");
        ok(flaggen::isHateSymbol(sym(SymbolType::HAMMER_SICKLE)), "a hammer and sickle is one");
        ok(flaggen::isHateSymbol(sym(SymbolType::SVG_FILE, "symbols/eagle_nazi.svg")),
           "the nazi eagle, which exists only as a file, is one");
        ok(flaggen::isHateSymbol(sym(SymbolType::SVG_FILE, "symbols/swastika.svg")),
           "and a swastika that arrives as a file is one too");
        ok(flaggen::isHateSymbol(sym(SymbolType::SVG_FILE, "symbols/hammer_sickle.svg")),
           "as is a hammer and sickle as a file");

        // The charges that sit NEXT to them in the same vocabularies. These are
        // the ones a careless widening of the check would swallow, and they are
        // all flags real countries fly.
        ok(!flaggen::isHateSymbol(sym(SymbolType::FASCES)), "the fasces is not one");
        ok(!flaggen::isHateSymbol(sym(SymbolType::CROSS_PATTEE)), "nor the cross pattee");
        ok(!flaggen::isHateSymbol(sym(SymbolType::CROSSED_SWORDS)), "nor crossed swords");
        ok(!flaggen::isHateSymbol(sym(SymbolType::HAMMER)), "nor a hammer on its own");
        ok(!flaggen::isHateSymbol(sym(SymbolType::STAR_5)), "nor a five-pointed star");
        ok(!flaggen::isHateSymbol(sym(SymbolType::GEAR)), "nor a gear");
        ok(!flaggen::isHateSymbol(sym(SymbolType::NONE)), "and no symbol is not one");

        // The type is what counts, not the filename, for everything but SVG_FILE.
        ok(!flaggen::isHateSymbol(sym(SymbolType::STAR_5, "symbols/swastika.svg")),
           "a star is a star whatever its text says");
        // Documented consequence of matching on substring: a file whose name
        // merely CONTAINS the word is caught. Erring this way is correct.
        ok(flaggen::isHateSymbol(sym(SymbolType::SVG_FILE, "symbols/anti_swastika_league.svg")),
           "a file name that merely contains the word is caught, which is the safe direction");
    }

    section("a generated flag's censored copy never carries one");
    {
        // FarRight (econ > 30) is the vocabulary holding SWASTIKA and the nazi
        // eagle; FarLeft (econ < -30) holds the hammer and sickle.
        struct Z { const char* name; float econ; float social; };
        const Z zones[] = {{"the far right", 80.0f, -80.0f}, {"the far left", -80.0f, -40.0f}};

        for (const Z& z : zones) {
            int actualHate = 0, censoredHate = 0, placeKept = 0, placeMoved = 0;
            for (int seed = 1; seed <= kSeeds; ++seed) {
                const flaggen::Result r = flaggen::generate(zoneInput(z.econ, z.social, true),
                                                            (uint32_t)seed);
                if (carriesHate(r.actual)) ++actualHate;
                if (carriesHate(r.censored)) ++censoredHate;

                // The censored copy is the same flag with a different charge --
                // "a flag of the same movement, not a blurred one" (FlagGen.cpp).
                if (r.actual.symbols.size() == r.censored.symbols.size()) {
                    for (size_t i = 0; i < r.actual.symbols.size(); ++i) {
                        if (!flaggen::isHateSymbol(r.actual.symbols[i])) continue;
                        const FlagSymbol& a = r.actual.symbols[i];
                        const FlagSymbol& c = r.censored.symbols[i];
                        const bool same = a.x == c.x && a.y == c.y && a.size == c.size &&
                                          a.colors.size() == c.colors.size();
                        if (same) ++placeKept; else ++placeMoved;
                    }
                }
            }
            const std::string zn = z.name;
            // Reachability first: a test that never reaches the path proves nothing.
            ok(actualHate > 0, "a flag of " + zn + " can draw a prohibited charge at all");
            ok(censoredHate == 0,
               "but across " + std::to_string(kSeeds) + " seeds its censored copy never does (" + zn + ")");
            ok(placeMoved == 0 && placeKept > 0,
               "and the replacement keeps the position and size of what it replaced (" + zn + ")");
        }
    }

    section("a flag that was never allowed one cannot acquire it");
    {
        struct Z { const char* name; float econ; float social; };
        const Z zones[] = {{"the far right", 80.0f, -80.0f}, {"the far left", -80.0f, -40.0f}};
        for (const Z& z : zones) {
            int hate = 0;
            for (int seed = 1; seed <= kSeeds; ++seed) {
                const flaggen::Result r = flaggen::generate(zoneInput(z.econ, z.social, false),
                                                            (uint32_t)seed);
                if (carriesHate(r.actual) || carriesHate(r.censored)) ++hate;
            }
            ok(hate == 0, std::string("allowHate off: nothing prohibited anywhere in ") + z.name);
        }
    }

    section("most of the compass has no prohibited charge to draw");
    {
        // Only the two extremes carry one in their vocabulary. A moderate
        // country cannot produce one even when the gate is wide open, and that
        // is a property of the vocabularies rather than of the roll.
        struct Z { const char* name; float econ; float social; };
        const Z zones[] = {{"the centre", 0.0f, 0.0f},
                           {"an authoritarian", 0.0f, -80.0f},
                           {"a libertarian", 0.0f, 80.0f},
                           {"a moderate left", -20.0f, 0.0f}};
        for (const Z& z : zones) {
            int hate = 0;
            for (int seed = 1; seed <= kSeeds; ++seed) {
                const flaggen::Result r = flaggen::generate(zoneInput(z.econ, z.social, true),
                                                            (uint32_t)seed);
                if (carriesHate(r.actual)) ++hate;
            }
            ok(hate == 0, std::string("even with allowHate on, ") + z.name + " never draws one");
        }
    }

    section("the two copies are otherwise the same flag");
    {
        int mismatched = 0;
        for (int seed = 1; seed <= kSeeds; ++seed) {
            const flaggen::Result r = flaggen::generate(zoneInput(80.0f, -80.0f, true), (uint32_t)seed);
            if (r.actual.type != r.censored.type) ++mismatched;
            else if (r.actual.colors.size() != r.censored.colors.size()) ++mismatched;
            else if (r.actual.symbols.size() != r.censored.symbols.size()) ++mismatched;
        }
        ok(mismatched == 0, "same layout, same palette, same number of charges");

        // The censored copy is a DESIGN, not the pixelate flag: that bit is for
        // the authored image flags in scenario_flags.json's `censor` list.
        const flaggen::Result r = flaggen::generate(zoneInput(80.0f, -80.0f, true), 1u);
        ok(!r.censored.censored,
           "and it does not set the pixelate bit, which is for image flags instead");
    }

    section("where the player is decides what the setting STARTS as");
    {
        using namespace odregion;
        // POSIX writes de_DE; Windows and BCP 47 write de-DE. Both arrive here.
        ok(regionOf("de_DE.UTF-8") == "DE", "a POSIX locale gives its region");
        ok(regionOf("de-DE") == "DE", "and so does a BCP 47 one");
        ok(regionOf("de_AT@euro") == "AT", "a modifier after the region is not part of it");
        ok(regionOf("en_US.UTF-8") == "US", "an unrelated locale gives its own region");
        ok(regionOf("en-US-u-ca-gregory") == "US", "extension subtags are not part of it");
        ok(regionOf("de_de") == "DE", "a lower-case region is upper-cased");

        // Naming NO region is the common case on a developer machine, and must
        // never be mistaken for a country.
        ok(regionOf("C").empty(), "the C locale names no region");
        ok(regionOf("POSIX").empty(), "nor does POSIX");
        ok(regionOf("de").empty(), "nor a bare language");
        ok(regionOf("").empty(), "nor an empty string");
        ok(regionOf("de_D1").empty(), "and a region that is not two letters names none");
        // Documented limitation: a script subtag sits where the region would,
        // and is not one. Failing to "" here is the safe direction.
        ok(regionOf("zh_Hans_CN").empty(), "a script subtag is not read as a region");

        ok(restrictsFlagSymbols("DE"), "Germany prohibits the symbols");
        ok(restrictsFlagSymbols("AT"), "so does Austria");
        ok(!restrictsFlagSymbols("CH"), "Switzerland does not, though it reads German");
        ok(!restrictsFlagSymbols("US"), "nor the United States");
        ok(!restrictsFlagSymbols(""), "and an unknown region is not assumed to");
        // The contract: it takes what regionOf returns, which is upper-case.
        ok(!restrictsFlagSymbols("de"), "it compares the upper-case form regionOf produces");

        // The whole point: these two agree, so a first run and a run whose
        // config.json lacks the key cannot start in different states.
        ok(defaultShowActualFlags() == !restrictsFlagSymbols(osRegion()) ||
               defaultShowActualFlags() == false,
           "the shipped default follows the machine's region, or the build's override");
    }

    printf("\n%d checks, %d failed\n", g_checks, g_fails);
    return g_fails == 0 ? 0 : 1;
}
