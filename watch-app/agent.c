/* SPDX-License-Identifier: Apache-2.0 */
/* agent.c: Open-source Fit3 wrist agent client (.f3x) for Samsung Galaxy Fit3
 * (SM-R390, exact firmware R390XXU0AZA3, fit3-toolkit v0.2.0).
 *
 * Strictly freestanding C: zero globals except APP_EXPORT(f3x_app), zero .data/.bss,
 * zero libc/libgcc, ASCII-only watch-face fonts, single app_malloc(sizeof(AgentState)).
 *
 * Features:
 *   - Procedural geometric emblem (agent_sprites.h, LV_IMG_CF_INDEXED_4BIT; swap with --src).
 *   - 1.1s tap-skippable halo splash, EaseInOut pulse bar, status dots, typewriter reveal,
 *     reactive ring border, and 110ms tactile key flash.
 *   - Dual keyboard: T9 multi-tap (default, 80x50 px keys) + QWERTY toggle (<=44 ASCII chars).
 *   - Differentiated non-blocking haptic sequencer using verified motor_once IDs (1,4,5,8).
 *   - Customizable labels, palette & OPS commands in brand_config.h (or brand_local.h). */
#include "ui.h"
#include "brand_config.h"
#include "agent_proto.h"
#include "agent_sprites.h"
#include "agent_ui_logic.h"

#define FA_SAVE_PATH        "/user/agent.sav"
#define FA_SAVE_MAGIC       0x31544741u              /* "AGT1" per-kind rx anti-replay */

#define FA_SCR_HOME         0
#define FA_SCR_NOTIS        1
#define FA_SCR_OPS          2
#define FA_SCR_MSG          3
#define FA_SCR_KBD          4
#define FA_SCR_APV          5
#define FA_SCR_SPLASH       6

#define FA_TICK_MS          50u                      /* 20 Hz UI anim / haptics */
#define FA_POLL_MS          100u                     /* 10 Hz BT heap scan throttle */
#define FA_ACK_MS           1000u
#define FA_REPLY_MS         12000u
#define FA_REPLY_MS_ASK     22000u
#define FA_ACK_RETRIES      3u
#define FA_WAKE_CAP_MS      15000u
#define FA_WAKE_CAP_ASK_MS  25000u
#define FA_ALERT_WAKE_MS    6000u
#define FA_NOTICE_BUF       0x600u
#define FA_NOTIS_SHOW       4
#define FA_KB_MAX           44u                      /* "ASK:" (4) + 44 = 48 (FA_CHUNK_MAX) */
#define FA_KB_KEYS          32
#define FA_STATUS_CAP       132u
#define FA_TW_STEP          3u

#define FA_TRACK_W          224
#define FA_PILL_W           56

#define K_CHAR              0
#define K_SHIFT             1
#define K_SYM               2
#define K_SPACE             3
#define K_DEL               4
#define K_T9                5

#define FA_ACC_NONE         0xFFu
#define FA_ACC_IDLE         0u
#define FA_ACC_WAIT         1u
#define FA_ACC_ALERT        2u
#define FA_ACC_ERR          3u
#define FA_ACC_NOLINK       4u

/* Verified firmware hooks (fit3-toolkit docs/details.md, docs/symbols.csv). */
#define fa_phone_linked()              F(0x2c0e6ef4, u32, (void))()
#define fa_send_reply(seq, text, n)    F(0x2c112f58, u32, (u32, const char *, u32))(seq, text, n)
#define fa_fetch_notice(buf, g, i, fl) F(0x2c0ed1f8, void, (void *, u32, u32, u32, void *))(buf, 1, g, i, fl)
#define fa_keep_screen_on()            F(0x2c224f2c, void, (void))()
#define fa_set_border_color(o, c)      F(0x2c27d584, void, (lv_obj_t *, u16, u32))(o, c, 0)
#define fa_set_border_opa(o, v)        F(0x2c27d5a4, void, (lv_obj_t *, u32, u32))(o, v, 0)
#define fa_set_img_opa(o, v)           F(0x2c27d600, void, (lv_obj_t *, u32, u32))(o, v, 0)

typedef struct {
    u32 magic;
    u16 seq_tx;
    u16 seq_rx_r;
    u16 seq_rx_p;
    u16 seq_rx_k;
    u8  has_rx_r;
    u8  has_rx_p;
    u8  has_rx_k;
    u8  last_cmd;
} AgentSaveFile;

typedef struct {
    lv_obj_t *o;
    char ch;
    u8 code;
    u16 bg;
} FaKey;

typedef struct {
    u16 seq_tx;
    u16 seq_rx_r;
    u16 seq_rx_p;
    u16 seq_rx_k;
    u8  has_rx_r;
    u8  has_rx_p;
    u8  has_rx_k;
    u8  last_cmd;
    u8  linked;
    u8  scr;
    u8  dirty;
    u8  await_ack;
    u8  await_reply;
    u8  is_ask;
    u8  err_flash;
    u8  retries;
    u8  tx_len;
    u8  has_alert;
    u8  alert_flash;
    u8  has_apv;
    u8  kb_len;
    u8  kb_shift;
    u8  kb_sym;
    u8  kb_t9_mode;
    u8  kb_nkeys;
    u8  tw_active;
    u8  tw_len;
    u8  tw_tot;
    u8  accent_mode;
    u8  accent_is_ask;
    u16 tx_seq;
    u16 flash_bg;
    u32 anim_tick;
    u32 dirty_t;
    u32 tx_t;
    u32 reply_t;
    u32 wake_t;
    u32 last_rx_t;
    u32 alert_wake_t;
    u32 splash_t;
    u32 last_poll_t;
    u32 flash_t;
    u32 apv_id;
    u32 apv_shown_t;
    FaT9 t9;
    FaVib vib;
    FaReasm reasm_r;
    FaReasm reasm_p;
    u8  tx_buf[FA_FRAME_MAX + 1];
    char status_txt[FA_STATUS_CAP];
    char tw_disp[FA_STATUS_CAP];
    char last_alert[FA_STATUS_CAP];
    char apv_txt[FA_STATUS_CAP];
    char kb_buf[FA_KB_MAX + 2];
    char t_link[TXT_MAX];
    char t_info[TXT_MAX];
    char t_kbcnt[TXT_MAX];
    char t_kmode[TXT_MAX];
    char t_noti[FA_NOTIS_SHOW][TXT_MAX];
    FaKey kb_keys[FA_KB_KEYS];
    lv_obj_t *root, *card, *eye_ring, *img_head;
    lv_obj_t *pulse_track, *pulse_pill;
    lv_obj_t *ov_splash, *sp_ring_a, *sp_ring_b, *sp_img, *sp_bar, *sp_pill;
    lv_obj_t *ov_notis, *ov_ops, *ov_msg, *ov_kbd, *ov_apv;
    lv_obj_t *l_link, *l_status, *l_info, *dot_link;
    lv_obj_t *l_noti[FA_NOTIS_SHOW];
    lv_obj_t *l_msg, *l_msg_hdr, *l_apv_txt;
    lv_obj_t *l_kb_txt, *l_kb_cnt, *l_kb_mode, *kb_pad;
    lv_obj_t *flash_obj;
    lv_obj_t *b_status, *b_bat, *b_ask, *b_ops, *b_notis;
    lv_obj_t *b_noti_back;
    lv_obj_t *b_op1, *b_op2, *b_ping, *b_alert, *b_op3, *b_ops_back;
    lv_obj_t *b_msg_back, *b_kb_back, *b_kb_mode, *b_kb_send;
    lv_obj_t *b_apv_yes, *b_apv_no, *b_apv_back;
    lv_timer_t *timer;
} AgentState;

