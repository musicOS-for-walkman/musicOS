/* airplayd/crypto.c - OpenSSL 3 crypto primitives for AirPlay 2 Sender. */
#include "airplayd/crypto.h"

#include <openssl/bn.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <string.h>

/* RFC 5054 3072-bit prime N (384 bytes). */
static const char RFC5054_N_3072_HEX[] =
    "FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E08"
    "8A67CC74020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B"
    "302B0A6DF25F14374FE1356D6D51C245E485B576625E7EC6F44C42E9"
    "A637ED6B0BFF5CB6F406B7EDEE386BFB5A899FA5AE9F24117C4B1FE6"
    "49286651ECE45B3DC2007CB8A163BF0598DA48361C55D39A69163FA8"
    "FD24CF5F83655D23DCA3AD961C62F356208552BB9ED529077096966D"
    "670C354E4ABC9804F1746C08CA18217C32905E462E36CE3BE39E772C"
    "180E86039B2783A2EC07A28FB5C55DF06F4C52C9DE2BCBF695581718"
    "3995497CEA956AE515D2261898FA051015728E5A8AAAC42DAD33170D"
    "04507A33A85521ABDF1CBA64ECFB850458DBEF0A8AEA71575D060C7D"
    "B3970F85A6E1E4C7ABF5AE8CDB0933D71E8C94E04A25619DCEE3D226"
    "1AD2EE6BF12FFA06D98A0864D87602733EC86A64521F2B18177B200C"
    "BBE117577A615D6C770988C0BAD946E208E24FA074E5AB3143DB5BFC"
    "E0FD108E4B82D120A93AD2CAFFFFFFFFFFFFFFFF";

static void bn_to_pad384(const BIGNUM *bn, uint8_t out[384]) {
    memset(out, 0, 384);
    int n = BN_num_bytes(bn);
    if (n > 384) n = 384;
    BN_bn2bin(bn, out + (384 - n));
}

int airplay_rand_bytes(uint8_t *out, size_t len) {
    return RAND_bytes(out, (int)len) == 1 ? 0 : -1;
}

int airplay_srp_init(AirplaySrp *srp) {
    memset(srp, 0, sizeof(*srp));
    if (airplay_rand_bytes(srp->priv_a, sizeof(srp->priv_a)) != 0) return -1;

    BN_CTX *ctx = BN_CTX_new();
    BIGNUM *N = NULL, *g = BN_new(), *a = BN_bin2bn(srp->priv_a, 32, NULL), *A = BN_new();
    int rc = -1;
    if (!ctx || !g || !a || !A) goto done;
    if (!BN_hex2bn(&N, RFC5054_N_3072_HEX)) goto done;
    BN_set_word(g, 5);
    if (!BN_mod_exp(A, g, a, N, ctx)) goto done;
    bn_to_pad384(A, srp->pub_A);
    rc = 0;
done:
    BN_free(N); BN_free(g); BN_free(a); BN_free(A); BN_CTX_free(ctx);
    return rc;
}

