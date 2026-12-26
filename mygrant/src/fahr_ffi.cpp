// C++ mirror of the microFahr translation core (fahr/*.mfahr).
// Each function matches its .mfahr counterpart line for line.

#include "fahr_ffi.h"
#include <cstring>
#include <algorithm>

namespace mygrant::fahr {

// --- field_scale.mfahr -------------------------------------------------------

static constexpr int64_t OD_IND_MAX       = 10;
static constexpr int64_t GD5_IND_MIN      = 1;
static constexpr int64_t GD5_IND_MAX      = 20;
static constexpr int64_t OD_FORT_MAX      = 5;
static constexpr int64_t GD5_FORT_MIN     = 1;
static constexpr int64_t GD5_FORT_MAX     = 20;
static constexpr int64_t OD_COMPASS_MIN   = -100;
static constexpr int64_t OD_COMPASS_MAX   = 100;
static constexpr int64_t GD5_COMPASS_MIN  = -10;
static constexpr int64_t GD5_COMPASS_MAX  = 10;

int64_t scale_industry_od_to_gd5(int64_t val) {
    int64_t r = val * 2;
    if (r < GD5_IND_MIN) return GD5_IND_MIN;
    if (r > GD5_IND_MAX) return GD5_IND_MAX;
    return r;
}

int64_t scale_industry_gd5_to_od(int64_t val) {
    int64_t r = val / 2;
    if (r > OD_IND_MAX) return OD_IND_MAX;
    return r;
}

int64_t scale_fort_od_to_gd5(int64_t val) {
    int64_t r = val * 4;
    if (r < GD5_FORT_MIN) return GD5_FORT_MIN;
    if (r > GD5_FORT_MAX) return GD5_FORT_MAX;
    return r;
}

int64_t scale_fort_gd5_to_od(int64_t val) {
    int64_t r = val / 4;
    if (r > OD_FORT_MAX) return OD_FORT_MAX;
    return r;
}

int64_t scale_compass_od_to_gd5(int64_t val) {
    int64_t r = val / 10;
    if (r < GD5_COMPASS_MIN) return GD5_COMPASS_MIN;
    if (r > GD5_COMPASS_MAX) return GD5_COMPASS_MAX;
    return r;
}

int64_t scale_compass_gd5_to_od(int64_t val) {
    int64_t r = val * 10;
    if (r < OD_COMPASS_MIN) return OD_COMPASS_MIN;
    if (r > OD_COMPASS_MAX) return OD_COMPASS_MAX;
    return r;
}

// Relations.
static constexpr int64_t REL_WAR       = 0;
static constexpr int64_t REL_ALLIANCE  = 1;
static constexpr int64_t REL_GUARANTEE = 2;
static constexpr int64_t REL_NAP       = 3;
static constexpr int64_t REL_NEUTRAL   = 4;
static constexpr int64_t GD5_REL_WAR      = 0;
static constexpr int64_t GD5_REL_ALLIANCE = 1;
static constexpr int64_t GD5_REL_NEUTRAL  = 2;

int64_t relation_od_to_gd5(int64_t r) {
    if (r == REL_WAR) return GD5_REL_WAR;
    if (r == REL_ALLIANCE) return GD5_REL_ALLIANCE;
    if (r == REL_GUARANTEE) return GD5_REL_ALLIANCE;
    if (r == REL_NAP) return GD5_REL_NEUTRAL;
    return GD5_REL_NEUTRAL;
}

int64_t relation_gd5_to_od(int64_t r) {
    if (r == GD5_REL_WAR) return REL_WAR;
    if (r == GD5_REL_ALLIANCE) return REL_ALLIANCE;
    return REL_NEUTRAL;
}

// --- validate.mfahr ----------------------------------------------------------

static constexpr int64_t MAX_OD_FRAME  = 16777216;
static constexpr int64_t MAX_GD5_FRAME = 67108864;
static constexpr int64_t GD5_PROTOCOL_VERSION = 1;

int64_t validate_od_frame(int64_t frame_len) {
    if (frame_len < 6) return ERR_TOO_SHORT;
    if (frame_len > MAX_OD_FRAME) return ERR_TOO_LONG;
    return ERR_NONE;
}

int64_t validate_gd5_envelope(int64_t payload_len) {
    if (payload_len < 0) return ERR_TOO_SHORT;
    if (payload_len > MAX_GD5_FRAME) return ERR_TOO_LONG;
    return ERR_NONE;
}

// --- translate.mfahr ---------------------------------------------------------

static constexpr int64_t OD_HELLO         = 1;
static constexpr int64_t OD_ORDERS        = 2;
static constexpr int64_t OD_READY         = 3;
static constexpr int64_t OD_CHAT          = 4;
static constexpr int64_t OD_CLAIM_COUNTRY = 6;
static constexpr int64_t OD_WITHDRAW      = 9;
static constexpr int64_t OD_MAIL          = 13;
static constexpr int64_t OD_KICK_SRV      = 70;

static constexpr int64_t OD_WELCOME       = 64;
static constexpr int64_t OD_REJECT        = 65;
static constexpr int64_t OD_SNAPSHOT      = 66;
static constexpr int64_t OD_DELTA         = 67;
static constexpr int64_t OD_CHAT_FROM     = 72;

static constexpr int64_t GD5_JOIN           = 1;
static constexpr int64_t GD5_SYNC_DRAFT     = 2;
static constexpr int64_t GD5_SUBMIT         = 3;
static constexpr int64_t GD5_SET_READY      = 4;
static constexpr int64_t GD5_CHAT_MSG       = 5;
static constexpr int64_t GD5_SELECT_COUNTRY = 6;
static constexpr int64_t GD5_UNSUBMIT       = 7;
static constexpr int64_t GD5_KICK           = 8;
static constexpr int64_t GD5_STATE_UPDATE   = 9;
static constexpr int64_t GD5_MAP_BUNDLE     = 10;
static constexpr int64_t GD5_ERROR          = 11;

static constexpr int64_t MSG_NONE = 0;

int64_t translate_od_to_gd5(int64_t od_type) {
    if (od_type == OD_HELLO) return GD5_JOIN;
    if (od_type == OD_ORDERS) return GD5_SYNC_DRAFT;
    if (od_type == OD_READY) return GD5_SET_READY;
    if (od_type == OD_CHAT) return GD5_CHAT_MSG;
    if (od_type == OD_CLAIM_COUNTRY) return GD5_SELECT_COUNTRY;
    if (od_type == OD_WITHDRAW) return GD5_UNSUBMIT;
    if (od_type == OD_MAIL) return GD5_CHAT_MSG;
    return MSG_NONE;
}

int64_t translate_gd5_to_od(int64_t gd5_type) {
    if (gd5_type == GD5_JOIN) return OD_HELLO;
    if (gd5_type == GD5_SYNC_DRAFT) return OD_ORDERS;
    if (gd5_type == GD5_SUBMIT) return OD_READY;
    if (gd5_type == GD5_SET_READY) return OD_READY;
    if (gd5_type == GD5_CHAT_MSG) return OD_CHAT;
    if (gd5_type == GD5_SELECT_COUNTRY) return OD_CLAIM_COUNTRY;
    if (gd5_type == GD5_UNSUBMIT) return OD_WITHDRAW;
    if (gd5_type == GD5_KICK) return OD_KICK_SRV;
    return MSG_NONE;
}

int64_t translate_gd5_server_to_od(int64_t gd5_type) {
    if (gd5_type == GD5_STATE_UPDATE) return OD_DELTA;
    if (gd5_type == GD5_MAP_BUNDLE) return OD_SNAPSHOT;
    if (gd5_type == GD5_ERROR) return OD_REJECT;
    if (gd5_type == GD5_KICK) return OD_KICK_SRV;
    if (gd5_type == GD5_CHAT_MSG) return OD_CHAT_FROM;
    return MSG_NONE;
}

// --- id_map.mfahr ------------------------------------------------------------

static constexpr int64_t UNMAPPED = -1;

void id_map_clear(IdMap& map) {
    for (int64_t i = 0; i < MAX_PROVINCES; i++) {
        map.od_to_gd5[i] = UNMAPPED;
        map.gd5_to_od[i] = UNMAPPED;
    }
}

int64_t id_map_insert(IdMap& map, int64_t od_id, int64_t gd5_id) {
    if (od_id < 0 || od_id >= MAX_PROVINCES) return -1;
    if (gd5_id < 0 || gd5_id >= MAX_PROVINCES) return -1;
    if (map.od_to_gd5[od_id] != UNMAPPED) return -1;
    if (map.gd5_to_od[gd5_id] != UNMAPPED) return -1;
    map.od_to_gd5[od_id] = gd5_id;
    map.gd5_to_od[gd5_id] = od_id;
    return 0;
}

int64_t lookup_od_to_gd5(const IdMap& map, int64_t od_id) {
    if (od_id < 0 || od_id >= MAX_PROVINCES) return UNMAPPED;
    return map.od_to_gd5[od_id];
}

int64_t lookup_gd5_to_od(const IdMap& map, int64_t gd5_id) {
    if (gd5_id < 0 || gd5_id >= MAX_PROVINCES) return UNMAPPED;
    return map.gd5_to_od[gd5_id];
}

} // namespace mygrant::fahr