static void fa_vib(AgentState *s, u8 pat) {
    u32 id = fa_vib_start(&s->vib, pat, lv_tick_get());
    if (id) motor_once(id, 1);
}

static void fa_copy_ascii(char *dst, u32 cap, const u8 *src, u32 n) {
    u32 o = 0;
    for (u32 i = 0; i < n && o + 1u < cap; i++) {
        u8 c = src[i];
        dst[o++] = (c == '\n' || (c >= 32u && c < 127u)) ? (char)c : '?';
    }
    dst[o] = 0;
}

static void fa_set_str(AgentState *s, const char *msg) {
    u32 i = 0;
    while (msg[i] && i + 1u < sizeof(s->status_txt)) { s->status_txt[i] = msg[i]; i++; }
    s->status_txt[i] = 0;
    s->tw_active = 0;
}

static void fa_start_typewriter(AgentState *s) {
    u32 n = fa_cstr_len(s->status_txt);
    if (n > FA_STATUS_CAP - 1u) n = FA_STATUS_CAP - 1u;
    if (n <= 4u) {
        s->tw_active = 0;
        lv_label_set_text(s->l_status, s->status_txt);
        return;
    }
    s->tw_active = 1;
    s->tw_tot = (u8)n;
    s->tw_len = 2u;
    s->tw_disp[0] = s->status_txt[0];
    s->tw_disp[1] = s->status_txt[1];
    s->tw_disp[2] = 0;
    lv_label_set_text(s->l_status, s->tw_disp);
}

static void fa_save(AgentState *s) {
    AgentSaveFile f;
    fill8(&f, 0, sizeof f);
    f.magic = FA_SAVE_MAGIC;
    f.seq_tx = s->seq_tx;
    f.seq_rx_r = s->seq_rx_r;
    f.seq_rx_p = s->seq_rx_p;
    f.seq_rx_k = s->seq_rx_k;
    f.has_rx_r = s->has_rx_r;
    f.has_rx_p = s->has_rx_p;
    f.has_rx_k = s->has_rx_k;
    f.last_cmd = s->last_cmd;
    s->dirty = 0;
    blob_save(FA_SAVE_PATH, &f, sizeof f);
}

static void fa_flush(AgentState *s) {
    if (s->dirty) fa_save(s);
}

static void fa_mark_dirty(AgentState *s) {
    s->dirty = 1;
    s->dirty_t = lv_tick_get();
}

static void fa_show_ov(lv_obj_t *ov, int on) {
    if (on) lv_obj_clear_flag(ov, FL_HIDDEN);
    else lv_obj_add_flag(ov, FL_HIDDEN);
}

static void fa_flash_clear(AgentState *s) {
    if (s->flash_obj) {
        set_bg_color(s->flash_obj, s->flash_bg);
        s->flash_obj = 0;
    }
}

static void fa_kb_update_text(AgentState *s) {
    char disp[FA_KB_MAX + 5];
    u32 o = 0;
    if (s->t9.active && s->kb_len > 0u) {
        for (u32 i = 0; i + 1u < s->kb_len && o + 4u < sizeof(disp); i++) {
            disp[o++] = s->kb_buf[i];
        }
        disp[o++] = '[';
        disp[o++] = s->kb_buf[s->kb_len - 1u];
        disp[o++] = ']';
    } else {
        for (u32 i = 0; i < s->kb_len && i < FA_KB_MAX; i++) disp[o++] = s->kb_buf[i];
        disp[o++] = '_';
    }
    disp[o] = 0;
    lv_label_set_text(s->l_kb_txt, disp);

    char cnt[12];
    char *p = putn(cnt, s->kb_len, 1);
    p = put(p, "/");
    putn(p, FA_KB_MAX, 1);
    set_txt(s->l_kb_cnt, s->t_kbcnt, cnt);
    set_txt(s->l_kb_mode, s->t_kmode, s->kb_t9_mode ? "T9" : "QW");
}

static u8 fa_accent_mode_now(const AgentState *s) {
    if (s->await_ack || s->await_reply) return FA_ACC_WAIT;
    if (s->alert_flash) return FA_ACC_ALERT;
    if (s->err_flash) return FA_ACC_ERR;
    if (!s->linked) return FA_ACC_NOLINK;
    return FA_ACC_IDLE;
}

static void fa_update_accents(AgentState *s) {
    u8 mode = fa_accent_mode_now(s);
    if (mode == s->accent_mode && (mode != FA_ACC_WAIT || s->accent_is_ask == s->is_ask)) {
        return;
    }
    s->accent_mode = mode;
    s->accent_is_ask = s->is_ask;

    if (mode == FA_ACC_WAIT) {
        fa_set_border_color(s->eye_ring, C_FA_CYAN);
        fa_set_border_color(s->card, C_FA_CYAN);
        fa_set_border_opa(s->card, 170);
        set_bg_color(s->pulse_pill, s->is_ask ? C_FA_CYAN : C_FA_BLUE);
        lv_obj_set_size(s->pulse_pill, FA_PILL_W, 6);
        lv_obj_set_pos(s->pulse_pill, 0, 0);
        lv_obj_clear_flag(s->pulse_track, FL_HIDDEN);
    } else if (mode == FA_ACC_ALERT || mode == FA_ACC_ERR) {
        fa_set_border_color(s->eye_ring, C_WARN);
        fa_set_border_color(s->card, C_WARN);
        set_bg_color(s->pulse_pill, C_WARN);
        lv_obj_set_size(s->pulse_pill, FA_TRACK_W, 6);
        lv_obj_set_pos(s->pulse_pill, 0, 0);
        lv_obj_clear_flag(s->pulse_track, FL_HIDDEN);
    } else if (mode == FA_ACC_NOLINK) {
        fa_set_border_color(s->eye_ring, C_WARN);
        fa_set_border_color(s->card, C_LINE);
        fa_set_border_opa(s->eye_ring, 210);
        fa_set_border_opa(s->card, 150);
        lv_obj_add_flag(s->pulse_track, FL_HIDDEN);
    } else {
        fa_set_border_color(s->eye_ring, C_FA_RING);
        fa_set_border_color(s->card, C_FA_BLUE);
        fa_set_border_opa(s->eye_ring, 210);
        fa_set_border_opa(s->card, 150);
        lv_obj_add_flag(s->pulse_track, FL_HIDDEN);
    }
}

static void fa_render(AgentState *s) {
    set_bg_color(s->dot_link, s->linked ? C_FA_CYAN : C_WARN);
    set_txt(s->l_link, s->t_link, s->linked ? "LINK OK" : "NO LINK");
    if (s->await_ack) set_txt(s->l_info, s->t_info, "WAIT ACK.");
    else if (s->await_reply) set_txt(s->l_info, s->t_info, s->is_ask ? "WAIT AI." : "WAIT REPLY.");
    else if (s->alert_flash) set_txt(s->l_info, s->t_info, "ALERT!");
    else if (s->err_flash) set_txt(s->l_info, s->t_info, "ERROR");
    else if (s->last_rx_t) set_txt(s->l_info, s->t_info, "RX OK");
    else set_txt(s->l_info, s->t_info, FA_READY_TEXT);

    if (!s->tw_active) lv_label_set_text(s->l_status, s->status_txt);
    fa_update_accents(s);

    fa_show_ov(s->ov_splash, s->scr == FA_SCR_SPLASH);
    fa_show_ov(s->ov_notis, s->scr == FA_SCR_NOTIS);
    fa_show_ov(s->ov_ops, s->scr == FA_SCR_OPS);
    fa_show_ov(s->ov_msg, s->scr == FA_SCR_MSG);
    fa_show_ov(s->ov_kbd, s->scr == FA_SCR_KBD);
    fa_show_ov(s->ov_apv, s->scr == FA_SCR_APV);
}