int airplay_srp_process_m2(AirplaySrp *srp, const char *pin,
                           const uint8_t salt[16],
                           const uint8_t *server_B, size_t server_B_len) {
    if (!srp || !pin || !salt || !server_B || server_B_len == 0 || server_B_len > 384)
        return -1;

    uint8_t B_pad[384];
    memset(B_pad, 0, sizeof(B_pad));
    memcpy(B_pad + (384 - server_B_len), server_B, server_B_len);

    BN_CTX *ctx = BN_CTX_new();
    BIGNUM *N = NULL, *g = BN_new(), *a = BN_bin2bn(srp->priv_a, 32, NULL);
    BIGNUM *B = BN_bin2bn(B_pad, 384, NULL), *u = NULL, *x = NULL, *k = NULL;
    BIGNUM *gx = BN_new(), *kgx = BN_new(), *base = BN_new(), *exp = BN_new();
    BIGNUM *ux = BN_new(), *Nm1 = BN_new(), *S = BN_new(), *rem = BN_new();
    EVP_MD_CTX *md = EVP_MD_CTX_new();
    int rc = -1;

    if (!ctx || !g || !a || !B || !gx || !kgx || !base || !exp || !ux || !Nm1 || !S || !rem || !md)
        goto done;
    if (!BN_hex2bn(&N, RFC5054_N_3072_HEX)) goto done;
    BN_set_word(g, 5);

    /* Validate B mod N != 0 */
    BN_mod(rem, B, N, ctx);
    if (BN_is_zero(rem)) goto done;

    /* u = SHA512(PAD(A) || PAD(B)) */
    uint8_t h_u[64];
    EVP_DigestInit_ex(md, EVP_sha512(), NULL);
    EVP_DigestUpdate(md, srp->pub_A, 384);
    EVP_DigestUpdate(md, B_pad, 384);
    EVP_DigestFinal_ex(md, h_u, NULL);
    u = BN_bin2bn(h_u, 64, NULL);
    if (!u || BN_is_zero(u)) goto done;

    /* x = SHA512(salt || SHA512("Pair-Setup:" || pin)) */
    uint8_t h_ip[64], h_x[64];
    EVP_DigestInit_ex(md, EVP_sha512(), NULL);
    EVP_DigestUpdate(md, "Pair-Setup:", 11);
    EVP_DigestUpdate(md, pin, strlen(pin));
    EVP_DigestFinal_ex(md, h_ip, NULL);

    EVP_DigestInit_ex(md, EVP_sha512(), NULL);
    EVP_DigestUpdate(md, salt, 16);
    EVP_DigestUpdate(md, h_ip, 64);
    EVP_DigestFinal_ex(md, h_x, NULL);
    x = BN_bin2bn(h_x, 64, NULL);

    /* k = SHA512(N || PAD(g)) */
    uint8_t N_pad[384], g_pad[384], h_k[64];
    bn_to_pad384(N, N_pad);
    bn_to_pad384(g, g_pad);
    EVP_DigestInit_ex(md, EVP_sha512(), NULL);
    EVP_DigestUpdate(md, N_pad, 384);
    EVP_DigestUpdate(md, g_pad, 384);
    EVP_DigestFinal_ex(md, h_k, NULL);
    k = BN_bin2bn(h_k, 64, NULL);
    if (!x || !k) goto done;

    /* S = (B - k * g^x)^(a + u*x) mod N */
    if (!BN_mod_exp(gx, g, x, N, ctx)) goto done;
    if (!BN_mod_mul(kgx, k, gx, N, ctx)) goto done;
    if (!BN_mod_sub(base, B, kgx, N, ctx)) goto done;
    if (!BN_mul(ux, u, x, ctx)) goto done;
    if (!BN_add(exp, a, ux)) goto done;
    BN_copy(Nm1, N);
    BN_sub_word(Nm1, 1);
    BN_mod(exp, exp, Nm1, ctx);
    if (!BN_mod_exp(S, base, exp, N, ctx)) goto done;

    /* K = SHA512(PAD(S)) */
    uint8_t S_pad[384];
    bn_to_pad384(S, S_pad);
    EVP_DigestInit_ex(md, EVP_sha512(), NULL);
    EVP_DigestUpdate(md, S_pad, 384);
    EVP_DigestFinal_ex(md, srp->shared_K, NULL);

    /* M1 = SHA512((SHA512(N) XOR SHA512(raw_g)) || SHA512("Pair-Setup") || salt || PAD(A) || PAD(B) || K) */
    uint8_t h_N[64], h_g[64], h_Ng[64], h_I[64];
    uint8_t raw_g = 5;
    EVP_DigestInit_ex(md, EVP_sha512(), NULL);
    EVP_DigestUpdate(md, N_pad, 384);
    EVP_DigestFinal_ex(md, h_N, NULL);

    EVP_DigestInit_ex(md, EVP_sha512(), NULL);
    EVP_DigestUpdate(md, &raw_g, 1);
    EVP_DigestFinal_ex(md, h_g, NULL);

    for (int i = 0; i < 64; i++) h_Ng[i] = (uint8_t)(h_N[i] ^ h_g[i]);

    EVP_DigestInit_ex(md, EVP_sha512(), NULL);
    EVP_DigestUpdate(md, "Pair-Setup", 10);
    EVP_DigestFinal_ex(md, h_I, NULL);

    EVP_DigestInit_ex(md, EVP_sha512(), NULL);
    EVP_DigestUpdate(md, h_Ng, 64);
    EVP_DigestUpdate(md, h_I, 64);
    EVP_DigestUpdate(md, salt, 16);
    EVP_DigestUpdate(md, srp->pub_A, 384);
    EVP_DigestUpdate(md, B_pad, 384);
    EVP_DigestUpdate(md, srp->shared_K, 64);
    EVP_DigestFinal_ex(md, srp->proof_M1, NULL);

    /* expected_M2 = SHA512(PAD(A) || M1 || K) */
    EVP_DigestInit_ex(md, EVP_sha512(), NULL);
    EVP_DigestUpdate(md, srp->pub_A, 384);
    EVP_DigestUpdate(md, srp->proof_M1, 64);
    EVP_DigestUpdate(md, srp->shared_K, 64);
    EVP_DigestFinal_ex(md, srp->expected_M2, NULL);

    rc = 0;
done:
    EVP_MD_CTX_free(md);
    BN_free(N); BN_free(g); BN_free(a); BN_free(B); BN_free(u);
    BN_free(x); BN_free(k); BN_free(gx); BN_free(kgx); BN_free(base);
    BN_free(exp); BN_free(ux); BN_free(Nm1); BN_free(S); BN_free(rem);
    BN_CTX_free(ctx);
    return rc;
}

