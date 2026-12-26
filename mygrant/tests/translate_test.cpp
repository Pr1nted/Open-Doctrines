#include "od_codec.h"
#include "gd5_codec.h"
#include <cassert>
#include <cstdio>

static void test_od_frame_roundtrip() {
    mygrant::OdFrame orig;
    orig.type = 67; // Delta
    orig.length = 4;
    orig.payload = {0x01, 0x02, 0x03, 0x04};

    auto encoded = mygrant::encode_od_frame(orig);
    auto decoded = mygrant::decode_od_frame(encoded.data(), encoded.size());

    assert(decoded.has_value());
    assert(decoded->type == 67);
    assert(decoded->length == 4);
    assert(decoded->payload == orig.payload);
    std::printf("  od_frame_roundtrip: OK\n");
}

static void test_gd5_frame_roundtrip() {
    mygrant::Gd5Message orig;
    orig.version = 1;
    orig.type = "chat";
    orig.payload_json = "{\"text\":\"hello\"}";

    auto encoded = mygrant::encode_gd5_frame(orig);
    auto decoded = mygrant::decode_gd5_frame(encoded.data(), encoded.size());

    assert(decoded.has_value());
    assert(decoded->version == 1);
    assert(decoded->type == "chat");
    assert(decoded->payload_json.find("hello") != std::string::npos);
    std::printf("  gd5_frame_roundtrip: OK\n");
}

static void test_od_frame_too_short() {
    uint8_t data[3] = {0, 0, 0};
    auto result = mygrant::decode_od_frame(data, 3);
    assert(!result.has_value());
    std::printf("  od_frame_too_short: OK\n");
}

static void test_gd5_frame_too_short() {
    uint8_t data[2] = {0, 0};
    auto result = mygrant::decode_gd5_frame(data, 2);
    assert(!result.has_value());
    std::printf("  gd5_frame_too_short: OK\n");
}

int main() {
    std::printf("Mygrant translation tests:\n");
    test_od_frame_roundtrip();
    test_gd5_frame_roundtrip();
    test_od_frame_too_short();
    test_gd5_frame_too_short();
    std::printf("All tests passed.\n");
    return 0;
}
