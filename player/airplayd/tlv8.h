/* airplayd/tlv8.h - HomeKit Pairing TLV8 encoder/decoder (ADR-0102). */
#ifndef AIRPLAYD_TLV8_H
#define AIRPLAYD_TLV8_H

#include <stddef.h>
#include <stdint.h>

enum {
    TLV_METHOD      = 0x00,
    TLV_IDENTIFIER  = 0x01,
    TLV_SALT        = 0x02,
    TLV_PUBLIC_KEY  = 0x03,
    TLV_PROOF       = 0x04,
    TLV_ENC_DATA    = 0x05,
    TLV_STATE       = 0x06,
    TLV_ERROR       = 0x07,
    TLV_RETRY_DELAY = 0x09,
    TLV_CERT        = 0x0A,
    TLV_SIGNATURE   = 0x0B,
    TLV_PERMISSIONS = 0x0C,
    TLV_FLAGS       = 0x13, /* kTLVType_Flags = 0x13 in HAP spec (AirPlay 2 uses 0x13!) */
    TLV_SEPARATOR   = 0xFF,
};

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} TlvBuf;

void tlv_buf_init(TlvBuf *b);
void tlv_buf_free(TlvBuf *b);
int  tlv_put(TlvBuf *b, uint8_t type, const uint8_t *val, size_t len);
int  tlv_put_u8(TlvBuf *b, uint8_t type, uint8_t v);
int  tlv_put_u32_le(TlvBuf *b, uint8_t type, uint32_t v);

/* Extract (and reassemble fragmented) TLV value of `type` into `out` (max `cap`).
 * Returns byte length >= 0 on success, -1 if not found or buffer too small. */
int  tlv_get(const uint8_t *buf, size_t len, uint8_t type,
             uint8_t *out, size_t cap);
int  tlv_get_u8(const uint8_t *buf, size_t len, uint8_t type, uint8_t *out);

#endif