static void fa_open_msg(AgentState *s, const char *hdr, const char *body) {
    s->tw_active = 0;
    s->scr = FA_SCR_MSG;
    lv_label_set_text(s->l_msg_hdr, hdr);
    lv_label_set_text(s->l_msg, body);
    fa_render(s);
}

static void fa_send_ack(u16 seq) {
    FaFrame f;
    fill8(&f, 0, sizeof f);
    f.kind = 'b'; f.seq = seq; f.tot = 0; f.off = 0; f.len = 0;
    u8 buf[FA_FRAME_MAX + 1];
    int n = fa_encode_frame(&f, buf, FA_FRAME_MAX);
    if (n > 0) {
        buf[n] = 0;
        fa_send_reply(FA_SEQ_ID_RESERVED, (const char *)buf, (u32)n);
    }
}

static int fa_send_cmd(AgentState *s, u8 cmd_id, const char *cmd, u8 is_ask) {
    if (s->await_ack || s->await_reply) {
        fa_vib(s, FA_VIB_ERR);
        return 0;
    }
    s->linked = (u8)(fa_phone_linked() ? 1 : 0);
    s->alert_flash = 0;
    s->err_flash = 0;
    if (!s->linked) {
        s->err_flash = 1;
        fa_set_str(s, FA_NO_LINK_HINT);
        fa_vib(s, FA_VIB_ERR);
        fa_render(s);
        return 0;
    }
    if (!cmd) {
        s->err_flash = 1;
        fa_set_str(s, "Empty cmd");
        fa_vib(s, FA_VIB_ERR);
        fa_render(s);
        return 0;
    }
    u32 clen = 0;
    while (cmd[clen] && clen <= FA_CHUNK_MAX) clen++;
    if (clen == 0u || clen > FA_CHUNK_MAX) {
        s->err_flash = 1;
        fa_set_str(s, clen == 0u ? "Empty cmd" : "Cmd too long");
        fa_vib(s, FA_VIB_ERR);
        fa_render(s);
        return 0;
    }
    FaFrame f;
    fill8(&f, 0, sizeof f);
    f.kind = 'q';
    f.seq = s->seq_tx++;
    f.tot = (u16)clen;
    f.off = 0;
    f.len = (u8)clen;
    for (u32 i = 0; i < clen; i++) f.data[i] = (u8)cmd[i];

    int n = fa_encode_frame(&f, s->tx_buf, FA_FRAME_MAX);
    if (n <= 0) {
        s->err_flash = 1;
        fa_set_str(s, "Encode error");
        fa_vib(s, FA_VIB_ERR);
        fa_render(s);
        return 0;
    }
    s->tx_buf[n] = 0;
    s->tx_len = (u8)n;
    s->tx_seq = f.seq;
    s->last_cmd = cmd_id;
    s->await_ack = 1;
    s->await_reply = 1;
    s->is_ask = is_ask;
    s->retries = 0;
    s->anim_tick = 0;
    s->tx_t = lv_tick_get();
    s->reply_t = s->tx_t;
    s->wake_t = s->tx_t;
    fa_save(s);
    fa_set_str(s, cmd);
    fa_send_reply(FA_SEQ_ID_RESERVED, (const char *)s->tx_buf, (u32)n);
    fa_vib(s, FA_VIB_SEND);
    fa_render(s);
    return 1;
}

static void fa_kb_click(lv_event_t *e);

static void fa_kb_add(AgentState *s, i32 x, i32 y, i32 w, i32 h, const char *lab, u8 code, char ch, u16 bg) {
    if (s->kb_nkeys >= FA_KB_KEYS) return;
    FaKey *K = &s->kb_keys[s->kb_nkeys++];
    K->code = code;
    K->ch = ch;
    K->bg = bg;
    K->o = mk_box(s->kb_pad, x, y, w, h, 8, bg);
    fa_set_border_color(K->o, C_FA_BLUE);
    set_border_width(K->o, 1);
    fa_set_border_opa(K->o, 90);
    mk_text(K->o, 0, 11, w, FT_SMALL, C_FA_ICE, ALIGN_CENTER, lab);
    lv_obj_add_event_cb(K->o, fa_kb_click, 0, s);
}

static void fa_kb_row(AgentState *s, const char *chars, i32 y) {
    u32 cnt = fa_cstr_len(chars);
    i32 x0 = (SCREEN_W - ((i32)(cnt - 1u) * 25 + 24)) / 2;
    for (u32 i = 0; i < cnt; i++) {
        char lab[2];
        lab[0] = chars[i];
        lab[1] = 0;
        fa_kb_add(s, x0 + (i32)i * 25, y, 24, 50, lab, K_CHAR, chars[i], C_FA_KEY);
    }
}

static void fa_kb_rebuild(AgentState *s) {
    s->flash_obj = 0;
    lv_obj_clean(s->kb_pad);
    s->kb_nkeys = 0;
    if (s->kb_t9_mode) {
        u8 sh = s->kb_shift;
        fa_kb_add(s, 4,   0, 80, 50, "1 .,?",  K_T9, 1, C_FA_KEY);
        fa_kb_add(s, 88,  0, 80, 50, sh ? "2 ABC" : "2 abc", K_T9, 2, C_FA_KEY);
        fa_kb_add(s, 172, 0, 80, 50, sh ? "3 DEF" : "3 def", K_T9, 3, C_FA_KEY);

        fa_kb_add(s, 4,   56, 80, 50, sh ? "4 GHI" : "4 ghi", K_T9, 4, C_FA_KEY);
        fa_kb_add(s, 88,  56, 80, 50, sh ? "5 JKL" : "5 jkl", K_T9, 5, C_FA_KEY);
        fa_kb_add(s, 172, 56, 80, 50, sh ? "6 MNO" : "6 mno", K_T9, 6, C_FA_KEY);

        fa_kb_add(s, 4,   112, 80, 50, sh ? "7 PQRS" : "7 pqrs", K_T9, 7, C_FA_KEY);
        fa_kb_add(s, 88,  112, 80, 50, sh ? "8 TUV"  : "8 tuv",  K_T9, 8, C_FA_KEY);
        fa_kb_add(s, 172, 112, 80, 50, sh ? "9 WXYZ" : "9 wxyz", K_T9, 9, C_FA_KEY);

        fa_kb_add(s, 4,   168, 54, 50, sh ? "AB" : "ab", K_SHIFT, 0, sh ? C_FA_BLUE : C_FA_KEY);
        fa_kb_add(s, 62,  168, 90, 50, "SPACE",          K_SPACE, ' ', C_FA_KEY);
        fa_kb_add(s, 156, 168, 44, 50, "0",              K_T9,    0, C_FA_KEY);
        fa_kb_add(s, 204, 168, 48, 50, "<",              K_DEL,   0, C_FA_KEY);
    } else {
        if (s->kb_sym) {
            fa_kb_row(s, "1234567890", 0);
            fa_kb_row(s, "?!.,:-/+*=", 56);
            fa_kb_row(s, "()@#_'", 112);
        } else if (s->kb_shift) {
            fa_kb_row(s, "QWERTYUIOP", 0);
            fa_kb_row(s, "ASDFGHJKL", 56);
            fa_kb_row(s, "ZXCVBNM", 112);
        } else {
            fa_kb_row(s, "qwertyuiop", 0);
            fa_kb_row(s, "asdfghjkl", 56);
            fa_kb_row(s, "zxcvbnm", 112);
        }
        fa_kb_add(s, 3,   168, 38,  50, s->kb_shift ? "AB" : "ab", K_SHIFT, 0, s->kb_shift ? C_FA_BLUE : C_FA_KEY);
        fa_kb_add(s, 45,  168, 54,  50, s->kb_sym ? "abc" : "123", K_SYM, 0, C_FA_KEY);
        fa_kb_add(s, 103, 168, 114, 50, "_", K_SPACE, ' ', C_FA_KEY);
        fa_kb_add(s, 221, 168, 32,  50, "<", K_DEL, 0, C_FA_KEY);
    }
    fa_kb_update_text(s);
}

