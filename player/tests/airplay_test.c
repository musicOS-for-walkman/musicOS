/* tests/airplay_test.c - unit tests for AirPlay 2 Sender protocol, crypto, ALAC, policy & sim. */
#define _GNU_SOURCE
#include "airplayd/tlv8.h"
#include "airplayd/bplist.h"
#include "airplayd/crypto.h"
#include "airplayd/sender_internal.h"
#include "daemon/airplay/backend.h"
#include "daemon/audio/audio_policy.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_tlv8(void) {
    TlvBuf b;
    tlv_buf_init(&b);
    uint8_t big[384];
    for (int i = 0; i < 384; i++) big[i] = (uint8_t)(i * 7 + 3);
    assert(tlv_put_u8(&b, TLV_METHOD, 0x00) == 0);
    assert(tlv_put_u8(&b, TLV_STATE, 0x03) == 0);
    assert(tlv_put_u32_le(&b, TLV_FLAGS, 0x00000010U) == 0);
    assert(tlv_put(&b, TLV_PUBLIC_KEY, big, sizeof(big)) == 0);

    uint8_t u8 = 0xff;
    assert(tlv_get_u8(b.data, b.len, TLV_METHOD, &u8) == 0 && u8 == 0x00);
    assert(tlv_get_u8(b.data, b.len, TLV_STATE, &u8) == 0 && u8 == 0x03);

    uint8_t flags[4];
    assert(tlv_get(b.data, b.len, TLV_FLAGS, flags, sizeof(flags)) == 4);
    assert(flags[0] == 0x10 && flags[1] == 0 && flags[2] == 0 && flags[3] == 0);

    uint8_t got[384];
    assert(tlv_get(b.data, b.len, TLV_PUBLIC_KEY, got, sizeof(got)) == 384);
    assert(memcmp(got, big, sizeof(big)) == 0);
    assert(tlv_get_u8(b.data, b.len, TLV_ERROR, &u8) != 0);
    tlv_buf_free(&b);
    printf("  tlv8: OK\n");
}

static void test_bplist(void) {
    uint8_t cookie[24];
    airplay_alac_cookie(cookie, 352, 44100);

    BpNode *st = bp_dict();
    bp_dict_set(st, "type", bp_uint(96));
    bp_dict_set(st, "audioFormat", bp_uint(0x40000));
    bp_dict_set(st, "audioMode", bp_str("default"));
    bp_dict_set(st, "isMedia", bp_bool(1));
    bp_dict_set(st, "asc", bp_data(cookie, 24));

    BpNode *arr = bp_array();
    bp_array_add(arr, st);

    BpNode *root = bp_dict();
    bp_dict_set(root, "streams", arr);
    bp_dict_set(root, "timingPort", bp_uint(51234));
    bp_dict_set(root, "timingProtocol", bp_str("NTP"));

    uint8_t *enc = NULL;
    size_t enc_len = 0;
    assert(bp_encode(root, &enc, &enc_len) == 0);
    assert(enc_len > 40 && memcmp(enc, "bplist00", 8) == 0);
    bp_free(root);

    BpNode *dec = bp_decode(enc, enc_len);
    free(enc);
    assert(dec != NULL);
    uint64_t tp = 0;
    assert(bp_get_u64(dec, "timingPort", &tp) == 0 && tp == 51234);
    const BpNode *s_arr = bp_dict_get(dec, "streams");
    assert(s_arr && s_arr->type == BP_ARRAY && s_arr->u.arr.count == 1);
    uint64_t fmt = 0;
    assert(bp_get_u64(s_arr->u.arr.items[0], "audioFormat", &fmt) == 0 && fmt == 0x40000);
    const BpNode *asc = bp_dict_get(s_arr->u.arr.items[0], "asc");
    assert(asc && asc->type == BP_DATA && asc->u.data.len == 24);
    assert(memcmp(asc->u.data.d, cookie, 24) == 0);
    bp_free(dec);
    printf("  bplist: OK\n");
}

