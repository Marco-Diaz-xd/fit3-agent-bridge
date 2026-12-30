/* SPDX-License-Identifier: Apache-2.0 */
/* agent_proto.h: Freestanding ASCII framing, CRC16-ARC, base64url, anti-replay,
 * chunk guards, and BT-heap byte scanner shared by agent.c (.f3x) and host tests.
 *
 * Wire format (printable ASCII, zero NUL bytes inside payload, <= 96 bytes):
 *   FA1|<kind>|<seq>|<tot>|<off>|<len>|<crc4>|<payload_b64url>;
 *   - kind: watch->phone: 'q' query/cmd, 'b' watch ACK
 *           phone->watch: 'r' reply/data, 'p' push alert, 'a' phone ACK, 'k' keepalive
 *   - seq : u16 decimal 0..65535 (wraparound 65535 -> 0)
 *   - tot : logical message length 0..FA_MSG_MAX (128)
 *   - off : chunk offset 0..tot
 *   - len : chunk raw byte length 0..FA_CHUNK_MAX (48)
 *   - crc4: 4 lowercase hex chars = CRC16-ARC(poly 0xA001, init 0) over
 *           "FA1|<kind>|<seq>|<tot>|<off>|<len>|" + <payload_b64url>
 *   - trailing ';' (0x3B): sentinel so arbitrary SAP CRC bytes in BT heap
 *     are never swallowed into payload_b64url.
 *
 * IMPORTANT: The marker "FA1|" is built byte-by-byte at runtime in fa_build_marker()
 * so it never appears verbatim in .text/.rodata of the watch image. */
#ifndef AGENT_PROTO_H
#define AGENT_PROTO_H

#ifndef F3_UI_H
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef int i32;
#endif

#define FA_SEQ_ID_RESERVED  0xFFFFFFFAu  /* distinct from 0xFFFFFFFE / 0xFFFFFFFD / 0xFFFFFFFC */
#define FA_BT_HEAP_START    0x2011e2f4u  /* fixed BT message heap on R390XXU0AZA3 */
#define FA_BT_HEAP_END      0x2011ee00u
#define FA_SVC_NOTIFY       7u
#define FA_SVC_INBOUND      25u

#define FA_MSG_MAX          128u
#define FA_CHUNK_MAX        48u          /* 48 raw bytes -> 64 b64url chars */
#define FA_FRAME_MAX        96u
#define FA_MIN_FRAME_LEN    20u          /* "FA1|k|0|0|0|0|0000|;" = 20 */
#define FA_REASM_TIMEOUT_MS 4000u

#define FA_OK               0
#define FA_ERR_ARG         -1
#define FA_ERR_FMT         -2
#define FA_ERR_CRC         -3
#define FA_ERR_BOUNDS      -4
#define FA_ERR_B64         -5
#define FA_ERR_SPACE       -6

#define FA_H static __attribute__((unused))

typedef struct {
    u8  kind;                            /* 'q','b' (watch->phone); 'r','p','a','k' (phone->watch) */
    u16 seq;
    u16 tot;
    u16 off;
    u8  len;
    u8  data[FA_CHUNK_MAX];
} FaFrame;

typedef struct {
    u8  buf[FA_MSG_MAX];
    u16 tot;
    u16 got;
    u16 seq;
    u8  active;
    u8  kind;
    u32 start_ms;
} FaReasm;

/* Build marker "FA1|" at runtime using non-literal arithmetic (prevents self-match). */
FA_H void fa_build_marker(u8 out[4]) {
    out[0] = (u8)(0x33u ^ 0x75u);        /* 'F' = 0x46 */
    out[1] = (u8)(0x21u + 0x20u);        /* 'A' = 0x41 */
    out[2] = (u8)(0x60u - 0x2Fu);        /* '1' = 0x31 */
    out[3] = (u8)(0x55u ^ 0x29u);        /* '|' = 0x7C */
}