static void fa_kb_close(AgentState *s) {
    s->flash_obj = 0;
    s->t9.active = 0;
    s->t9.used_shift = 0;
    lv_obj_clean(s->kb_pad);
    s->kb_nkeys = 0;
    s->scr = FA_SCR_HOME;
}

static void fa_kb_flash(AgentState *s, FaKey *K, u32 now) {
    fa_flash_clear(s);
    s->flash_obj = K->o;
    s->flash_bg = K->bg;
    s->flash_t = now;
    set_bg_color(K->o, C_FA_CYAN);
}

static void fa_kb_click(lv_event_t *e) {
    AgentState *s = (AgentState *)lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_target(e);
    if (lv_event_get_code(e) != EV_CLICKED) return;
    u32 i = 0;
    while (i < s->kb_nkeys && s->kb_keys[i].o != t) i++;
    if (i >= s->kb_nkeys) return;
    FaKey *K = &s->kb_keys[i];
    u32 now = lv_tick_get();

    if (K->code == K_T9) {
        u8 prev_shift = s->kb_shift;
        int ok = fa_t9_press(&s->t9, s->kb_buf, &s->kb_len, FA_KB_MAX, (u8)K->ch, &s->kb_shift, now);
        fa_vib(s, ok ? FA_VIB_TAP : FA_VIB_ERR);
        if (s->kb_shift != prev_shift) {
            fa_kb_rebuild(s);
        } else {
            fa_kb_flash(s, K, now);
            fa_kb_update_text(s);
        }
    } else if (K->code == K_CHAR || K->code == K_SPACE) {
        u8 prev_shift = s->kb_shift;
        if (s->t9.active) fa_t9_commit(&s->t9, &s->kb_shift);
        if (s->kb_len < FA_KB_MAX) {
            s->kb_buf[s->kb_len++] = K->ch;
            s->kb_buf[s->kb_len] = 0;
            fa_vib(s, FA_VIB_TAP);
            if (K->code == K_CHAR && s->kb_shift && !s->kb_sym) {
                s->kb_shift = 0;
            }
            if (s->kb_shift != prev_shift) {
                fa_kb_rebuild(s);
            } else {
                fa_kb_flash(s, K, now);
                fa_kb_update_text(s);
            }
        } else {
            fa_vib(s, FA_VIB_ERR);
            if (s->kb_shift != prev_shift) fa_kb_rebuild(s);
            else fa_kb_flash(s, K, now);
        }
    } else if (K->code == K_DEL) {
        int del = fa_t9_backspace(&s->t9, s->kb_buf, &s->kb_len);
        fa_vib(s, del ? FA_VIB_TAP : FA_VIB_ERR);
        fa_kb_flash(s, K, now);
        fa_kb_update_text(s);
    } else if (K->code == K_SHIFT) {
        fa_t9_commit(&s->t9, &s->kb_shift);
        s->kb_sym = 0;
        s->kb_shift = (u8)(!s->kb_shift);
        fa_vib(s, FA_VIB_TAP);
        fa_kb_rebuild(s);
    } else if (K->code == K_SYM) {
        fa_t9_commit(&s->t9, &s->kb_shift);
        s->kb_sym = (u8)(!s->kb_sym);
        fa_vib(s, FA_VIB_TAP);
        fa_kb_rebuild(s);
    }
}

/* Safe notice inspection using documented R390XXU0AZA3 record offsets (+0x1b8, +0x47c, +0x524). */
static void fa_load_notices(AgentState *s) {
    u8 *tmp = (u8 *)app_malloc(FA_NOTICE_BUF);
    if (!tmp) {
        set_txt(s->l_noti[0], s->t_noti[0], "No heap (0x600)");
        for (int i = 1; i < FA_NOTIS_SHOW; i++) set_txt(s->l_noti[i], s->t_noti[i], "");
        return;
    }
    int shown = 0;
    for (u32 g = 0; g < 64u && shown < FA_NOTIS_SHOW; g++) {
        u8 cnt = 0;
        fill8(tmp, 0, FA_NOTICE_BUF);
        fa_fetch_notice(tmp, g, 0, &cnt);
        if (cnt == 0) continue;
        u32 idx = (u32)(cnt - 1u);
        fill8(tmp, 0, FA_NOTICE_BUF);
        fa_fetch_notice(tmp, g, idx, &cnt);
        char line[TXT_MAX];
        fa_copy_ascii(line, TXT_MAX, tmp + 0x1b8u, TXT_MAX - 1u);
        if (!line[0]) fa_copy_ascii(line, TXT_MAX, tmp + 0x47cu, TXT_MAX - 1u);
        if (!line[0]) fa_copy_ascii(line, TXT_MAX, tmp + 0x524u, TXT_MAX - 1u);
        if (line[0]) {
            set_txt(s->l_noti[shown], s->t_noti[shown], line);
            shown++;
        }
    }
    app_free(tmp);
    if (shown == 0) {
        set_txt(s->l_noti[0], s->t_noti[0], "No recent notis");
        shown = 1;
    }
    for (int i = shown; i < FA_NOTIS_SHOW; i++) set_txt(s->l_noti[i], s->t_noti[i], "");
}

