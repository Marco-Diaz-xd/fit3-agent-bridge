/* SPDX-License-Identifier: Apache-2.0 */
/* agent_ui_logic.h: Pure freestanding T9 multi-tap, EaseInOut curve, typewriter,
 * and differentiated haptic pattern sequencer shared by agent.c (.f3x) and host tests.
 *
 * Strictly zero globals, zero .data/.bss, zero libc/libgcc.
 * Verified SM-R390 motor_pattern_table IDs (0x2c2e8b74):
 *   id 1 = [80] ms             (single crisp tap)
 *   id 4 = [100, 100, 100] ms  (double short pulse)
 *   id 5 = [100, 100, 250] ms  (short-then-long ascending pulse)
 *   id 8 = [500] ms            (firm 500 ms buzz)
 */
#ifndef AGENT_UI_LOGIC_H
#define AGENT_UI_LOGIC_H

#ifndef F3_UI_H
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef int i32;
#endif

#define FA_UI_H static __attribute__((unused))

#define FA_T9_COMMIT_MS  900u
#define FA_FLASH_MS      110u
#define FA_SPLASH_MS     1100u

#define FA_VIB_NONE      0u
#define FA_VIB_TAP       1u   /* key / nav click:      id 1 */
#define FA_VIB_ACK       2u   /* phone ACK received:   id 1 */
#define FA_VIB_SEND      3u   /* cmd dispatched:       id 1 + 155ms + id 1 */
#define FA_VIB_REPLY     4u   /* command reply ready:  id 5 */
#define FA_VIB_AI        5u   /* AI answer ready:      id 5 + 480ms + id 1 */
#define FA_VIB_ERR       6u   /* error / timeout:      id 8 */
#define FA_VIB_ALERT     7u   /* urgent push alert:    id 4 + 380ms + id 4 */

typedef struct {
    u8  active;
    u8  key;
    u8  idx;
    u8  used_shift;
    u32 start_ms;
} FaT9;

typedef struct {
    u8  pat;
    u8  pri;
    u8  step;
    u8  pending_id;
    u32 next_ms;
    u32 busy_until;
} FaVib;

FA_UI_H const char *fa_t9_chars(u8 key, u8 shift) {
    switch (key) {
        case 0: return "0+-/*=()#";
        case 1: return ".,?!'-:@";
        case 2: return shift ? "ABC2"  : "abc2";
        case 3: return shift ? "DEF3"  : "def3";
        case 4: return shift ? "GHI4"  : "ghi4";
        case 5: return shift ? "JKL5"  : "jkl5";
        case 6: return shift ? "MNO6"  : "mno6";
        case 7: return shift ? "PQRS7" : "pqrs7";
        case 8: return shift ? "TUV8"  : "tuv8";
        case 9: return shift ? "WXYZ9" : "wxyz9";
        default: return "";
    }
}

FA_UI_H u32 fa_cstr_len(const char *s) {
    u32 n = 0;
    while (s[n]) n++;
    return n;
}

FA_UI_H int fa_t9_commit(FaT9 *t, u8 *shift_io) {
    if (!t->active) return 0;
    if (t->used_shift && shift_io) *shift_io = 0;
    t->active = 0;
    t->used_shift = 0;
    return 1;
}

FA_UI_H int fa_t9_tick(FaT9 *t, u8 *shift_io, u32 now_ms) {
    if (!t->active) return 0;
    if (now_ms - t->start_ms >= FA_T9_COMMIT_MS) {
        return fa_t9_commit(t, shift_io);
    }
    return 0;
}

FA_UI_H int fa_t9_press(FaT9 *t, char *buf, u8 *len_io, u8 max_len,
                        u8 key, u8 *shift_io, u32 now_ms) {
    if (!t || !buf || !len_io || key > 9u) return 0;
    u8 shift = shift_io ? *shift_io : 0u;
    if (t->active && t->key == key && (now_ms - t->start_ms) < FA_T9_COMMIT_MS && *len_io > 0u) {
        const char *cs = fa_t9_chars(key, t->used_shift);
        u32 cn = fa_cstr_len(cs);
        if (cn == 0u) return 0;
        t->idx = (u8)((t->idx + 1u) % cn);
        buf[*len_io - 1u] = cs[t->idx];
        t->start_ms = now_ms;
        return 1;
    }
    if (t->active) {
        fa_t9_commit(t, shift_io);
        shift = shift_io ? *shift_io : 0u;
    }
    if (*len_io >= max_len) return 0;
    u8 use_sh = (u8)((key >= 2u && key <= 9u && shift) ? 1u : 0u);
    const char *cs = fa_t9_chars(key, use_sh);
    if (!cs[0]) return 0;
    buf[*len_io] = cs[0];
    (*len_io)++;
    buf[*len_io] = 0;
    t->active = 1;
    t->key = key;
    t->idx = 0;
    t->used_shift = use_sh;
    t->start_ms = now_ms;
    return 1;
}

FA_UI_H int fa_t9_backspace(FaT9 *t, char *buf, u8 *len_io) {
    if (!t || !buf || !len_io) return 0;
    t->active = 0;
    t->used_shift = 0;
    if (*len_io == 0u) return 0;
    (*len_io)--;
    buf[*len_io] = 0;
    return 1;
}