FA_H u16 fa_crc16_arc_step(u16 crc, u8 b) {
    crc ^= (u16)b;
    for (int k = 0; k < 8; k++) {
        crc = (crc & 1u) ? (u16)((crc >> 1) ^ 0xA001u) : (u16)(crc >> 1);
    }
    return crc;
}

FA_H u16 fa_crc16_arc(const u8 *p, u32 n) {
    u16 crc = 0;
    for (u32 i = 0; i < n; i++) crc = fa_crc16_arc_step(crc, p[i]);
    return crc;
}

FA_H int fa_hex_val(u8 c) {
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
    return -1;
}

FA_H u8 fa_hex_ch(u32 v) {
    v &= 0xFu;
    return (u8)(v < 10u ? ('0' + v) : ('a' + v - 10u));
}

FA_H u8 fa_b64_enc_ch(u32 v) {
    v &= 63u;
    if (v < 26u) return (u8)('A' + v);
    if (v < 52u) return (u8)('a' + (v - 26u));
    if (v < 62u) return (u8)('0' + (v - 52u));
    return (u8)(v == 62u ? '-' : '_');
}

FA_H int fa_b64_dec_ch(u8 c) {
    if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
    if (c >= 'a' && c <= 'z') return (int)(c - 'a' + 26);
    if (c >= '0' && c <= '9') return (int)(c - '0' + 52);
    if (c == '-') return 62;
    if (c == '_') return 63;
    return -1;
}

FA_H int fa_b64url_encode(const u8 *src, u32 slen, u8 *dst, u32 dcap) {
    u32 o = 0, i = 0;
    while (i < slen) {
        u32 rem = slen - i;
        u32 a = src[i];
        u32 b = rem > 1u ? src[i + 1u] : 0u;
        u32 c = rem > 2u ? src[i + 2u] : 0u;
        u32 triple = (a << 16) | (b << 8) | c;
        u32 chars = rem >= 3u ? 4u : (rem == 2u ? 3u : 2u);
        if (o + chars > dcap) return FA_ERR_SPACE;
        dst[o++] = fa_b64_enc_ch(triple >> 18);
        dst[o++] = fa_b64_enc_ch(triple >> 12);
        if (chars >= 3u) dst[o++] = fa_b64_enc_ch(triple >> 6);
        if (chars >= 4u) dst[o++] = fa_b64_enc_ch(triple);
        i += (rem >= 3u ? 3u : rem);
    }
    return (int)o;
}

FA_H int fa_b64url_decode(const u8 *src, u32 slen, u8 *dst, u32 dcap) {
    if ((slen & 3u) == 1u) return FA_ERR_B64;
    u32 o = 0, i = 0;
    while (i < slen) {
        u32 rem = slen - i;
        int v0 = fa_b64_dec_ch(src[i]);
        int v1 = fa_b64_dec_ch(src[i + 1u]);
        if (v0 < 0 || v1 < 0) return FA_ERR_B64;
        if (o + 1u > dcap) return FA_ERR_SPACE;
        dst[o++] = (u8)((v0 << 2) | (v1 >> 4));
        if (rem >= 3u) {
            int v2 = fa_b64_dec_ch(src[i + 2u]);
            if (v2 < 0) return FA_ERR_B64;
            if (o + 1u > dcap) return FA_ERR_SPACE;
            dst[o++] = (u8)(((v1 & 0xFu) << 4) | (v2 >> 2));
            if (rem >= 4u) {
                int v3 = fa_b64_dec_ch(src[i + 3u]);
                if (v3 < 0) return FA_ERR_B64;
                if (o + 1u > dcap) return FA_ERR_SPACE;
                dst[o++] = (u8)(((v2 & 0x3u) << 6) | v3);
            }
        }
        i += (rem >= 4u ? 4u : rem);
    }
    return (int)o;
}

FA_H u32 fa_put_u16_dec(u8 *dst, u32 cap, u32 pos, u16 v) {
    u8 tmp[5];
    int n = 0;
    do { tmp[n++] = (u8)('0' + (v % 10u)); v = (u16)(v / 10u); } while (v && n < 5);
    if (pos + (u32)n > cap) return 0xFFFFFFFFu;
    while (n > 0) dst[pos++] = tmp[--n];
    return pos;
}

