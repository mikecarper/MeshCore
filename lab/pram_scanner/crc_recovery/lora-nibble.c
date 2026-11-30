#include <stdint.h>

/*
 * LoRa's payload CRC uses polynomial 0x1021 and zero initialization.
 * The final two payload bytes are XORed directly into the result.
 * The caller must supply the CRC decoded from this same on-air packet.
 */
static uint16_t lora_crc(const uint8_t *payload, unsigned length)
{
    uint16_t crc = 0;
    for (unsigned at = 0; at < length - 2; ++at) {
        crc ^= (uint16_t)payload[at] << 8;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
    return crc ^ ((uint16_t)payload[length - 2] << 8) ^ payload[length - 1];
}

static uint16_t rewind_crc(uint16_t crc, unsigned bits)
{
    for (unsigned bit = 0; bit < bits; ++bit) {
        if (crc & 1)
            crc = (uint16_t)(((crc ^ 0x1021) >> 1) | 0x8000);
        else
            crc >>= 1;
    }
    return crc;
}

static uint32_t record(uint32_t prior, unsigned at, unsigned mask)
{
    return prior ? UINT32_MAX : (at << 8) | mask;
}

/*
 * Returns one byte offset and XOR mask, zero if no correction fits, or
 * UINT32_MAX for ambiguity. It never changes the packet. The host still
 * needs to authenticate the corrected MeshCore advertisement.
 */
uint32_t lora_nibble_candidate(const uint8_t *payload, unsigned length, uint16_t received)
{
    if (length < 2 || length > 255)
        return 0;
    uint16_t syndrome = lora_crc(payload, length) ^ received;
    if (!syndrome)
        return 0;

    uint32_t result = 0;
    for (unsigned shift = 0; shift < 16; shift += 4) {
        unsigned value = syndrome >> shift;
        if (value && value <= 15 && (value << shift) == syndrome)
            result = record(result, length - 1 - shift / 8, value << (shift % 8));
    }

    syndrome = rewind_crc(syndrome, 16);
    for (unsigned cursor = (length - 2) * 2; cursor; ) {
        unsigned index = --cursor;
        if (syndrome <= 15)
            result = record(result, index / 2, syndrome << (index % 2 ? 0 : 4));
        syndrome = rewind_crc(syndrome, 4);
    }
    return result;
}

#ifdef __arc__
struct pram_response {
    unsigned length;
    uint8_t *bytes;
};

/* Lab-only SPI entry. Request bytes contain the on-air CRC, then the payload. */
int lora_nibble_command(unsigned length, const uint8_t *request, struct pram_response *response)
{
    uint32_t result = 0;
    if (length >= 4 && length <= 257) {
        uint16_t crc = ((uint16_t)request[0] << 8) | request[1];
        result = lora_nibble_candidate(request + 2, length - 2, crc);
    }
    for (unsigned i = 0; i < 4; ++i)
        response->bytes[i] = result >> (24 - 8 * i);
    response->length = 4;
    return 3;
}
#endif

#ifdef __arc__
int lora_nibble_selftest(unsigned length, const uint8_t *request, struct pram_response *response)
{
    (void)length;
    (void)request;
    uint8_t frame[124];
    for (unsigned i = 0; i < sizeof(frame); ++i)
        frame[i] = 43 * i + 5;
    const uint16_t check = 0xeea8;
    unsigned passed = lora_nibble_candidate(frame, sizeof(frame), check) == 0;
    frame[67] ^= 0xb0;
    if (lora_nibble_candidate(frame, sizeof(frame), check) == 0x43b0)
        passed |= 2;
    frame[67] ^= 0xb0;
    frame[123] ^= 0x0e;
    if (lora_nibble_candidate(frame, sizeof(frame), check) == 0x7b0e)
        passed |= 4;
    frame[123] ^= 0x0e;
    frame[0] ^= 0x03;
    if (lora_nibble_candidate(frame, sizeof(frame), check) == 0x0003)
        passed |= 8;
    frame[0] ^= 0x03;
    if (lora_nibble_candidate(frame, sizeof(frame), 1) == 0)
        passed |= 16;
    response->bytes[0] = passed;
    response->length = 1;
    return 3;
}
#endif