int airplay_srp_verify_m4(const AirplaySrp *srp, const uint8_t server_M2[64]) {
    return CRYPTO_memcmp(srp->expected_M2, server_M2, 64) == 0 ? 0 : -1;
}

/* RFC 5869 HKDF-SHA-512 (out_len <= 64). */
int airplay_hkdf_sha512(const uint8_t *ikm, size_t ikm_len,
                        const char *salt, const char *info,
                        uint8_t *out, size_t out_len) {
    if (!ikm || !salt || !info || !out || out_len == 0 || out_len > 64)
        return -1;
    uint8_t prk[64];
    unsigned int prk_len = 0;
    if (!HMAC(EVP_sha512(), salt, (int)strlen(salt), ikm, ikm_len, prk, &prk_len))
        return -1;

    uint8_t msg[256];
    size_t ilen = strlen(info);
    if (ilen + 1 > sizeof(msg)) return -1;
    memcpy(msg, info, ilen);
    msg[ilen] = 0x01;

    uint8_t okm[64];
    unsigned int okm_len = 0;
    if (!HMAC(EVP_sha512(), prk, (int)prk_len, msg, ilen + 1, okm, &okm_len))
        return -1;
    if (okm_len < out_len) return -1;
    memcpy(out, okm, out_len);
    return 0;
}

void airplay_ctrl_cipher_init(AirplayCtrlCipher *c,
                              const uint8_t write_key[32],
                              const uint8_t read_key[32]) {
    memcpy(c->write_key, write_key, 32);
    memcpy(c->read_key, read_key, 32);
    c->write_ctr = 0;
    c->read_ctr = 0;
    c->active = 1;
}

static void build_ctr_nonce(uint64_t ctr, uint8_t nonce[12]) {
    memset(nonce, 0, 4);
    for (int i = 0; i < 8; i++) nonce[4 + i] = (uint8_t)((ctr >> (i * 8)) & 0xFF);
}