static void fa_poll_bt_heap(AgentState *s, u32 now) {
    const u8 *base = (const u8 *)FA_BT_HEAP_START;
    u32 size = FA_BT_HEAP_END - FA_BT_HEAP_START;
    const u8 *excl_s = (const u8 *)s;
    const u8 *excl_e = excl_s + sizeof(AgentState);
    FaFrame rx;

    if (s->reasm_r.active && (now - s->reasm_r.start_ms > FA_REASM_TIMEOUT_MS)) {
        s->reasm_r.active = 0; s->reasm_r.got = 0; s->reasm_r.tot = 0; s->reasm_r.kind = 0;
    }
    if (s->reasm_p.active && (now - s->reasm_p.start_ms > FA_REASM_TIMEOUT_MS)) {
        s->reasm_p.active = 0; s->reasm_p.got = 0; s->reasm_p.tot = 0; s->reasm_p.kind = 0;
    }

    if (s->await_ack && fa_scan_mem_kind(base, size, excl_s, excl_e,
                                         1, s->tx_seq, 0, 0, 'a', &rx)) {
        s->await_ack = 0;
        s->last_rx_t = now;
        s->reply_t = now;
        fa_vib(s, FA_VIB_ACK);
        fa_render(s);
        return;
    }

    if (fa_scan_mem_opts(base, size, excl_s, excl_e,
                         0, 0, s->seq_rx_r, s->has_rx_r, 'r',
                         (u8)(!s->reasm_r.active), &rx)) {
        int done = fa_reasm_feed(&s->reasm_r, &rx, now);
        if (done < 0) return;
        s->seq_rx_r = rx.seq;
        s->has_rx_r = 1;
        s->last_rx_t = now;
        fa_save(s);
        fa_send_ack(rx.seq);
        if (done == 1) {
            u8 was_ask = s->is_ask;
            s->await_ack = 0;
            s->await_reply = 0;
            s->is_ask = 0;
            s->err_flash = 0;
            fa_copy_ascii(s->status_txt, sizeof(s->status_txt), s->reasm_r.buf, s->reasm_r.tot);
            fa_vib(s, was_ask ? FA_VIB_AI : FA_VIB_REPLY);
            if (s->scr == FA_SCR_MSG) {
                s->tw_active = 0;
                lv_label_set_text(s->l_msg, s->status_txt);
            } else {
                fa_start_typewriter(s);
            }
        }
        fa_render(s);
        return;
    }

    if (fa_scan_mem_opts(base, size, excl_s, excl_e,
                         0, 0, s->seq_rx_p, s->has_rx_p, 'p',
                         (u8)(!s->reasm_p.active), &rx)) {
        int done = fa_reasm_feed(&s->reasm_p, &rx, now);
        if (done < 0) return;
        s->seq_rx_p = rx.seq;
        s->has_rx_p = 1;
        s->last_rx_t = now;
        fa_save(s);
        fa_send_ack(rx.seq);
        if (done == 1) {
            fa_copy_ascii(s->last_alert, sizeof(s->last_alert), s->reasm_p.buf, s->reasm_p.tot);
            fa_copy_ascii(s->status_txt, sizeof(s->status_txt), s->reasm_p.buf, s->reasm_p.tot);
            s->has_alert = 1;
            s->alert_flash = 1;
            s->err_flash = 0;
            s->alert_wake_t = now;
            u32 aid = 0u;
            const char *apv_sum = 0;
            int is_apv = fa_parse_approval(s->last_alert, &aid, &apv_sum);
            fa_vib(s, FA_VIB_ALERT);
            if (is_apv) {
                /* Never replace an un-decided approval under the user's finger. */
                if (!s->has_apv || s->apv_id == aid) {
                    fa_copy_ascii(s->apv_txt, sizeof(s->apv_txt), s->reasm_p.buf, s->reasm_p.tot);
                    s->apv_id = aid;
                    s->has_apv = 1;
                    lv_label_set_text(s->l_apv_txt, s->apv_txt);
                    if (s->scr != FA_SCR_KBD && s->scr != FA_SCR_SPLASH && s->scr != FA_SCR_APV) {
                        s->tw_active = 0;
                        s->scr = FA_SCR_APV;
                        s->apv_shown_t = now;
                    } else if (s->scr != FA_SCR_APV) {
                        fa_start_typewriter(s);
                    }
                }
            } else if (s->scr == FA_SCR_MSG) {
                s->tw_active = 0;
                lv_label_set_text(s->l_msg_hdr, "ALERT");
                lv_label_set_text(s->l_msg, s->last_alert);
            } else if (s->scr != FA_SCR_APV) {
                fa_start_typewriter(s);
            }
        }
        fa_render(s);
        return;
    }

    if (fa_scan_mem_kind(base, size, excl_s, excl_e,
                         0, 0, s->seq_rx_k, s->has_rx_k, 'k', &rx)) {
        s->seq_rx_k = rx.seq;
        s->has_rx_k = 1;
        s->last_rx_t = now;
        fa_mark_dirty(s);
        fa_send_ack(rx.seq);
        fa_render(s);
    }
}

static void fa_exit_splash(AgentState *s) {
    if (s->scr != FA_SCR_SPLASH) return;
    if (s->has_apv) {
        s->scr = FA_SCR_APV;
        s->apv_shown_t = lv_tick_get();
    } else {
        s->scr = FA_SCR_HOME;
    }
    fa_render(s);
}

static void fa_click(lv_event_t *e) {
    AgentState *s = (AgentState *)lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_target(e);
    if (lv_event_get_code(e) != EV_CLICKED) return;

    if (t == s->ov_splash) {
        fa_vib(s, FA_VIB_TAP);
        fa_exit_splash(s);
        return;
    }
    if (t == s->b_status) fa_send_cmd(s, 1, "STATUS", 0);
    else if (t == s->b_bat) fa_send_cmd(s, 2, "BAT", 0);
    else if (t == s->b_ping) { s->scr = FA_SCR_HOME; fa_send_cmd(s, 3, "PING", 0); }
    else if (t == s->b_op1) { s->scr = FA_SCR_HOME; fa_send_cmd(s, 5, FA_OP1_CMD, 0); }
    else if (t == s->b_op2) { s->scr = FA_SCR_HOME; fa_send_cmd(s, 6, FA_OP2_CMD, 0); }
    else if (t == s->b_op3) { s->scr = FA_SCR_HOME; fa_send_cmd(s, 7, FA_OP3_CMD, 0); }
    else if (t == s->b_alert) {
        s->alert_flash = 0;
        fa_vib(s, FA_VIB_TAP);
        if (s->has_apv) {
            s->tw_active = 0;
            s->scr = FA_SCR_APV;
            s->apv_shown_t = lv_tick_get();
            lv_label_set_text(s->l_apv_txt, s->apv_txt);
            fa_render(s);
        } else {
            fa_open_msg(s, "LAST ALERT", s->has_alert ? s->last_alert : "No alerts yet.");
        }
    } else if (t == s->b_apv_yes || t == s->b_apv_no) {
        if (s->await_ack || s->await_reply || !s->has_apv) {
            fa_vib(s, FA_VIB_ERR);
            return;
        }
        if ((u32)(lv_tick_get() - s->apv_shown_t) < 600u) {
            return;
        }
        char dcmd[20];
        u32 sent_id = s->apv_id;
        if (fa_build_decision_cmd(dcmd, sizeof dcmd, t == s->b_apv_yes, sent_id) <= 0) {
            fa_vib(s, FA_VIB_ERR);
            return;
        }
        if (fa_send_cmd(s, 9, dcmd, 0)) {
            u32 next_id = 0u;
            const char *next_sum = 0;
            s->has_apv = 0;
            s->apv_id = 0;
            if (fa_parse_approval(s->last_alert, &next_id, &next_sum) && next_id != sent_id) {
                u32 nlen = 0u;
                while (s->last_alert[nlen] && nlen + 1u < sizeof(s->apv_txt)) nlen++;
                fa_copy_ascii(s->apv_txt, sizeof(s->apv_txt), (const u8 *)s->last_alert, nlen);
                s->apv_id = next_id;
                s->has_apv = 1;
                s->alert_flash = 1;
                lv_label_set_text(s->l_apv_txt, s->apv_txt);
            }
            s->scr = FA_SCR_HOME;
            fa_render(s);
        }
    } else if (t == s->card) {
        s->alert_flash = 0;
        s->err_flash = 0;
        fa_vib(s, FA_VIB_TAP);
        fa_open_msg(s, "MESSAGE", s->status_txt);
    } else if (t == s->b_ops) {
        s->scr = FA_SCR_OPS;
        fa_vib(s, FA_VIB_TAP);
        fa_render(s);
    } else if (t == s->b_ask) {
        s->scr = FA_SCR_KBD;
        s->kb_len = 0;
        s->kb_buf[0] = 0;
        s->kb_shift = 0;
        s->kb_sym = 0;
        s->t9.active = 0;
        s->t9.used_shift = 0;
        fa_kb_rebuild(s);
        fa_vib(s, FA_VIB_TAP);
        fa_render(s);
    } else if (t == s->b_kb_mode) {
        fa_t9_commit(&s->t9, &s->kb_shift);
        s->kb_t9_mode = (u8)(!s->kb_t9_mode);
        s->kb_sym = 0;
        fa_vib(s, FA_VIB_TAP);
        fa_kb_rebuild(s);
    } else if (t == s->b_kb_send) {
        if (s->await_ack || s->await_reply) {
            fa_vib(s, FA_VIB_ERR);
            return;
        }
        fa_t9_commit(&s->t9, &s->kb_shift);
        if (s->kb_len == 0) {
            fa_vib(s, FA_VIB_ERR);
            return;
        }
        char qbuf[FA_CHUNK_MAX + 1];
        qbuf[0] = 'A'; qbuf[1] = 'S'; qbuf[2] = 'K'; qbuf[3] = ':';
        u32 n = s->kb_len;
        if (n > FA_KB_MAX) n = FA_KB_MAX;
        for (u32 i = 0; i < n; i++) qbuf[4u + i] = s->kb_buf[i];
        qbuf[4u + n] = 0;
        fa_kb_close(s);
        fa_send_cmd(s, 8, qbuf, 1);
    } else if (t == s->b_kb_back) {
        fa_kb_close(s);
        fa_vib(s, FA_VIB_TAP);
        fa_render(s);
    } else if (t == s->b_notis) {
        s->scr = FA_SCR_NOTIS;
        fa_load_notices(s);
        fa_vib(s, FA_VIB_TAP);
        fa_render(s);
    } else if (t == s->b_noti_back || t == s->b_ops_back || t == s->b_msg_back || t == s->b_apv_back) {
        s->scr = FA_SCR_HOME;
        fa_vib(s, FA_VIB_TAP);
        fa_render(s);
    }
}