static void test_crypto_and_alac(void) {
    uint8_t secret[64];
    for (int i = 0; i < 64; i++) secret[i] = (uint8_t)i;
    uint8_t k1[32], k2[32];
    assert(airplay_hkdf_sha512(secret, sizeof(secret), "Control-Salt",
                               "Control-Write-Encryption-Key", k1, 32) == 0);
    assert(airplay_hkdf_sha512(secret, sizeof(secret), "Control-Salt",
                               "Control-Read-Encryption-Key", k2, 32) == 0);
    assert(memcmp(k1, k2, 32) != 0);

    /* Multi-block (>1024B) HomeKit control cipher roundtrip */
    AirplayCtrlCipher tx, rx;
    airplay_ctrl_cipher_init(&tx, k1, k2);
    airplay_ctrl_cipher_init(&rx, k2, k1);
    uint8_t msg[2500];
    for (size_t i = 0; i < sizeof(msg); i++) msg[i] = (uint8_t)(i ^ 0x5A);
    uint8_t *enc = NULL;
    size_t enc_len = 0;
    assert(airplay_ctrl_encrypt(&tx, msg, sizeof(msg), &enc, &enc_len) == 0);
    /* 3 blocks: 1024 + 1024 + 452; each has 2B len + 16B tag */
    assert(enc_len == sizeof(msg) + 3 * 18);

    uint8_t dec[2500];
    size_t off = 0, doff = 0;
    while (off < enc_len) {
        uint16_t blen = (uint16_t)(enc[off] | (enc[off + 1] << 8));
        off += 2;
        assert(airplay_ctrl_decrypt_block(&rx, blen, enc + off, dec + doff) == 0);
        off += (size_t)blen + 16;
        doff += blen;
    }
    assert(doff == sizeof(msg) && memcmp(dec, msg, sizeof(msg)) == 0);
    free(enc);

    /* ALAC verbatim framing for 352 stereo S16 frames -> 1412 bytes */
    int16_t pcm[352 * 2];
    for (int i = 0; i < 352 * 2; i++) pcm[i] = (int16_t)((i * 113) - 10000);
    uint8_t alac[1500];
    size_t alen = airplay_alac_encode_verbatim(pcm, 352, alac);
    assert(alen == 1412);
    /* Top 3 bits = ID_CPE (1 => 0b001), bit 22 = isNotCompressed (1) */
    assert((alac[0] >> 5) == 1);
    assert((alac[2] & 0x02) != 0);

    /* RTP ChaCha20-Poly1305 AEAD payload size = alen + 16 tag + 8 nonce */
    uint8_t aad[8] = { 0, 0, 1, 0x60, 0x11, 0x22, 0x33, 0x44 };
    uint8_t rtp_out[1600];
    int clen = airplay_audio_encrypt(k1, 0x1234, aad, alac, alen, rtp_out);
    assert(clen == (int)(alen + 24));
    /* 8-byte wire nonce (suffix of 12-byte ChaCha20 nonce) starts with seq LE */
    const uint8_t *nonce = rtp_out + alen + 16;
    assert(nonce[0] == 0x34 && nonce[1] == 0x12);
    printf("  crypto+alac: OK\n");
}

static void test_audio_policy_airplay(void) {
    AudioVolumeRouteInput in;
    memset(&in, 0, sizeof(in));
    in.airplay_source_connected = 1;

    AudioVolumeRoutePlan out = audio_policy_volume_route(&in);
    assert(out.push_airplay_volume == 1);
    assert(out.push_bt_source_avrcp == 0);
    assert(out.push_bt_sink_avrcp == 0);

    in.external_active = 1;
    out = audio_policy_volume_route(&in);
    assert(out.push_airplay_volume == 0);
    printf("  audio_policy: OK\n");
}