/* Cosine EaseInOut ping-pong curve: phase 0..29 -> 0..256..0 (zero float/libgcc). */
FA_UI_H u32 fa_ease_pingpong(u32 phase) {
    u32 p = phase % 30u;
    if (p >= 16u) p = 30u - p;
    switch (p) {
        case 0:  return 0u;
        case 1:  return 3u;
        case 2:  return 11u;
        case 3:  return 24u;
        case 4:  return 42u;
        case 5:  return 64u;
        case 6:  return 88u;
        case 7:  return 115u;
        case 8:  return 141u;
        case 9:  return 168u;
        case 10: return 192u;
        case 11: return 214u;
        case 12: return 232u;
        case 13: return 245u;
        case 14: return 253u;
        default: return 256u;
    }
}

FA_UI_H u32 fa_tw_next(u32 shown, u32 total, u32 step) {
    if (shown >= total) return total;
    u32 n = shown + step;
    return (n > total) ? total : n;
}

FA_UI_H u8 fa_vib_pri(u8 pat) {
    switch (pat) {
        case FA_VIB_TAP:   return 1u;
        case FA_VIB_ACK:   return 2u;
        case FA_VIB_SEND:  return 2u;
        case FA_VIB_REPLY: return 3u;
        case FA_VIB_AI:    return 3u;
        case FA_VIB_ERR:   return 4u;
        case FA_VIB_ALERT: return 5u;
        default:           return 0u;
    }
}

/* Blocks lower AND equal priority during busy_until so multi-step bursts are not truncated. */
FA_UI_H u32 fa_vib_start(FaVib *v, u8 pat, u32 now_ms) {
    if (!v || pat == FA_VIB_NONE) return 0u;
    u8 np = fa_vib_pri(pat);
    if (np == 0u) return 0u;
    if (v->pri >= np && (i32)(v->busy_until - now_ms) > 0) return 0u;

    v->pat = pat;
    v->pri = np;
    v->step = 0u;
    v->pending_id = 0u;
    v->next_ms = now_ms;

    switch (pat) {
        case FA_VIB_TAP:
            v->busy_until = now_ms + 90u;
            return 1u;
        case FA_VIB_ACK:
            v->busy_until = now_ms + 90u;
            return 1u;
        case FA_VIB_SEND:
            v->step = 1u;
            v->pending_id = 1u;
            v->next_ms = now_ms + 155u;
            v->busy_until = now_ms + 250u;
            return 1u;
        case FA_VIB_REPLY:
            v->busy_until = now_ms + 460u;
            return 5u;
        case FA_VIB_AI:
            v->step = 1u;
            v->pending_id = 1u;
            v->next_ms = now_ms + 480u;
            v->busy_until = now_ms + 580u;
            return 5u;
        case FA_VIB_ERR:
            v->busy_until = now_ms + 520u;
            return 8u;
        case FA_VIB_ALERT:
            v->step = 1u;
            v->pending_id = 4u;
            v->next_ms = now_ms + 380u;
            v->busy_until = now_ms + 720u;
            return 4u;
        default:
            v->pri = 0u;
            return 0u;
    }
}

FA_UI_H u32 fa_vib_tick(FaVib *v, u32 now_ms) {
    if (!v) return 0u;
    if (v->step && (i32)(now_ms - v->next_ms) >= 0) {
        u32 id = v->pending_id;
        v->step = 0u;
        v->pending_id = 0u;
        return id;
    }
    if (!v->step && v->pri && (i32)(now_ms - v->busy_until) >= 0) {
        v->pri = 0u;
        v->pat = FA_VIB_NONE;
    }
    return 0u;
}

#define FA_APV_ID_MAX 9999u

/* Parse "APV#<1..9999>:<summary>" into id_out and summary_out (zero libc). */
FA_UI_H int fa_parse_approval(const char *msg, u32 *id_out, const char **summary_out) {
    if (!msg || !id_out || !summary_out) return 0;
    if (msg[0] != 'A' || msg[1] != 'P' || msg[2] != 'V' || msg[3] != '#') return 0;
    u32 i = 4u, val = 0u, digits = 0u;
    while (msg[i] >= '0' && msg[i] <= '9') {
        digits++;
        if (digits > 4u) return 0;
        val = val * 10u + (u32)(msg[i] - '0');
        i++;
    }
    if (digits == 0u || val < 1u || val > FA_APV_ID_MAX || msg[i] != ':') return 0;
    *id_out = val;
    *summary_out = msg + i + 1u;
    return 1;
}

/* Format "APPROVE:<id>" or "DENY:<id>" into out[cap] without snprintf. */
FA_UI_H int fa_build_decision_cmd(char *out, u32 cap, int approve, u32 id) {
    if (!out || cap < 14u || id < 1u || id > FA_APV_ID_MAX) return 0;
    const char *pfx = approve ? "APPROVE:" : "DENY:";
    u32 p = 0u;
    while (pfx[p]) {
        if (p + 1u >= cap) return 0;
        out[p] = pfx[p];
        p++;
    }
    char rev[6];
    u32 n = 0u;
    u32 v = id;
    do { rev[n++] = (char)('0' + (v % 10u)); v /= 10u; } while (v && n < 5u);
    if (p + n + 1u > cap) return 0;
    while (n > 0u) out[p++] = rev[--n];
    out[p] = 0;
    return (int)p;
}

#endif