static void fa_anim_step(AgentState *s, u32 now) {
    s->anim_tick++;

    if (s->scr == FA_SCR_SPLASH) {
        u32 el = now - s->splash_t;
        if (el >= FA_SPLASH_MS) {
            fa_exit_splash(s);
            return;
        }
        u32 prog = (el * 256u) / FA_SPLASH_MS;
        if (prog > 256u) prog = 256u;
        u32 img_opa = (prog < 128u) ? (60u + (prog * 195u) / 128u) : 255u;
        fa_set_img_opa(s->sp_img, img_opa);
        u32 e = fa_ease_pingpong((u32)(s->anim_tick * 2u));
        i32 ra = 88 + (i32)((e * 28u) >> 8);
        i32 rb = 114 + (i32)(((256u - e) * 32u) >> 8);
        lv_obj_set_size(s->sp_ring_a, ra, ra);
        set_radius(s->sp_ring_a, ra / 2);
        lv_obj_set_pos(s->sp_ring_a, (SCREEN_W - ra) / 2, 138 - ra / 2);
        fa_set_border_opa(s->sp_ring_a, 80u + ((e * 175u) >> 8));
        lv_obj_set_size(s->sp_ring_b, rb, rb);
        set_radius(s->sp_ring_b, rb / 2);
        lv_obj_set_pos(s->sp_ring_b, (SCREEN_W - rb) / 2, 138 - rb / 2);
        fa_set_border_opa(s->sp_ring_b, 40u + (((256u - e) * 140u) >> 8));
        i32 bw = (i32)((prog * 160u) >> 8);
        if (bw < 8) bw = 8;
        lv_obj_set_size(s->sp_pill, bw, 4);
        return;
    }

    if (s->flash_obj && (now - s->flash_t) >= FA_FLASH_MS) {
        if (s->scr == FA_SCR_KBD) fa_flash_clear(s);
        else s->flash_obj = 0;
    }

    if (s->scr == FA_SCR_KBD) {
        u8 prev_shift = s->kb_shift;
        if (fa_t9_tick(&s->t9, &s->kb_shift, now)) {
            if (s->kb_shift != prev_shift) fa_kb_rebuild(s);
            else fa_kb_update_text(s);
        }
    }

    if (s->tw_active && s->scr == FA_SCR_HOME) {
        u32 next = fa_tw_next(s->tw_len, s->tw_tot, FA_TW_STEP);
        s->tw_len = (u8)next;
        for (u32 i = 0; i < next; i++) s->tw_disp[i] = s->status_txt[i];
        s->tw_disp[next] = 0;
        lv_label_set_text(s->l_status, s->tw_disp);
        if (next >= s->tw_tot) s->tw_active = 0;
    }

    if (s->scr == FA_SCR_HOME) {
        if (s->accent_mode == FA_ACC_WAIT) {
            u32 e = fa_ease_pingpong(s->anim_tick);
            i32 px = (i32)((e * (u32)(FA_TRACK_W - FA_PILL_W)) >> 8);
            lv_obj_set_pos(s->pulse_pill, px, 0);
            fa_set_border_opa(s->eye_ring, 100u + ((e * 155u) >> 8));
            if ((s->anim_tick & 7u) == 0u) {
                u32 dots = (s->anim_tick >> 3) % 3u;
                if (s->await_ack) {
                    set_txt(s->l_info, s->t_info, dots == 0u ? "WAIT ACK." : (dots == 1u ? "WAIT ACK.." : "WAIT ACK..."));
                } else if (s->is_ask) {
                    set_txt(s->l_info, s->t_info, dots == 0u ? "WAIT AI." : (dots == 1u ? "WAIT AI.." : "WAIT AI..."));
                } else {
                    set_txt(s->l_info, s->t_info, dots == 0u ? "WAIT REPLY." : (dots == 1u ? "WAIT REPLY.." : "WAIT REPLY..."));
                }
            }
        } else if (s->accent_mode == FA_ACC_ALERT || s->accent_mode == FA_ACC_ERR) {
            u32 e = fa_ease_pingpong((u32)(s->anim_tick * 2u));
            fa_set_border_opa(s->eye_ring, 80u + ((e * 175u) >> 8));
            fa_set_border_opa(s->card, 80u + ((e * 175u) >> 8));
        }
    }
}

