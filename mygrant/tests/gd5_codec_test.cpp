#include "gd5_codec.h"
#include <cstdio>
#include <cstring>

using namespace mygrant;

static int failures = 0;

#define CHECK(label, cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "  FAIL %s\n", label); \
        failures++; \
    } \
} while(0)

static void test_decode_encode_roundtrip() {
    std::printf("  decode/encode roundtrip:\n");

    std::string json = "{\"version\":1,\"type\":\"join\",\"session_id\":\"abc123\",\"payload\":{\"name\":\"Test\"}}";
    uint32_t len = static_cast<uint32_t>(json.size());
    std::vector<uint8_t> wire(4 + json.size());
    wire[0] = uint8_t(len >> 24);
    wire[1] = uint8_t(len >> 16);
    wire[2] = uint8_t(len >> 8);
    wire[3] = uint8_t(len);
    std::memcpy(wire.data() + 4, json.data(), json.size());

    auto msg = decode_gd5_frame(wire.data(), wire.size());
    CHECK("decoded", msg.has_value());
    CHECK("version", msg->version == 1);
    CHECK("type", msg->type == "join");
    CHECK("session_id", msg->session_id == "abc123");
    CHECK("payload", msg->payload_json.find("Test") != std::string::npos);

    auto encoded = encode_gd5_frame(*msg);
    CHECK("encode_len", encoded.size() >= 4);

    auto msg2 = decode_gd5_frame(encoded.data(), encoded.size());
    CHECK("re-decoded", msg2.has_value());
    CHECK("re-type", msg2->type == "join");
    CHECK("re-session", msg2->session_id == "abc123");
}

static void test_decode_too_short() {
    std::printf("  decode too short:\n");
    uint8_t buf[3] = {0, 0, 0};
    auto msg = decode_gd5_frame(buf, 3);
    CHECK("rejected", !msg.has_value());
}

static void test_decode_no_type() {
    std::printf("  decode no type:\n");
    std::string json = "{\"version\":1}";
    uint32_t len = static_cast<uint32_t>(json.size());
    std::vector<uint8_t> wire(4 + json.size());
    wire[0] = uint8_t(len >> 24);
    wire[1] = uint8_t(len >> 16);
    wire[2] = uint8_t(len >> 8);
    wire[3] = uint8_t(len);
    std::memcpy(wire.data() + 4, json.data(), json.size());

    auto msg = decode_gd5_frame(wire.data(), wire.size());
    CHECK("rejected_no_type", !msg.has_value());
}

static void test_provinces() {
    std::printf("  province parse/serialise:\n");
    std::string state = "{\"provinces\":[{\"id\":42,\"owner\":\"FRA\",\"population\":60000,\"development\":5,\"fortification\":2,\"economy\":12.50},{\"id\":100,\"owner\":\"DEU\",\"population\":80000,\"development\":8,\"fortification\":3,\"economy\":25.00}]}";

    auto provs = parse_gd5_provinces(state);
    CHECK("count", provs.size() == 2);
    CHECK("id0", provs[0].id == 42);
    CHECK("owner0", provs[0].owner_iso == "FRA");
    CHECK("pop0", provs[0].population == 60000);
    CHECK("dev0", provs[0].development == 5);
    CHECK("fort0", provs[0].fortification == 2);
    CHECK("id1", provs[1].id == 100);
    CHECK("owner1", provs[1].owner_iso == "DEU");

    std::string ser = serialise_gd5_provinces(provs);
    CHECK("ser_has_fra", ser.find("FRA") != std::string::npos);
    CHECK("ser_has_deu", ser.find("DEU") != std::string::npos);

    auto provs2 = parse_gd5_provinces(ser);
    CHECK("re-count", provs2.size() == 2);
    CHECK("re-id0", provs2[0].id == 42);
    CHECK("re-owner0", provs2[0].owner_iso == "FRA");
}

static void test_encode_chat() {
    std::printf("  encode chat:\n");
    Gd5Message msg;
    msg.version = 1;
    msg.type = "chat";
    msg.payload_json = "{\"text\":\"hello world\"}";

    auto wire = encode_gd5_frame(msg);
    auto decoded = decode_gd5_frame(wire.data(), wire.size());
    CHECK("decoded_chat", decoded.has_value());
    CHECK("chat_type", decoded->type == "chat");
    CHECK("chat_payload", decoded->payload_json.find("hello world") != std::string::npos);
}

int main() {
    std::printf("GD5 codec tests:\n");
    test_decode_encode_roundtrip();
    test_decode_too_short();
    test_decode_no_type();
    test_provinces();
    test_encode_chat();

    if (failures == 0) {
        std::printf("All GD5 codec tests passed.\n");
        return 0;
    }
    std::fprintf(stderr, "%d failures.\n", failures);
    return 1;
}
