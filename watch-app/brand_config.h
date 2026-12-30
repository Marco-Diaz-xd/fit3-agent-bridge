/* SPDX-License-Identifier: Apache-2.0 */
/* brand_config.h: Customizable branding, colors, and OPS buttons for the Fit3 watch app.
 *
 * NOTE: If you change FA_OP1_CMD / FA_OP2_CMD / FA_OP3_CMD, make sure the exact same
 * uppercase command strings are present in:
 *   1) android-bridge/src/io/fit3agent/bridge/AgentProto.java  (ALLOWLIST)
 *   2) config/config.json                                       (ops)
 */
#ifndef AGENT_BRAND_CONFIG_H
#define AGENT_BRAND_CONFIG_H

#if defined(__has_include)
#if __has_include("brand_local.h")
#include "brand_local.h"
#endif
#endif

#ifndef FA_APP_NAME
#define FA_APP_NAME     "AGENT"
#endif
#ifndef FA_SPLASH_TITLE
#define FA_SPLASH_TITLE "FIT3 AGENT"
#endif
#ifndef FA_SPLASH_SUB
#define FA_SPLASH_SUB   "SYNCING LINK..."
#endif
#ifndef FA_READY_TEXT
#define FA_READY_TEXT   "READY V1.0"
#endif
#ifndef FA_NO_LINK_HINT
#define FA_NO_LINK_HINT "No BT link.\nOpen Bridge."
#endif

/* Configurable OPS overlay buttons (3 custom presets + PING + local ALERT viewer). */
#ifndef FA_OP1_LABEL
#define FA_OP1_LABEL    "HOST"
#endif
#ifndef FA_OP1_CMD
#define FA_OP1_CMD      "HOST"
#endif
#ifndef FA_OP2_LABEL
#define FA_OP2_LABEL    "CRON"
#endif
#ifndef FA_OP2_CMD
#define FA_OP2_CMD      "CRON"
#endif
#ifndef FA_OP3_LABEL
#define FA_OP3_LABEL    "CUSTOM"
#endif
#ifndef FA_OP3_CMD
#define FA_OP3_CMD      "CUSTOM"
#endif

/* RGB565 theme palette (AMOLED black background + teal/cyan/slate). */
#ifndef C_FA_CARD
#define C_FA_CARD       0x08c6u  /* deep slate card */
#endif
#ifndef C_FA_KEY
#define C_FA_KEY        0x1107u  /* dark key surface */
#endif
#ifndef C_FA_BLUE
#define C_FA_BLUE       0x2a5cu  /* primary action blue */
#endif
#ifndef C_FA_CYAN
#define C_FA_CYAN       0x66bfu  /* active accent cyan */
#endif
#ifndef C_FA_ICE
#define C_FA_ICE        0xef9fu  /* crisp light text */
#endif
#ifndef C_FA_RING
#define C_FA_RING       0x231eu  /* emblem ring border */
#endif
#ifndef C_FA_TRACK
#define C_FA_TRACK      0x10e6u  /* progress track */
#endif
#ifndef C_FA_DIM
#define C_FA_DIM        0x84d8u  /* muted secondary text */
#endif

#endif
