#include "od_codec.h"
#include <cstdio>
#include <cmath>

using namespace mygrant;

static int failures = 0;

#define CHECK(label, cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "  FAIL %s\n", label); \
        failures++; \
    } \
} while(0)

static void test_frame_roundtrip() {
    std::printf("  frame roundtrip:\n");
    OdFrame orig;
    orig.type = 67;
    orig.payload = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02};

    auto wire = encode_od_frame(orig);
    auto dec = decode_od_frame(wire.data(), wire.size());
    CHECK("decoded", dec.has_value());
    CHECK("type", dec->type == 67);
    CHECK("payload_sz", dec->payload.size() == 6);
    CHECK("payload_eq", dec->payload == orig.payload);
}

static void test_turn_header() {
    std::printf("  turn header:\n");
    uint8_t buf[8] = {};
    // turn=5, provinces=3, ships=1, armies=2 (little-endian u16)
    buf[0] = 5; buf[1] = 0;
    buf[2] = 3; buf[3] = 0;
    buf[4] = 1; buf[5] = 0;
    buf[6] = 2; buf[7] = 0;

    auto h = decode_turn_header(buf, 8);
    CHECK("decoded", h.has_value());
    CHECK("turn", h->turnNumber == 5);
    CHECK("provinces", h->provinceCount == 3);
    CHECK("ships", h->shipCount == 1);
    CHECK("armies", h->armyCount == 2);

    auto h2 = decode_turn_header(buf, 7);
    CHECK("too_short", !h2.has_value());
}

static void test_province_delta_roundtrip() {
    std::printf("  province delta roundtrip:\n");

    std::vector<ProvinceDelta> deltas;

    // Delta with all fields set
    ProvinceDelta d1;
    d1.id = 42;
    d1.owner = 7;
    d1.population = 1000000;
    d1.industry = 5;
    d1.fort = 3;
    d1.income = 12.5f;
    d1.resourceIncome = 3.0f;
    d1.popIncome = 1.5f;
    d1.popModifier = 0.8f;
    d1.output = -1;
    deltas.push_back(d1);

    // Delta with only owner changed
    ProvinceDelta d2;
    d2.id = 100;
    d2.owner = 15;
    deltas.push_back(d2);

    // Delta with only population
    ProvinceDelta d3;
    d3.id = 200;
    d3.population = 50000;
    deltas.push_back(d3);

    auto encoded = encode_province_deltas(deltas);
    auto decoded = decode_province_deltas(encoded.data(), encoded.size(), 3);

    CHECK("count", decoded.size() == 3);

    // d1
    CHECK("d1_id", decoded[0].id == 42);
    CHECK("d1_owner", decoded[0].owner.has_value() && *decoded[0].owner == 7);
    CHECK("d1_pop", decoded[0].population.has_value() && *decoded[0].population == 1000000);
    CHECK("d1_ind", decoded[0].industry.has_value() && *decoded[0].industry == 5);
    CHECK("d1_fort", decoded[0].fort.has_value() && *decoded[0].fort == 3);
    CHECK("d1_income", decoded[0].income.has_value() && std::fabs(*decoded[0].income - 12.5f) < 0.01f);
    CHECK("d1_res", decoded[0].resourceIncome.has_value() && std::fabs(*decoded[0].resourceIncome - 3.0f) < 0.01f);
    CHECK("d1_pop_inc", decoded[0].popIncome.has_value() && std::fabs(*decoded[0].popIncome - 1.5f) < 0.01f);
    CHECK("d1_mod", decoded[0].popModifier.has_value() && std::fabs(*decoded[0].popModifier - 0.8f) < 0.01f);
    CHECK("d1_output", decoded[0].output.has_value() && *decoded[0].output == -1);

    // d2
    CHECK("d2_id", decoded[1].id == 100);
    CHECK("d2_owner", decoded[1].owner.has_value() && *decoded[1].owner == 15);
    CHECK("d2_no_pop", !decoded[1].population.has_value());
    CHECK("d2_no_ind", !decoded[1].industry.has_value());

    // d3
    CHECK("d3_id", decoded[2].id == 200);
    CHECK("d3_no_owner", !decoded[2].owner.has_value());
    CHECK("d3_pop", decoded[2].population.has_value() && *decoded[2].population == 50000);
}

static void test_empty_deltas() {
    std::printf("  empty deltas:\n");
    auto encoded = encode_province_deltas({});
    CHECK("empty_enc", encoded.empty());
    auto decoded = decode_province_deltas(nullptr, 0, 0);
    CHECK("empty_dec", decoded.empty());
}

int main() {
    std::printf("OD codec tests:\n");
    test_frame_roundtrip();
    test_turn_header();
    test_province_delta_roundtrip();
    test_empty_deltas();

    if (failures == 0) {
        std::printf("All OD codec tests passed.\n");
        return 0;
    }
    std::fprintf(stderr, "%d failures.\n", failures);
    return 1;
}
