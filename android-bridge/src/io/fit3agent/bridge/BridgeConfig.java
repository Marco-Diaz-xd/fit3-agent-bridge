package io.fit3agent.bridge;

import android.content.Context;
import android.content.SharedPreferences;

public final class BridgeConfig {
    private static final String PREF = "agent_bridge";
    public static final String DEFAULT_MAC = "";
    public static final String DEFAULT_URL = "";

    private BridgeConfig() {}

    private static SharedPreferences sp(Context ctx) {
        return ctx.getSharedPreferences(PREF, Context.MODE_PRIVATE);
    }

    public static String getMac(Context ctx) {
        return sp(ctx).getString("mac", DEFAULT_MAC).trim().toUpperCase();
    }

    public static String getUrl(Context ctx) {
        String u = sp(ctx).getString("url", DEFAULT_URL).trim();
        while (u.endsWith("/")) u = u.substring(0, u.length() - 1);
        return u;
    }

    public static String getToken(Context ctx) {
        return sp(ctx).getString("token", "").trim();
    }

    public static void save(Context ctx, String mac, String url, String token) {
        sp(ctx).edit()
                .putString("mac", mac.trim().toUpperCase())
                .putString("url", url.trim())
                .putString("token", token.trim())
                .apply();
    }

    private static String txSeqKey(char kind) {
        if (kind == 'p') return "next_seq_p";
        if (kind == 'k') return "next_seq_k";
        return "next_seq";
    }

    public static synchronized int nextTxSeqRange(Context ctx, char kind, int count) {
        SharedPreferences p = sp(ctx);
        String key = txSeqKey(kind);
        int cur = p.getInt(key, 1) & 0xFFFF;
        int next = (cur + Math.max(1, count)) & 0xFFFF;
        p.edit().putInt(key, next).commit();
        return cur;
    }

    public static synchronized int nextTxSeq(Context ctx) {
        return nextTxSeqRange(ctx, 'r', 1);
    }

    public static synchronized boolean hasWatchSeq(Context ctx) {
        return sp(ctx).getBoolean("has_rx_seq", false);
    }

    public static synchronized int getLastWatchSeq(Context ctx) {
        return sp(ctx).getInt("last_rx_seq", 0) & 0xFFFF;
    }

    public static synchronized void setLastWatchSeq(Context ctx, int seq) {
        sp(ctx).edit()
                .putBoolean("has_rx_seq", true)
                .putInt("last_rx_seq", seq & 0xFFFF)
                .commit();
    }

    public static synchronized void resetWatchSeq(Context ctx) {
        sp(ctx).edit()
                .putBoolean("has_rx_seq", false)
                .putInt("last_rx_seq", 0)
                .commit();
    }

    public static synchronized int getLastAlertId(Context ctx) {
        return sp(ctx).getInt("last_alert_id", 0);
    }

    public static synchronized void setLastAlertId(Context ctx, int id) {
        sp(ctx).edit().putInt("last_alert_id", id).commit();
    }
}
