#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../agent_proto.h"

int main(void) {
    u8 mk[4];
    fa_build_marker(mk);
    assert(mk[0] == 'F' && mk[1] == 'A' && mk[2] == '1' && mk[3] == '|');

    assert(fa_crc16_arc((const u8 *)"123456789", 9) == 0xBB3Du);

    const u8 raw[] = { 0x00, 0x01, 0x02, 0x7f, 0x80, 0xfe, 0xff };
    u8 enc[32], dec[32];
    int elen = fa_b64url_encode(raw, sizeof raw, enc, sizeof enc);
    assert(elen > 0);
    for (int i = 0; i < elen; i++) assert(enc[i] != 0 && enc[i] != '=');
    int dlen = fa_b64url_decode(enc, (u32)elen, dec, sizeof dec);
    assert(dlen == (int)sizeof raw && memcmp(raw, dec, sizeof raw) == 0);
    assert(fa_b64url_decode((const u8 *)"A", 1, dec, sizeof dec) == FA_ERR_B64);
    assert(fa_b64url_decode((const u8 *)"AA=A", 4, dec, sizeof dec) == FA_ERR_B64);

    FaFrame tx, rx;
    memset(&tx, 0, sizeof tx);
    tx.kind = 'r'; tx.seq = 65535; tx.tot = 7; tx.off = 0; tx.len = 7;
    memcpy(tx.data, raw, 7);
    u8 wire[FA_FRAME_MAX + 1];
    int wlen = fa_encode_frame(&tx, wire, FA_FRAME_MAX);
    assert(wlen > 0 && wlen <= (int)FA_FRAME_MAX);
    for (int i = 0; i < wlen; i++) assert(wire[i] != 0);
    assert(fa_decode_frame(wire, (u32)wlen, &rx) == FA_OK);
    assert(rx.kind == 'r' && rx.seq == 65535 && rx.tot == 7 && rx.off == 0 && rx.len == 7);
    assert(memcmp(rx.data, raw, 7) == 0);

    u8 bad[FA_FRAME_MAX];
    memcpy(bad, wire, (u32)wlen);
    bad[wlen - 2] = (bad[wlen - 2] == 'A') ? 'B' : 'A';
    assert(fa_decode_frame(bad, (u32)wlen, &rx) == FA_ERR_CRC);
    assert(fa_decode_frame(wire, (u32)(wlen - 1), &rx) == FA_ERR_FMT);
    const char *legacy_d = "FA1|d|1|0|0|0|0000|;";
    assert(fa_decode_frame((const u8 *)legacy_d, (u32)strlen(legacy_d), &rx) == FA_ERR_FMT);

    assert(fa_decode_frame((const u8 *)"FA1|r|1|129|0|0|0000|;", 22, &rx) == FA_ERR_BOUNDS);
    assert(fa_decode_frame((const u8 *)"FA1|r|1|10|11|0|0000|;", 22, &rx) == FA_ERR_BOUNDS);
    assert(fa_decode_frame((const u8 *)"FA1|r|1|10|6|5|0000|;", 21, &rx) == FA_ERR_BOUNDS);
    assert(fa_decode_frame((const u8 *)"FA1|r|1|100|0|49|0000|;", 23, &rx) == FA_ERR_BOUNDS);

    assert(fa_seq_is_newer(0, 65535, 1) == 1);
    assert(fa_seq_is_newer(10, 65535, 1) == 1);
    assert(fa_seq_is_newer(65535, 65535, 1) == 0);
    assert(fa_seq_is_newer(65530, 65535, 1) == 0);
    assert(fa_seq_is_newer(32768, 0, 1) == 1);
    assert(fa_seq_is_newer(32769, 0, 1) == 0);
    assert(fa_seq_is_newer(0, 0, 0) == 1);

    FaReasm rm;
    memset(&rm, 0, sizeof rm);
    FaFrame qwrong = { .kind = 'q', .seq = 1, .tot = 4, .off = 0, .len = 4, .data = {'S','Y','N','C'} };
    assert(fa_reasm_feed(&rm, &qwrong, 100) == FA_ERR_ARG);
    FaFrame c1 = { .kind = 'r', .seq = 65535, .tot = 6, .off = 0, .len = 3, .data = {'A','B','C'} };
    FaFrame c2 = { .kind = 'r', .seq = 0,     .tot = 6, .off = 3, .len = 3, .data = {'D','E','F'} };
    FaFrame p0 = { .kind = 'p', .seq = 0,     .tot = 3, .off = 0, .len = 3, .data = {'A','L','T'} };
    assert(fa_reasm_feed(&rm, &c2, 100) == FA_ERR_BOUNDS);
    assert(fa_reasm_feed(&rm, &c1, 100) == 0);
    assert(fa_reasm_feed(&rm, &c2, 500) == 1);
    assert(memcmp(rm.buf, "ABCDEF", 6) == 0);
    assert(fa_reasm_feed(&rm, &c1, 600) == 0);
    assert(fa_reasm_feed(&rm, &p0, 650) == 1);
    assert(memcmp(rm.buf, "ALT", 3) == 0);

    FaFrame ask_f;
    memset(&ask_f, 0, sizeof ask_f);
    ask_f.kind = 'q'; ask_f.seq = 65535; ask_f.tot = 48; ask_f.off = 0; ask_f.len = 48;
    memcpy(ask_f.data, "ASK:", 4);
    memset(ask_f.data + 4, 'A', 44);
    u8 ask_wire[FA_FRAME_MAX + 1];
    int ask_len = fa_encode_frame(&ask_f, ask_wire, FA_FRAME_MAX);
    assert(ask_len > 0 && ask_len <= (int)FA_FRAME_MAX);

    u8 heap[512];
    memset(heap, 0xAA, sizeof heap);
    memcpy(heap + 1, bad, (u32)wlen);
    memcpy(heap + 7, wire, (u32)wlen);
    assert(fa_scan_mem(heap, sizeof heap, 0, 0, 0, 0, 65534, 1, &rx) == 1 && rx.seq == 65535);
    assert(fa_scan_mem(heap, sizeof heap, 0, 0, 0, 0, 65535, 1, &rx) == 0);
    assert(fa_scan_mem(heap, sizeof heap, heap, heap + sizeof heap, 0, 0, 65534, 1, &rx) == 0);

    FaFrame orphan1 = { .kind = 'r', .seq = 51, .tot = 6, .off = 3, .len = 3, .data = {'D','E','F'} };
    FaFrame fresh0  = { .kind = 'r', .seq = 52, .tot = 3, .off = 0, .len = 3, .data = {'N','E','W'} };
    u8 ow1[FA_FRAME_MAX + 1], fw0[FA_FRAME_MAX + 1];
    int ol1 = fa_encode_frame(&orphan1, ow1, FA_FRAME_MAX);
    int fl0 = fa_encode_frame(&fresh0, fw0, FA_FRAME_MAX);
    memset(heap, 0xAA, sizeof heap);
    memcpy(heap + 8, ow1, (u32)ol1);
    assert(fa_scan_mem_opts(heap, sizeof heap, 0, 0, 0, 0, 50, 1, 'r', 1, &rx) == 0);
    memcpy(heap + 96, fw0, (u32)fl0);
    assert(fa_scan_mem_opts(heap, sizeof heap, 0, 0, 0, 0, 50, 1, 'r', 1, &rx) == 1 && rx.seq == 52);

    FaReasm rbad;
    memset(&rbad, 0, sizeof rbad);
    FaFrame g0 = { .kind = 'r', .seq = 60, .tot = 6, .off = 0, .len = 3, .data = {'A','B','C'} };
    FaFrame g_bad_off = { .kind = 'r', .seq = 61, .tot = 6, .off = 1, .len = 3, .data = {'X','Y','Z'} };
    assert(fa_reasm_feed(&rbad, &g0, 3000u) == 0 && rbad.active == 1);
    assert(fa_reasm_feed(&rbad, &g_bad_off, 3010u) == FA_ERR_BOUNDS && rbad.active == 0);

    FaFrame self_q = { .kind = 'q', .seq = 42, .tot = 4, .off = 0, .len = 4, .data = {'S','Y','N','C'} };
    FaFrame ack = { .kind = 'a', .seq = 42, .tot = 0, .off = 0, .len = 0 };
    u8 qwire[FA_FRAME_MAX + 1], awire[FA_FRAME_MAX + 1];
    int qlen = fa_encode_frame(&self_q, qwire, FA_FRAME_MAX);
    int alen = fa_encode_frame(&ack, awire, FA_FRAME_MAX);
    memset(heap, 0xAA, sizeof heap);
    memcpy(heap + 4, qwire, (u32)qlen);
    assert(fa_scan_mem(heap, sizeof heap, 0, 0, 1, 42, 0, 0, &rx) == 0);
    memcpy(heap + 80, awire, (u32)alen);
    assert(fa_scan_mem(heap, sizeof heap, 0, 0, 1, 42, 0, 0, &rx) == 1 && rx.kind == 'a');

    printf("ALL AGENT PROTOCOL HOST TESTS PASSED (wire_len=%d)\n", wlen);
    return 0;
}