int airplay_ctrl_encrypt(AirplayCtrlCipher *c, const uint8_t *plain, size_t len,
                         uint8_t **out, size_t *out_len) {
    if (!c || !c->active || !plain || len == 0 || !out || !out_len) return -1;
    size_t blocks = (len + 1023) / 1024;
    uint8_t *buf = malloc(len + blocks * 18);
    if (!buf) return -1;

    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) { free(buf); return -1; }

    size_t off = 0, w = 0;
    while (off < len) {
        uint16_t blen = (uint16_t)((len - off > 1024) ? 1024 : (len - off));
        uint8_t aad[2] = { (uint8_t)(blen & 0xFF), (uint8_t)(blen >> 8) };
        uint8_t nonce[12];
        build_ctr_nonce(c->write_ctr++, nonce);

        buf[w++] = aad[0];
        buf[w++] = aad[1];

        int n1 = 0, n2 = 0;
        if (EVP_EncryptInit_ex(ctx, EVP_chacha20_poly1305(), NULL, c->write_key, nonce) != 1 ||
            EVP_EncryptUpdate(ctx, NULL, &n1, aad, 2) != 1 ||
            EVP_EncryptUpdate(ctx, buf + w, &n1, plain + off, blen) != 1 ||
            EVP_EncryptFinal_ex(ctx, buf + w + n1, &n2) != 1 ||
            EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, 16, buf + w + n1 + n2) != 1) {
            EVP_CIPHER_CTX_free(ctx);
            free(buf);
            return -1;
        }
        w += (size_t)(n1 + n2) + 16;
        off += blen;
    }
    EVP_CIPHER_CTX_free(ctx);
    *out = buf;
    *out_len = w;
    return 0;
}

int airplay_ctrl_decrypt_block(AirplayCtrlCipher *c, uint16_t block_len,
                               const uint8_t *ct_tag, uint8_t *plain_out) {
    if (!c || !c->active || !ct_tag || !plain_out) return -1;
    uint8_t aad[2] = { (uint8_t)(block_len & 0xFF), (uint8_t)(block_len >> 8) };
    uint8_t nonce[12];
    build_ctr_nonce(c->read_ctr++, nonce);

    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return -1;
    int n1 = 0, n2 = 0;
    int ok = EVP_DecryptInit_ex(ctx, EVP_chacha20_poly1305(), NULL, c->read_key, nonce) == 1 &&
             EVP_DecryptUpdate(ctx, NULL, &n1, aad, 2) == 1 &&
             EVP_DecryptUpdate(ctx, plain_out, &n1, ct_tag, block_len) == 1 &&
             EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, 16, (void *)(ct_tag + block_len)) == 1 &&
             EVP_DecryptFinal_ex(ctx, plain_out + n1, &n2) == 1;
    EVP_CIPHER_CTX_free(ctx);
    return ok ? 0 : -1;
}

int airplay_audio_encrypt(const uint8_t shk[32], uint16_t seq,
                          const uint8_t aad8[8],
                          const uint8_t *plain, size_t len,
                          uint8_t *out) {
    uint8_t nonce[12] = {0};
    nonce[4] = (uint8_t)(seq & 0xFF);
    nonce[5] = (uint8_t)(seq >> 8);

    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return -1;
    int n1 = 0, n2 = 0;
    int ok = EVP_EncryptInit_ex(ctx, EVP_chacha20_poly1305(), NULL, shk, nonce) == 1 &&
             EVP_EncryptUpdate(ctx, NULL, &n1, aad8, 8) == 1 &&
             EVP_EncryptUpdate(ctx, out, &n1, plain, (int)len) == 1 &&
             EVP_EncryptFinal_ex(ctx, out + n1, &n2) == 1 &&
             EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, 16, out + n1 + n2) == 1;
    EVP_CIPHER_CTX_free(ctx);
    if (!ok) return -1;
    memcpy(out + n1 + n2 + 16, nonce + 4, 8);
    return n1 + n2 + 24;
}