static void fa_tick(lv_timer_t *t) {
    AgentState *s = (AgentState *)timer_user_data(t);
    u32 now = lv_tick_get();

    u32 mid = fa_vib_tick(&s->vib, now);
    if (mid) motor_once(mid, 1);

    fa_anim_step(s, now);

    if (now - s->last_poll_t < FA_POLL_MS) return;
    s->last_poll_t = now;

    s->linked = (u8)(fa_phone_linked() ? 1 : 0);

    if (s->linked) fa_poll_bt_heap(s, now);

    if (s->alert_flash && now - s->alert_wake_t < FA_ALERT_WAKE_MS) {
        fa_keep_screen_on();
    }
    if (s->await_ack || s->await_reply) {
        u32 cap = s->is_ask ? FA_WAKE_CAP_ASK_MS : FA_WAKE_CAP_MS;
        if (now - s->wake_t < cap) fa_keep_screen_on();
    }
    if (s->await_ack) {
        if (now - s->tx_t >= FA_ACK_MS) {
            if (s->retries < FA_ACK_RETRIES && s->linked) {
                s->retries++;
                s->tx_t = now;
                fa_send_reply(FA_SEQ_ID_RESERVED, (const char *)s->tx_buf, s->tx_len);
            } else {
                s->await_ack = 0;
                s->await_reply = 0;
                s->is_ask = 0;
                s->err_flash = 1;
                fa_set_str(s, "No ACK.\nCheck bridge.");
                fa_vib(s, FA_VIB_ERR);
                fa_render(s);
            }
        }
    } else if (s->await_reply) {
        u32 rto = s->is_ask ? FA_REPLY_MS_ASK : FA_REPLY_MS;
        if (now - s->reply_t >= rto) {
            s->await_reply = 0;
            s->is_ask = 0;
            s->err_flash = 1;
            fa_set_str(s, "ACK ok.\nNo reply.");
            fa_vib(s, FA_VIB_ERR);
            fa_render(s);
        }
    }
    if (s->dirty && now - s->dirty_t > 3000u) fa_flush(s);
    set_bg_color(s->dot_link, s->linked ? C_FA_CYAN : C_WARN);
    set_txt(s->l_link, s->t_link, s->linked ? "LINK OK" : "NO LINK");
}

