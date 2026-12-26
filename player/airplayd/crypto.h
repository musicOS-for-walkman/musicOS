/* airplayd/crypto.h - SRP-6a (3072-bit SHA-512), HKDF-SHA-512, and
 * ChaCha20-Poly1305 control/audio ciphers for AirPlay 2 (OpenSSL 3). */
#ifndef AIRPLAYD_CRYPTO_H
#define AIRPLAYD_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t priv_a[32];
    uint8_t pub_A[384];
    uint8_t shared_K[64];
    uint8_t proof_M1[64];
    uint8_t expected_M2[64];
} AirplaySrp;

int airplay_srp_init(AirplaySrp *srp);
int airplay_srp_process_m2(AirplaySrp *srp, const char *pin,
                           const uint8_t salt[16],
                           const uint8_t *server_B, size_t server_B_len);
int airplay_srp_verify_m4(const AirplaySrp *srp, const uint8_t server_M2[64]);

int airplay_hkdf_sha512(const uint8_t *ikm, size_t ikm_len,
                        const char *salt, const char *info,
                        uint8_t *out, size_t out_len);

typedef struct {
    uint8_t write_key[32];
    uint8_t read_key[32];
    uint64_t write_ctr;
    uint64_t read_ctr;
    int active;
} AirplayCtrlCipher;

void airplay_ctrl_cipher_init(AirplayCtrlCipher *c,
                              const uint8_t write_key[32],
                              const uint8_t read_key[32]);

/* Encrypt plaintext into HomeKit 1024-byte LE-length framed ChaCha20-Poly1305 blocks.
 * Caller frees *out. */
int airplay_ctrl_encrypt(AirplayCtrlCipher *c, const uint8_t *plain, size_t len,
                         uint8_t **out, size_t *out_len);

/* Decrypt one HomeKit block of length `block_len` (ct_tag has block_len + 16 bytes). */
int airplay_ctrl_decrypt_block(AirplayCtrlCipher *c, uint16_t block_len,
                               const uint8_t *ct_tag, uint8_t *plain_out);

/* Encrypt one AirPlay 2 audio RTP payload:
 *   AAD   = rtp_hdr[4..11] (timestamp BE || ssrc BE)
 *   nonce = [0,0,0,0, seq_le16, 0,0,0,0,0,0]
 * Writes ciphertext (len bytes), 16-byte tag, and 8-byte nonce[4..11] into out.
 * Returns total bytes written (len + 24), or -1 on error. */
int airplay_audio_encrypt(const uint8_t shk[32], uint16_t seq,
                          const uint8_t aad8[8],
                          const uint8_t *plain, size_t len,
                          uint8_t *out);

int airplay_rand_bytes(uint8_t *out, size_t len);

#endif
