// Tests that the C++ FFI matches the .mfahr specification exactly.

#include "fahr_ffi.h"
#include <cstdio>
#include <cstdlib>

using namespace mygrant::fahr;

static int failures = 0;

#define CHECK_EQ(label, got, expected) do { \
    if ((got) != (expected)) { \
        std::fprintf(stderr, "  FAIL %s: got %lld, expected %lld\n", \
                     label, (long long)(got), (long long)(expected)); \
        failures++; \
    } \
} while(0)

static void test_scale_industry() {
    std::printf("  scale_industry:\n");
    CHECK_EQ("od0->gd5", scale_industry_od_to_gd5(0), 1);   // 0*2=0, clamped to min 1
    CHECK_EQ("od1->gd5", scale_industry_od_to_gd5(1), 2);
    CHECK_EQ("od5->gd5", scale_industry_od_to_gd5(5), 10);
    CHECK_EQ("od10->gd5", scale_industry_od_to_gd5(10), 20);
    CHECK_EQ("od11->gd5", scale_industry_od_to_gd5(11), 20); // clamped to max

    CHECK_EQ("gd5_1->od", scale_industry_gd5_to_od(1), 0);
    CHECK_EQ("gd5_2->od", scale_industry_gd5_to_od(2), 1);
    CHECK_EQ("gd5_10->od", scale_industry_gd5_to_od(10), 5);
    CHECK_EQ("gd5_20->od", scale_industry_gd5_to_od(20), 10);
    CHECK_EQ("gd5_21->od", scale_industry_gd5_to_od(21), 10); // clamped
}

static void test_scale_fort() {
    std::printf("  scale_fort:\n");
    CHECK_EQ("od0->gd5", scale_fort_od_to_gd5(0), 1);   // 0*4=0, clamped to min 1
    CHECK_EQ("od1->gd5", scale_fort_od_to_gd5(1), 4);
    CHECK_EQ("od5->gd5", scale_fort_od_to_gd5(5), 20);
    CHECK_EQ("od6->gd5", scale_fort_od_to_gd5(6), 20);  // clamped

    CHECK_EQ("gd5_1->od", scale_fort_gd5_to_od(1), 0);
    CHECK_EQ("gd5_4->od", scale_fort_gd5_to_od(4), 1);
    CHECK_EQ("gd5_20->od", scale_fort_gd5_to_od(20), 5);
    CHECK_EQ("gd5_21->od", scale_fort_gd5_to_od(21), 5); // clamped
}

static void test_scale_compass() {
    std::printf("  scale_compass:\n");
    CHECK_EQ("od0->gd5", scale_compass_od_to_gd5(0), 0);
    CHECK_EQ("od50->gd5", scale_compass_od_to_gd5(50), 5);
    CHECK_EQ("od100->gd5", scale_compass_od_to_gd5(100), 10);
    CHECK_EQ("od-100->gd5", scale_compass_od_to_gd5(-100), -10);
    CHECK_EQ("od-55->gd5", scale_compass_od_to_gd5(-55), -5); // -55/10 = -5

    CHECK_EQ("gd5_0->od", scale_compass_gd5_to_od(0), 0);
    CHECK_EQ("gd5_5->od", scale_compass_gd5_to_od(5), 50);
    CHECK_EQ("gd5_10->od", scale_compass_gd5_to_od(10), 100);
    CHECK_EQ("gd5_-10->od", scale_compass_gd5_to_od(-10), -100);
    CHECK_EQ("gd5_11->od", scale_compass_gd5_to_od(11), 100); // clamped
}

static void test_relations() {
    std::printf("  relations:\n");
    CHECK_EQ("war->gd5", relation_od_to_gd5(0), 0);
    CHECK_EQ("ally->gd5", relation_od_to_gd5(1), 1);
    CHECK_EQ("guarantee->gd5", relation_od_to_gd5(2), 1);  // -> alliance
    CHECK_EQ("nap->gd5", relation_od_to_gd5(3), 2);        // -> neutral
    CHECK_EQ("neutral->gd5", relation_od_to_gd5(4), 2);

    CHECK_EQ("gd5_war->od", relation_gd5_to_od(0), 0);
    CHECK_EQ("gd5_ally->od", relation_gd5_to_od(1), 1);
    CHECK_EQ("gd5_neutral->od", relation_gd5_to_od(2), 4);
}

static void test_translate() {
    std::printf("  translate:\n");
    CHECK_EQ("hello->join", translate_od_to_gd5(1), 1);
    CHECK_EQ("orders->sync", translate_od_to_gd5(2), 2);
    CHECK_EQ("ready->ready", translate_od_to_gd5(3), 4);
    CHECK_EQ("chat->chat", translate_od_to_gd5(4), 5);
    CHECK_EQ("claim->select", translate_od_to_gd5(6), 6);
    CHECK_EQ("withdraw->unsub", translate_od_to_gd5(9), 7);
    CHECK_EQ("mail->chat", translate_od_to_gd5(13), 5);
    CHECK_EQ("unknown->none", translate_od_to_gd5(99), 0);

    CHECK_EQ("join->hello", translate_gd5_to_od(1), 1);
    CHECK_EQ("sync->orders", translate_gd5_to_od(2), 2);
    CHECK_EQ("submit->ready", translate_gd5_to_od(3), 3);
    CHECK_EQ("chat->chat", translate_gd5_to_od(5), 4);

    CHECK_EQ("state->delta", translate_gd5_server_to_od(9), 67);
    CHECK_EQ("map->snapshot", translate_gd5_server_to_od(10), 66);
    CHECK_EQ("error->reject", translate_gd5_server_to_od(11), 65);
}

static void test_id_map() {
    std::printf("  id_map:\n");
    IdMap map;
    id_map_clear(map);

    CHECK_EQ("empty_lookup", lookup_od_to_gd5(map, 0), -1);
    CHECK_EQ("insert_ok", id_map_insert(map, 100, 200), 0);
    CHECK_EQ("lookup_od", lookup_od_to_gd5(map, 100), 200);
    CHECK_EQ("lookup_gd5", lookup_gd5_to_od(map, 200), 100);
    CHECK_EQ("dup_od", id_map_insert(map, 100, 300), -1);
    CHECK_EQ("dup_gd5", id_map_insert(map, 300, 200), -1);
    CHECK_EQ("oob_neg", lookup_od_to_gd5(map, -1), -1);
    CHECK_EQ("oob_big", lookup_od_to_gd5(map, 999999), -1);
}

static void test_validate() {
    std::printf("  validate:\n");
    CHECK_EQ("od_ok", validate_od_frame(100), ERR_NONE);
    CHECK_EQ("od_short", validate_od_frame(5), ERR_TOO_SHORT);
    CHECK_EQ("od_min", validate_od_frame(6), ERR_NONE);
    CHECK_EQ("od_huge", validate_od_frame(20000000), ERR_TOO_LONG);

    CHECK_EQ("gd5_ok", validate_gd5_envelope(100), ERR_NONE);
    CHECK_EQ("gd5_neg", validate_gd5_envelope(-1), ERR_TOO_SHORT);
    CHECK_EQ("gd5_huge", validate_gd5_envelope(100000000), ERR_TOO_LONG);
}

int main() {
    std::printf("Fahr FFI validation tests:\n");
    test_scale_industry();
    test_scale_fort();
    test_scale_compass();
    test_relations();
    test_translate();
    test_id_map();
    test_validate();

    if (failures == 0) {
        std::printf("All Fahr FFI tests passed.\n");
        return 0;
    }
    std::fprintf(stderr, "%d failures.\n", failures);
    return 1;
}