FA_H int fa_parse_u16_dec(const u8 *s, u32 n, u16 *out) {
    if (n == 0 || n > 5u) return FA_ERR_FMT;
    u32 v = 0;
    for (u32 i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return FA_ERR_FMT;
        v = v * 10u + (u32)(s[i] - '0');
        if (v > 65535u) return FA_ERR_FMT;
    }
    *out = (u16)v;
    return FA_OK;
}

FA_H int fa_is_valid_kind(u8 k) {
    return k == 'q' || k == 'b' || k == 'r' || k == 'p' || k == 'a' || k == 'k';
}

FA_H int fa_encode_frame(const FaFrame *f, u8 *out, u32 cap) {
    if (!f || !out) return FA_ERR_ARG;
    if (!fa_is_valid_kind(f->kind)) return FA_ERR_FMT;
    if (f->tot > FA_MSG_MAX || f->off > f->tot || f->len > f->tot - f->off || f->len > FA_CHUNK_MAX) {
        return FA_ERR_BOUNDS;
    }
    if (cap > FA_FRAME_MAX) cap = FA_FRAME_MAX;
    u8 marker[4];
    fa_build_marker(marker);
    u32 p = 0;
    if (p + 6u > cap) return FA_ERR_SPACE;
    out[p++] = marker[0]; out[p++] = marker[1]; out[p++] = marker[2]; out[p++] = marker[3];
    out[p++] = f->kind;
    out[p++] = '|';
    p = fa_put_u16_dec(out, cap, p, f->seq); if (p == 0xFFFFFFFFu || p >= cap) return FA_ERR_SPACE;
    out[p++] = '|';
    p = fa_put_u16_dec(out, cap, p, f->tot); if (p == 0xFFFFFFFFu || p >= cap) return FA_ERR_SPACE;
    out[p++] = '|';
    p = fa_put_u16_dec(out, cap, p, f->off); if (p == 0xFFFFFFFFu || p >= cap) return FA_ERR_SPACE;
    out[p++] = '|';
    p = fa_put_u16_dec(out, cap, p, f->len); if (p == 0xFFFFFFFFu || p >= cap) return FA_ERR_SPACE;
    out[p++] = '|';
    if (p + 5u > cap) return FA_ERR_SPACE;
    u32 crc_pos = p;
    out[p++] = '0'; out[p++] = '0'; out[p++] = '0'; out[p++] = '0'; out[p++] = '|';
    int blen = fa_b64url_encode(f->data, f->len, out + p, cap - p);
    if (blen < 0) return blen;
    u32 total = p + (u32)blen;
    if (total + 1u > cap) return FA_ERR_SPACE;
    u16 crc = 0;
    for (u32 i = 0; i < crc_pos; i++) crc = fa_crc16_arc_step(crc, out[i]);
    for (u32 i = crc_pos + 5u; i < total; i++) crc = fa_crc16_arc_step(crc, out[i]);
    out[crc_pos + 0u] = fa_hex_ch((u32)crc >> 12);
    out[crc_pos + 1u] = fa_hex_ch((u32)crc >> 8);
    out[crc_pos + 2u] = fa_hex_ch((u32)crc >> 4);
    out[crc_pos + 3u] = fa_hex_ch((u32)crc);
    out[total++] = ';';
    return (int)total;
}

FA_H int fa_is_frame_char(u8 c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '|' || c == '-' || c == '_';
}