static void *agent_create(lv_obj_t *root) {
    AgentState *s = (AgentState *)app_malloc(sizeof(AgentState));
    if (!s) return 0;
    fill8(s, 0, sizeof(AgentState));
    s->root = root;
    s->accent_mode = FA_ACC_NONE;
    s->kb_t9_mode = 1;
    s->scr = FA_SCR_SPLASH;
    s->splash_t = lv_tick_get();
    s->last_poll_t = s->splash_t;

    AgentSaveFile f;
    if (blob_load(FA_SAVE_PATH, &f, sizeof f) && f.magic == FA_SAVE_MAGIC) {
        s->seq_tx = f.seq_tx;
        s->seq_rx_r = f.seq_rx_r;
        s->seq_rx_p = f.seq_rx_p;
        s->seq_rx_k = f.seq_rx_k;
        s->has_rx_r = (u8)(f.has_rx_r ? 1 : 0);
        s->has_rx_p = (u8)(f.has_rx_p ? 1 : 0);
        s->has_rx_k = (u8)(f.has_rx_k ? 1 : 0);
        s->last_cmd = f.last_cmd;
    }
    s->linked = (u8)(fa_phone_linked() ? 1 : 0);
    fa_set_str(s, s->linked ? "Ready.\nTap a command." : "No BT link.");

    s->eye_ring = mk_box(root, 4, 2, 44, 44, 22, C_BLACK);
    lv_obj_clear_flag(s->eye_ring, FL_CLICKABLE);
    set_border_width(s->eye_ring, 2);
    fa_set_border_color(s->eye_ring, C_FA_RING);
    fa_set_border_opa(s->eye_ring, 210);
    s->img_head = lv_img_create(root);
    lv_img_set_src(s->img_head, &fa_spr_head);
    lv_obj_set_pos(s->img_head, 6, 4);

    mk_text(root, 54, 7, 88, FT_NAME, C_FA_ICE, ALIGN_LEFT, FA_APP_NAME);
    s->dot_link = mk_box(root, 146, 20, 10, 10, 5, C_WARN);
    lv_obj_clear_flag(s->dot_link, FL_CLICKABLE);
    s->l_link = mk_text(root, 160, 12, 92, FT_SMALL, C_FA_DIM, ALIGN_LEFT, "");

    s->card = mk_box(root, 4, 50, 248, 124, 20, C_FA_CARD);
    set_border_width(s->card, 1);
    fa_set_border_color(s->card, C_FA_BLUE);
    fa_set_border_opa(s->card, 150);
    s->l_status = mk_text(s->card, 12, 10, 224, FT_SMALL, C_FA_ICE, ALIGN_LEFT, "");

    s->pulse_track = mk_box(s->card, 12, 82, FA_TRACK_W, 6, 3, C_FA_TRACK);
    s->pulse_pill  = mk_box(s->pulse_track, 0, 0, FA_PILL_W, 6, 3, C_FA_CYAN);
    lv_obj_clear_flag(s->pulse_track, FL_CLICKABLE);
    lv_obj_clear_flag(s->pulse_pill, FL_CLICKABLE);
    lv_obj_add_flag(s->pulse_track, FL_HIDDEN);

    s->l_info = mk_text(s->card, 12, 93, 224, FT_SMALL, C_FA_CYAN, ALIGN_LEFT, "");
    lv_obj_add_event_cb(s->card, fa_click, 0, s);

    s->b_status = mk_pill(root, 6,   184, 132, "STATUS", 0, fa_click, s);
    set_bg_color(s->b_status, C_FA_BLUE);
    s->b_bat    = mk_pill(root, 146, 184, 104, "BAT",    0, fa_click, s);
    set_bg_color(s->b_bat, C_FA_KEY);
    s->b_ask    = mk_pill(root, 6,   246, 118, "ASK",    0, fa_click, s);
    set_bg_color(s->b_ask, C_FA_BLUE);
    s->b_ops    = mk_pill(root, 132, 246, 118, "OPS",    0, fa_click, s);
    set_bg_color(s->b_ops, C_FA_KEY);
    s->b_notis  = mk_pill(root, 6,   308, 244, "NOTIS",  0, fa_click, s);
    set_bg_color(s->b_notis, C_FA_KEY);

    s->ov_notis = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK);
    mk_text(s->ov_notis, 0, 10, SCREEN_W, FT_NAME, C_FA_CYAN, ALIGN_CENTER, "NOTIS");
    for (int i = 0; i < FA_NOTIS_SHOW; i++) {
        lv_obj_t *row = mk_box(s->ov_notis, 6, 56 + i * 64, 244, 56, 16, C_FA_CARD);
        set_border_width(row, 1);
        fa_set_border_color(row, C_FA_BLUE);
        fa_set_border_opa(row, 110);
        s->l_noti[i] = mk_text(row, 12, 16, 220, FT_SMALL, C_FA_ICE, ALIGN_LEFT, "");
    }
    s->b_noti_back = mk_pill(s->ov_notis, 6, 336, 244, "BACK", 0, fa_click, s);
    set_bg_color(s->b_noti_back, C_FA_KEY);
    lv_obj_add_flag(s->ov_notis, FL_HIDDEN);

    s->ov_ops = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK);
    mk_text(s->ov_ops, 0, 10, SCREEN_W, FT_NAME, C_FA_CYAN, ALIGN_CENTER, "OPS");
    s->b_op1    = mk_pill(s->ov_ops, 6,   62,  118, FA_OP1_LABEL, 0, fa_click, s);
    set_bg_color(s->b_op1, C_FA_BLUE);
    s->b_op2    = mk_pill(s->ov_ops, 132, 62,  118, FA_OP2_LABEL, 0, fa_click, s);
    set_bg_color(s->b_op2, C_FA_BLUE);
    s->b_ping   = mk_pill(s->ov_ops, 6,   126, 118, "PING",       0, fa_click, s);
    set_bg_color(s->b_ping, C_FA_KEY);
    s->b_alert  = mk_pill(s->ov_ops, 132, 126, 118, "ALERT",      0, fa_click, s);
    set_bg_color(s->b_alert, C_FA_KEY);
    s->b_op3    = mk_pill(s->ov_ops, 6,   190, 244, FA_OP3_LABEL, 0, fa_click, s);
    set_bg_color(s->b_op3, C_FA_BLUE);
    s->b_ops_back = mk_pill(s->ov_ops, 6, 330, 244, "BACK",       0, fa_click, s);
    set_bg_color(s->b_ops_back, C_FA_KEY);
    lv_obj_add_flag(s->ov_ops, FL_HIDDEN);

    s->ov_msg = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK);
    s->l_msg_hdr = mk_text(s->ov_msg, 0, 10, SCREEN_W, FT_NAME, C_FA_CYAN, ALIGN_CENTER, "MESSAGE");
    lv_obj_t *mcard = mk_box(s->ov_msg, 6, 56, 244, 260, 18, C_FA_CARD);
    set_border_width(mcard, 1);
    fa_set_border_color(mcard, C_FA_BLUE);
    fa_set_border_opa(mcard, 150);
    s->l_msg = mk_text(mcard, 12, 12, 220, FT_SMALL, C_FA_ICE, ALIGN_LEFT, "");
    s->b_msg_back = mk_pill(s->ov_msg, 6, 332, 244, "BACK", 0, fa_click, s);
    set_bg_color(s->b_msg_back, C_FA_KEY);
    lv_obj_add_flag(s->ov_msg, FL_HIDDEN);

    s->ov_apv = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK);
    mk_text(s->ov_apv, 0, 10, SCREEN_W, FT_NAME, C_WARN, ALIGN_CENTER, "APPROVAL");
    lv_obj_t *acard = mk_box(s->ov_apv, 6, 56, 244, 180, 18, C_FA_CARD);
    lv_obj_clear_flag(acard, FL_CLICKABLE);
    set_border_width(acard, 1);
    fa_set_border_color(acard, C_WARN);
    fa_set_border_opa(acard, 160);
    s->l_apv_txt = mk_text(acard, 12, 12, 220, FT_SMALL, C_FA_ICE, ALIGN_LEFT, "");
    s->b_apv_yes = mk_pill(s->ov_apv, 6, 248, 118, "YES", 0, fa_click, s);
    set_bg_color(s->b_apv_yes, C_WARN);
    s->b_apv_no  = mk_pill(s->ov_apv, 132, 248, 118, "NO", 0, fa_click, s);
    set_bg_color(s->b_apv_no, C_FA_KEY);
    s->b_apv_back = mk_pill(s->ov_apv, 6, 322, 244, "LATER", 0, fa_click, s);
    set_bg_color(s->b_apv_back, C_FA_KEY);
    lv_obj_add_flag(s->ov_apv, FL_HIDDEN);

    s->ov_kbd = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK);
    s->b_kb_back = mk_box(s->ov_kbd, 4, 4, 60, 40, 10, C_FA_KEY);
    mk_text(s->b_kb_back, 0, 8, 60, FT_SMALL, C_FA_ICE, ALIGN_CENTER, "BACK");
    lv_obj_add_event_cb(s->b_kb_back, fa_click, 0, s);

    s->b_kb_mode = mk_box(s->ov_kbd, 68, 4, 46, 40, 10, C_FA_BLUE);
    s->l_kb_mode = mk_text(s->b_kb_mode, 0, 8, 46, FT_SMALL, C_FA_ICE, ALIGN_CENTER, "T9");
    lv_obj_add_event_cb(s->b_kb_mode, fa_click, 0, s);

    s->l_kb_cnt = mk_text(s->ov_kbd, 116, 12, 58, FT_SMALL, C_FA_DIM, ALIGN_CENTER, "0/44");

    s->b_kb_send = mk_box(s->ov_kbd, 176, 4, 76, 40, 10, C_FA_BLUE);
    mk_text(s->b_kb_send, 0, 8, 76, FT_SMALL, C_FA_ICE, ALIGN_CENTER, "SEND");
    lv_obj_add_event_cb(s->b_kb_send, fa_click, 0, s);

    lv_obj_t *kfield = mk_box(s->ov_kbd, 4, 48, 248, 96, 14, C_FA_CARD);
    set_border_width(kfield, 1);
    fa_set_border_color(kfield, C_FA_BLUE);
    fa_set_border_opa(kfield, 130);
    s->l_kb_txt = mk_text(kfield, 10, 8, 228, FT_SMALL, C_FA_ICE, ALIGN_LEFT, "_");

    s->kb_pad = mk_box(s->ov_kbd, 0, 152, SCREEN_W, 228, 0, C_BLACK);
    set_bg_opa(s->kb_pad, 0);
    lv_obj_add_flag(s->ov_kbd, FL_HIDDEN);

    s->ov_splash = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK);
    s->sp_ring_b = mk_box(s->ov_splash, 56, 66, 144, 144, 72, C_BLACK);
    lv_obj_clear_flag(s->sp_ring_b, FL_CLICKABLE);
    set_border_width(s->sp_ring_b, 2);
    fa_set_border_color(s->sp_ring_b, C_FA_BLUE);
    fa_set_border_opa(s->sp_ring_b, 120);

    s->sp_ring_a = mk_box(s->ov_splash, 78, 88, 100, 100, 50, C_BLACK);
    lv_obj_clear_flag(s->sp_ring_a, FL_CLICKABLE);
    set_border_width(s->sp_ring_a, 2);
    fa_set_border_color(s->sp_ring_a, C_FA_CYAN);
    fa_set_border_opa(s->sp_ring_a, 180);

    s->sp_img = lv_img_create(s->ov_splash);
    lv_img_set_src(s->sp_img, &fa_spr_hero);
    lv_obj_set_pos(s->sp_img, (SCREEN_W - 72) / 2, 138 - 36);
    fa_set_img_opa(s->sp_img, 90);

    mk_text(s->ov_splash, 0, 232, SCREEN_W, FT_NAME, C_FA_ICE, ALIGN_CENTER, FA_SPLASH_TITLE);
    mk_text(s->ov_splash, 0, 272, SCREEN_W, FT_SMALL, C_FA_CYAN, ALIGN_CENTER, FA_SPLASH_SUB);

    s->sp_bar  = mk_box(s->ov_splash, 48, 316, 160, 4, 2, C_FA_TRACK);
    lv_obj_clear_flag(s->sp_bar, FL_CLICKABLE);
    s->sp_pill = mk_box(s->sp_bar, 0, 0, 8, 4, 2, C_FA_CYAN);
    lv_obj_clear_flag(s->sp_pill, FL_CLICKABLE);
    lv_obj_add_event_cb(s->ov_splash, fa_click, 0, s);

    s->timer = lv_timer_create(fa_tick, FA_TICK_MS, s);
    fa_render(s);
    return s;
}

static int agent_back(void *st) {
    AgentState *s = (AgentState *)st;
    if (s->scr == FA_SCR_HOME) return 0;
    if (s->scr == FA_SCR_SPLASH) {
        fa_vib(s, FA_VIB_TAP);
        fa_exit_splash(s);
        return 1;
    }
    else if (s->scr == FA_SCR_KBD) fa_kb_close(s);
    else s->scr = FA_SCR_HOME;
    fa_vib(s, FA_VIB_TAP);
    fa_render(s);
    return 1;
}

static void agent_destroy(void *st) {
    AgentState *s = (AgentState *)st;
    if (s->timer) { lv_timer_del(s->timer); s->timer = 0; }
    s->flash_obj = 0;
    fa_flush(s);
    app_free(s);
}

APP_EXPORT(agent, "Agent", 0, agent_create, agent_back, agent_destroy)
