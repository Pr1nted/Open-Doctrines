#pragma once

// C++ implementations of the microFahr translation core.
//
// These mirror the functions in fahr/*.mfahr exactly. The .mfahr files are the
// formally verified specification; these are the runtime implementation. The
// test suite validates they produce identical results for every input in range.
//
// If a function here disagrees with its .mfahr counterpart, the .mfahr is
// right and this file has a bug.

#include <cstdint>

namespace mygrant::fahr {

// --- field_scale.mfahr -------------------------------------------------------

// Industry: OD 0..10 <-> GD5 1..20 (x2 / /2)
int64_t scale_industry_od_to_gd5(int64_t od_val);
int64_t scale_industry_gd5_to_od(int64_t gd5_val);

// Fortification: OD 0..5 <-> GD5 1..20 (x4 / /4)
int64_t scale_fort_od_to_gd5(int64_t od_val);
int64_t scale_fort_gd5_to_od(int64_t gd5_val);

// Political compass: OD -100..100 <-> GD5 -10..10 (/10 / x10)
int64_t scale_compass_od_to_gd5(int64_t od_val);
int64_t scale_compass_gd5_to_od(int64_t gd5_val);

// Relations: OD war(0)/ally(1)/guarantee(2)/NAP(3)/neutral(4) <->
//            GD5 war(0)/alliance(1)/neutral(2)
int64_t relation_od_to_gd5(int64_t od_rel);
int64_t relation_gd5_to_od(int64_t gd5_rel);

// --- validate.mfahr ----------------------------------------------------------

static constexpr int64_t ERR_NONE         = 0;
static constexpr int64_t ERR_TOO_SHORT    = 1;
static constexpr int64_t ERR_BAD_VERSION  = 2;
static constexpr int64_t ERR_BAD_TYPE     = 3;
static constexpr int64_t ERR_TOO_LONG     = 4;
static constexpr int64_t ERR_UNKNOWN_ID   = 5;

// Validate an OD binary frame (min 6 bytes: u16 type + u32 length).
int64_t validate_od_frame(int64_t frame_len);

// Validate a GD5 JSON envelope length field (4-byte big-endian prefix).
int64_t validate_gd5_envelope(int64_t payload_len);

// --- translate.mfahr ---------------------------------------------------------

// Map OD NetMsg type -> GD5 message type index.
// Returns -1 for unmappable types.
int64_t translate_od_to_gd5(int64_t od_msg_type);

// Map GD5 client message type index -> OD NetMsg type.
int64_t translate_gd5_to_od(int64_t gd5_msg_type);

// Map GD5 server message type index -> OD NetMsg type.
int64_t translate_gd5_server_to_od(int64_t gd5_srv_type);

// --- id_map.mfahr ------------------------------------------------------------

static constexpr int64_t MAX_PROVINCES = 4096;

struct IdMap {
    int64_t od_to_gd5[MAX_PROVINCES];
    int64_t gd5_to_od[MAX_PROVINCES];
};

void id_map_clear(IdMap& map);
int64_t id_map_insert(IdMap& map, int64_t od_id, int64_t gd5_id);
int64_t lookup_od_to_gd5(const IdMap& map, int64_t od_id);
int64_t lookup_gd5_to_od(const IdMap& map, int64_t gd5_id);

} // namespace mygrant::fahr