FA_H int fa_decode_frame(const u8 *src, u32 slen, FaFrame *out) {
    if (!src || !out || slen < FA_MIN_FRAME_LEN || slen > FA_FRAME_MAX) return FA_ERR_FMT;
    u8 marker[4];
    fa_build_marker(marker);
    if (src[0] != marker[0] || src[1] != marker[1] || src[2] != marker[2] || src[3] != marker[3]) {
        return FA_ERR_FMT;
    }
    if (src[slen - 1u] != ';') return FA_ERR_FMT;
    u32 body_end = slen - 1u;
    u32 sep[7];
    int ns = 0;
    for (u32 i = 0; i < body_end && ns < 7; i++) {
        if (src[i] == '|') sep[ns++] = i;
    }
    if (ns != 7 || sep[0] != 3u) return FA_ERR_FMT;
    if (sep[1] - sep[0] != 2u) return FA_ERR_FMT;
    u8 kind = src[sep[0] + 1u];
    if (!fa_is_valid_kind(kind)) return FA_ERR_FMT;

    u16 seq = 0, tot = 0, off = 0, len16 = 0;
    if (fa_parse_u16_dec(src + sep[1] + 1u, sep[2] - sep[1] - 1u, &seq) != FA_OK) return FA_ERR_FMT;
    if (fa_parse_u16_dec(src + sep[2] + 1u, sep[3] - sep[2] - 1u, &tot) != FA_OK) return FA_ERR_FMT;
    if (fa_parse_u16_dec(src + sep[3] + 1u, sep[4] - sep[3] - 1u, &off) != FA_OK) return FA_ERR_FMT;
    if (fa_parse_u16_dec(src + sep[4] + 1u, sep[5] - sep[4] - 1u, &len16) != FA_OK) return FA_ERR_FMT;
    if (sep[6] - sep[5] != 5u) return FA_ERR_FMT;

    if (tot > FA_MSG_MAX || off > tot || len16 > tot - off || len16 > FA_CHUNK_MAX) {
        return FA_ERR_BOUNDS;
    }
    u32 crc_pos = sep[5] + 1u;
    int h0 = fa_hex_val(src[crc_pos + 0u]), h1 = fa_hex_val(src[crc_pos + 1u]);
    int h2 = fa_hex_val(src[crc_pos + 2u]), h3 = fa_hex_val(src[crc_pos + 3u]);
    if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return FA_ERR_FMT;
    u16 want_crc = (u16)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);

    u16 got_crc = 0;
    for (u32 i = 0; i < crc_pos; i++) got_crc = fa_crc16_arc_step(got_crc, src[i]);
    for (u32 i = sep[6] + 1u; i < body_end; i++) got_crc = fa_crc16_arc_step(got_crc, src[i]);
    if (got_crc != want_crc) return FA_ERR_CRC;

    u32 pay_start = sep[6] + 1u;
    u32 pay_len = body_end - pay_start;
    u8 dec[FA_CHUNK_MAX];
    int dlen = fa_b64url_decode(src + pay_start, pay_len, dec, FA_CHUNK_MAX);
    if (dlen < 0) return dlen;
    if ((u32)dlen != (u32)len16) return FA_ERR_BOUNDS;

    out->kind = kind;
    out->seq = seq;
    out->tot = tot;
    out->off = off;
    out->len = (u8)len16;
    for (u32 i = 0; i < (u32)len16; i++) out->data[i] = dec[i];
    return FA_OK;
}

/* RFC 1982 16-bit serial window anti-replay: 0xFFFF -> 0x0000 accepted. */
FA_H int fa_seq_is_newer(u16 cand, u16 last, u8 has_last) {
    if (!has_last) return 1;
    u16 diff = (u16)(cand - last);
    return diff > 0u && diff <= 32768u;
}

FA_H int fa_reasm_feed(FaReasm *r, const FaFrame *f, u32 now_ms) {
    if (!r || !f || (f->kind != 'r' && f->kind != 'p')) return FA_ERR_ARG;
    if (f->tot > FA_MSG_MAX || f->off > f->tot || f->len > f->tot - f->off || f->len > FA_CHUNK_MAX) {
        return FA_ERR_BOUNDS;
    }
    if (r->active && (now_ms - r->start_ms > FA_REASM_TIMEOUT_MS || r->kind != f->kind ||
                      r->tot != f->tot || f->seq != (u16)(r->seq + 1u))) {
        r->active = 0; r->got = 0; r->tot = 0; r->kind = 0;
    }
    if (!r->active) {
        if (f->off != 0u) return FA_ERR_BOUNDS;
        r->active = 1; r->kind = f->kind; r->tot = f->tot; r->got = 0; r->seq = f->seq; r->start_ms = now_ms;
    }
    if (f->off != r->got) {
        r->active = 0; r->got = 0; r->tot = 0; r->kind = 0;
        return FA_ERR_BOUNDS;
    }
    for (u32 i = 0; i < f->len; i++) r->buf[f->off + i] = f->data[i];
    r->got = (u16)(r->got + f->len);
    r->seq = f->seq;
    if (r->got == r->tot) {
        r->active = 0;
        return 1;
    }
    return 0;
}

