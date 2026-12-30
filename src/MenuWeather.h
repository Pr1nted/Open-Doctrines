#pragma once
// What falls past the menu on a few days of the year, and where it ends up.
//
// Snow settles into drifts, confetti into heaps, and bats hang from whatever
// they can find. The cursor pushes all of it about. None of it knows what a
// button is: each frame the menu says which LEDGES it drew, so the classic
// menu, New Age and anybody's own theme all collect weather without this file
// hearing about any of them.
//
// Only the upper half of the screen holds anything. Below that it all falls
// straight past and out at the bottom.
//
// No raylib here, so tests/menu_weather_test.cpp can run it without a window.
// Drawing is in Game_Weather.cpp.
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace odweather {

enum class Kind : uint8_t { None, Snow, Confetti, Bats };

/// Something on the screen with a top to settle on or an underside to hang from.
struct Ledge {
    uint32_t id = 0;            // the same thing keeps its id from frame to frame
    float x = 0, top = 0, w = 0, bottom = 0;
    bool catches = true;        // nothing directly above it
    bool hangs = true;          // nothing directly below it
    float deepest = 13.0f;      // how high a drift may stand on it
};
uint32_t ledgeId(const std::string& name);

struct Mote {                   // a snowflake or a piece of confetti in the air
    float x = 0, y = 0, vx = 0, vy = 0;
    float size = 2, spin = 0, spinRate = 0, age = 0;
    uint8_t r = 255, g = 255, b = 255;
    bool front = false;         // before the menu; only these land on it
};
struct Scrap {                  // confetti at rest; x and y from its ledge's corner
    float x = 0, y = 0;
    float size = 3, spin = 0;
    uint8_t r = 255, g = 255, b = 255;
};
struct Bat {
    float x = 0, y = 0, vx = 0, vy = 0;
    float size = 5, phase = 0;
    float goalX = 0, goalY = 0; // where it is flying; an offset along the ledge once chosen
    float timer = 0;            // until it changes its mind, or, startled, until it goes
    uint32_t ledge = 0;         // hanging from, or heading for
    bool roosting = false, startled = false;
};
struct Pile {
    Ledge at;
    std::vector<float> snow;    // height of each column, kColumn wide or a little less
    std::vector<Scrap> scraps;
    float shed = 0;             // snow pushed over the edge, not yet a flake
};

class Weather {
public:
    static constexpr float kColumn = 4.0f;
    static constexpr uint32_t kCeiling = 2;

    void setKind(const std::string& fall);
    Kind kind() const { return m_kind; }

    /// One frame. `ledges` are what the menu drew last; one that is missing has
    /// gone, and what lay on it falls.
    void step(float dt, float screenW, float screenH, const std::vector<Ledge>& ledges,
              float mouseX, float mouseY, bool mouseHere);

    const std::vector<Mote>& motes() const { return m_motes; }
    const std::vector<Bat>& bats() const { return m_bats; }
    const std::unordered_map<uint32_t, Pile>& piles() const { return m_piles; }

private:
    float rnd() ;                                   // 0..1
    float rnd(float a, float b) { return a + (b - a) * rnd(); }
    void spawn(bool anywhere);
    void syncPiles(const std::vector<Ledge>& ledges);
    void crumble(Pile& p);
    void moveMotes(float dt);
    void land(Pile& p, const Mote& m);
    void settleSnow(Pile& p);
    void stackScraps(Pile& p, float dt);
    void sweep(Pile& p, float dt);
    void stepBats(float dt);
    float surface(const Pile& p, float x) const;    // screen y of what lies there
    float maxHeight(const Pile& p, float x) const;

    Kind m_kind = Kind::None;
    std::vector<Mote> m_motes;
    std::vector<Bat> m_bats;
    std::unordered_map<uint32_t, Pile> m_piles;
    float m_w = 0, m_h = 0, m_time = 0, m_carry = 0;
    float m_mx = 0, m_my = 0, m_mvx = 0, m_mvy = 0;
    bool m_mouse = false, m_primed = false;
    uint32_t m_rng = 0x9E3779B9u;                   // its own: rand() belongs to the game
};

}  // namespace odweather