static void test_client_identity_and_setup_phase1(void) {
    char name[64], model[32];

    airplay_detect_client_identity("/nonexistent/musicos-release",
                                   name, sizeof(name), model, sizeof(model));
    assert(strcmp(name, "musicOS") == 0);
    assert(strcmp(model, "musicOS") == 0);

    char tmp_path[] = "/tmp/musicos_airplay_rel_XXXXXX";
    int fd = mkstemp(tmp_path);
    assert(fd >= 0);
    FILE *f = fdopen(fd, "w");
    assert(f != NULL);
    fprintf(f, "name=musicOS\nboard=NW-ZX300A (MT8590)\ndevice=zx300a\n");
    fclose(f);
    airplay_detect_client_identity(tmp_path, name, sizeof(name), model, sizeof(model));
    assert(strcmp(name, "musicOS - ZX300A") == 0);
    assert(strcmp(model, "NW-ZX300A") == 0);

    f = fopen(tmp_path, "w");
    assert(f != NULL);
    fprintf(f, "name=musicOS\nboard=NW-WM1A (MT8590)\ndevice=wm1a\n");
    fclose(f);
    airplay_detect_client_identity(tmp_path, name, sizeof(name), model, sizeof(model));
    assert(strcmp(name, "musicOS - WM1A") == 0);
    assert(strcmp(model, "NW-WM1A") == 0);

    f = fopen(tmp_path, "w");
    assert(f != NULL);
    fprintf(f, "device=zx300a\n");
    fclose(f);
    airplay_detect_client_identity(tmp_path, name, sizeof(name), model, sizeof(model));
    assert(strcmp(name, "musicOS - ZX300A") == 0);
    assert(strcmp(model, "NW-ZX300A") == 0);
    unlink(tmp_path);

    struct AirplaySender s;
    memset(&s, 0, sizeof(s));
    snprintf(s.client_dev_id, sizeof(s.client_dev_id), "02:11:22:33:44:55");
    snprintf(s.client_name, sizeof(s.client_name), "musicOS - ZX300A");
    snprintf(s.client_model, sizeof(s.client_model), "NW-ZX300A");
    snprintf(s.session_uuid, sizeof(s.session_uuid), "11111111-2222-4333-8444-555555555555");
    s.local_timing_port = 51234;

    uint8_t *bytes = NULL;
    size_t len = 0;
    assert(airplay_build_setup_phase1(&s, &bytes, &len) == 0);
    assert(bytes != NULL && len > 40);

    BpNode *dec = bp_decode(bytes, len);
    free(bytes);
    assert(dec != NULL);
    const BpNode *v;
    v = bp_dict_get(dec, "name");
    assert(v && v->type == BP_STRING && strcmp(v->u.str.s, "musicOS - ZX300A") == 0);
    v = bp_dict_get(dec, "model");
    assert(v && v->type == BP_STRING && strcmp(v->u.str.s, "NW-ZX300A") == 0);
    v = bp_dict_get(dec, "deviceID");
    assert(v && v->type == BP_STRING && strcmp(v->u.str.s, "02:11:22:33:44:55") == 0);
    v = bp_dict_get(dec, "macAddress");
    assert(v && v->type == BP_STRING && strcmp(v->u.str.s, "02:11:22:33:44:55") == 0);
    v = bp_dict_get(dec, "osName");
    assert(v && v->type == BP_STRING && strcmp(v->u.str.s, "musicOS") == 0);
    v = bp_dict_get(dec, "sourceVersion");
    assert(v && v->type == BP_STRING && strcmp(v->u.str.s, "745.83") == 0);
    v = bp_dict_get(dec, "sessionUUID");
    assert(v && v->type == BP_STRING && strcmp(v->u.str.s, "11111111-2222-4333-8444-555555555555") == 0);
    v = bp_dict_get(dec, "timingProtocol");
    assert(v && v->type == BP_STRING && strcmp(v->u.str.s, "NTP") == 0);
    uint64_t tp = 0;
    assert(bp_get_u64(dec, "timingPort", &tp) == 0 && tp == 51234);
    bp_free(dec);
    printf("  client_identity+setup_p1: OK\n");
}

static void test_airplay_sim(void) {
    assert(airplay_backend_start() == 0);
    AirplaySnapshot s;
    airplay_backend_snapshot(&s);
    assert(s.available == 1);
    assert(s.enabled == 0);
    assert(s.connected == 0);

    assert(airplay_backend_set_enabled(1) == 0);
    assert(airplay_backend_request_scan() == 0);
    airplay_backend_snapshot(&s);
    assert(s.enabled == 1);
    assert(s.device_count >= 2);

    const char *id0 = s.devices[0].id;
    assert(airplay_backend_request_connect(id0, NULL) == 0);
    airplay_backend_snapshot(&s);
    assert(s.connected == 1);
    assert(strcmp(s.current_id, id0) == 0);
    assert(s.sample_rate == 44100);
    assert(airplay_backend_is_connected() == 1);

    assert(airplay_backend_set_volume(88) == 0);
    airplay_backend_snapshot(&s);
    assert(s.volume == 88);

    uint32_t g0 = airplay_backend_generation();
    assert(airplay_backend_flush() == 0);
    assert(airplay_backend_generation() > g0);

    assert(airplay_backend_request_disconnect() == 0);
    airplay_backend_snapshot(&s);
    assert(s.connected == 0);
    assert(s.enabled == 1);

    airplay_backend_suspend();
    airplay_backend_snapshot(&s);
    assert(s.enabled == 0);
    assert(s.connected == 0);
    airplay_backend_shutdown();
    printf("  airplay_sim: OK\n");
}

int main(void) {
    printf("airplay_test:\n");
    test_tlv8();
    test_bplist();
    test_crypto_and_alac();
    test_client_identity_and_setup_phase1();
    test_audio_policy_airplay();
    test_airplay_sim();
    printf("airplay_test: ALL PASS\n");
    return 0;
}
