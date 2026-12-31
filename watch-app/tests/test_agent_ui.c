#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../agent_ui_logic.h"

int main(void) {
    FaT9 t9;
    memset(&t9, 0, sizeof t9);
    char buf[48] = {0};
    u8 len = 0, shift = 0;

    assert(fa_t9_press(&t9, buf, &len, 44, 2, &shift, 100) == 1 && strcmp(buf, "a") == 0);
    assert(fa_t9_press(&t9, buf, &len, 44, 2, &shift, 300) == 1 && strcmp(buf, "b") == 0);
    assert(fa_t9_press(&t9, buf, &len, 44, 2, &shift, 500) == 1 && strcmp(buf, "c") == 0);
    assert(fa_t9_press(&t9, buf, &len, 44, 2, &shift, 700) == 1 && strcmp(buf, "2") == 0);
    assert(fa_t9_tick(&t9, &shift, 1599) == 0 && t9.active == 1);
    assert(fa_t9_tick(&t9, &shift, 1600) == 1 && t9.active == 0);
    assert(fa_t9_press(&t9, buf, &len, 44, 2, &shift, 1650) == 1 && strcmp(buf, "2a") == 0);

    memset(&t9, 0, sizeof t9);
    buf[0] = 0; len = 0; shift = 1;
    assert(fa_t9_press(&t9, buf, &len, 44, 4, &shift, 100) == 1 && strcmp(buf, "G") == 0 && shift == 1);
    assert(fa_t9_press(&t9, buf, &len, 44, 6, &shift, 300) == 1 && strcmp(buf, "Gm") == 0 && shift == 0);
    assert(fa_t9_backspace(&t9, buf, &len) == 1 && strcmp(buf, "G") == 0);

    memset(&t9, 0, sizeof t9);
    buf[0] = 0; len = 0; shift = 0;
    for (int i = 0; i < 44; i++) assert(fa_t9_press(&t9, buf, &len, 44, 2, &shift, (u32)(i * 1000u)) == 1);
    assert(len == 44 && fa_t9_press(&t9, buf, &len, 44, 2, &shift, 43100u) == 1 && buf[43] == 'b');
    assert(fa_t9_press(&t9, buf, &len, 44, 3, &shift, 43200u) == 0 && len == 44);

    assert(fa_ease_pingpong(0) == 0u && fa_ease_pingpong(15) == 256u && fa_ease_pingpong(30) == 0u);
    assert(fa_ease_pingpong(5) == fa_ease_pingpong(25));
    assert(fa_tw_next(9, 10, 3) == 10u);

    FaVib v;
    memset(&v, 0, sizeof v);
    assert(fa_vib_start(&v, FA_VIB_TAP, 100) == 1u);
    assert(fa_vib_start(&v, FA_VIB_SEND, 160) == 1u);
    assert(fa_vib_start(&v, FA_VIB_ACK, 200) == 0u);
    assert(fa_vib_tick(&v, 315) == 1u);
    assert(fa_vib_start(&v, FA_VIB_ALERT, 2000) == 4u);
    assert(fa_vib_start(&v, FA_VIB_ERR, 2100) == 0u);
    assert(fa_vib_start(&v, FA_VIB_ALERT, 2100) == 0u);
    assert(fa_vib_tick(&v, 2380) == 4u);

    u32 aid = 0u;
    const char *sum = 0;
    assert(fa_parse_approval("APV#12:Deploy prod?", &aid, &sum) == 1);
    assert(aid == 12u && strcmp(sum, "Deploy prod?") == 0);
    assert(fa_parse_approval("APV#9999:OK", &aid, &sum) == 1 && aid == 9999u);
    assert(fa_parse_approval("APV#0:Bad", &aid, &sum) == 0);
    assert(fa_parse_approval("APV#10000:Bad", &aid, &sum) == 0);
    assert(fa_parse_approval("APV#12 Bad", &aid, &sum) == 0);
    assert(fa_parse_approval("ALT HOT 85C", &aid, &sum) == 0);

    char dcmd[20];
    assert(fa_build_decision_cmd(dcmd, sizeof dcmd, 1, 42u) == 10 && strcmp(dcmd, "APPROVE:42") == 0);
    assert(fa_build_decision_cmd(dcmd, sizeof dcmd, 0, 9999u) == 9 && strcmp(dcmd, "DENY:9999") == 0);
    assert(fa_build_decision_cmd(dcmd, sizeof dcmd, 1, 0u) == 0);
    assert(fa_build_decision_cmd(dcmd, sizeof dcmd, 1, 10000u) == 0);

    printf("ALL AGENT UI LOGIC HOST TESTS PASSED\n");
    return 0;
}