FA_H int fa_scan_mem_opts(const u8 *base, u32 size, const u8 *excl_s, const u8 *excl_e,
                          u8 await_ack, u16 await_seq, u16 last_seq, u8 has_last,
                          u8 only_kind, u8 require_off0, FaFrame *out) {
    if (!base || !out || size < FA_MIN_FRAME_LEN) return 0;
    u8 marker[4];
    fa_build_marker(marker);
    int found_best = 0;
    u16 best_diff = 0xFFFFu;
    u8 best_off0 = 0;
    FaFrame best;
    for (u32 i = 0; i + FA_MIN_FRAME_LEN <= size; i++) {
        const u8 *p = base + i;
        if (excl_s && excl_e && p >= excl_s && p < excl_e) continue;
        if (p[0] != marker[0] || p[1] != marker[1] || p[2] != marker[2] || p[3] != marker[3]) {
            continue;
        }
        u32 max_len = size - i;
        if (max_len > FA_FRAME_MAX) max_len = FA_FRAME_MAX;
        u32 flen = 0;
        while (flen < max_len) {
            const u8 *q = p + flen;
            if (excl_s && excl_e && q >= excl_s && q < excl_e) break;
            if (!fa_is_frame_char(*q)) break;
            flen++;
        }
        if (flen >= max_len || p[flen] != ';') continue;
        u32 total_len = flen + 1u;
        if (total_len < FA_MIN_FRAME_LEN) continue;
        FaFrame cand;
        if (fa_decode_frame(p, total_len, &cand) != FA_OK) continue;
        /* Direction filter: accept ONLY phone->watch ('a','r','p','k'). */
        if (cand.kind == 'q' || cand.kind == 'b') continue;
        if (only_kind && cand.kind != only_kind) continue;
        if (cand.kind == 'a') {
            if (await_ack && cand.seq == await_seq) {
                *out = cand;
                return 1;
            }
            continue;
        }
        if (require_off0 && cand.off != 0u) continue;
        if (!fa_seq_is_newer(cand.seq, last_seq, has_last)) continue;
        if (!has_last) {
            u8 is_off0 = (u8)(cand.off == 0u ? 1 : 0);
            if (!found_best || (is_off0 && !best_off0) ||
                (is_off0 == best_off0 && cand.seq < best.seq)) {
                best = cand;
                best_off0 = is_off0;
                found_best = 1;
            }
        } else {
            u16 diff = (u16)(cand.seq - last_seq);
            if (!found_best || diff < best_diff) {
                best = cand;
                best_diff = diff;
                found_best = 1;
            }
        }
    }
    if (found_best) {
        *out = best;
        return 1;
    }
    return 0;
}

FA_H int fa_scan_mem_kind(const u8 *base, u32 size, const u8 *excl_s, const u8 *excl_e,
                          u8 await_ack, u16 await_seq, u16 last_seq, u8 has_last,
                          u8 only_kind, FaFrame *out) {
    return fa_scan_mem_opts(base, size, excl_s, excl_e,
                            await_ack, await_seq, last_seq, has_last,
                            only_kind, 0u, out);
}

FA_H int fa_scan_mem(const u8 *base, u32 size, const u8 *excl_s, const u8 *excl_e,
                     u8 await_ack, u16 await_seq, u16 last_seq, u8 has_last, FaFrame *out) {
    return fa_scan_mem_kind(base, size, excl_s, excl_e,
                            await_ack, await_seq, last_seq, has_last, 0, out);
}

#endif
