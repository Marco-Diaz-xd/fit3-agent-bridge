package io.fit3agent.bridge;

import android.util.Log;
import java.text.SimpleDateFormat;
import java.util.ArrayDeque;
import java.util.Date;
import java.util.Deque;
import java.util.Locale;

public final class BridgeState {
    public interface Listener {
        void onStateChanged();
    }

    private static final int MAX_LOGS = 24;
    private static final Deque<String> LOGS = new ArrayDeque<>();
    private static final SimpleDateFormat FMT = new SimpleDateFormat("HH:mm:ss", Locale.US);

    private static volatile String bleStatus = "STOPPED";
    private static volatile String lastRx = "-";
    private static volatile String lastTx = "-";
    private static volatile boolean running = false;
    private static volatile Listener listener;

    private BridgeState() {}

    public static void setListener(Listener l) {
        listener = l;
    }

    private static void notifyListener() {
        Listener l = listener;
        if (l != null) l.onStateChanged();
    }

    public static String getBleStatus() { return bleStatus; }
    public static String getLastRx() { return lastRx; }
    public static String getLastTx() { return lastTx; }
    public static boolean isRunning() { return running; }

    public static void setRunning(boolean r) {
        running = r;
        notifyListener();
    }

    public static void setBleStatus(String s) {
        bleStatus = s;
        notifyListener();
    }

    public static void setLastRx(String s) {
        lastRx = s;
        notifyListener();
    }

    public static void setLastTx(String s) {
        lastTx = s;
        notifyListener();
    }

    public static synchronized void log(String msg) {
        Log.i("AgentBridge", msg);
        String line = FMT.format(new Date()) + " " + msg;
        LOGS.addLast(line);
        while (LOGS.size() > MAX_LOGS) LOGS.removeFirst();
        notifyListener();
    }

    public static synchronized String getLogText() {
        StringBuilder sb = new StringBuilder();
        for (String line : LOGS) {
            if (sb.length() > 0) sb.append('\n');
            sb.append(line);
        }
        return sb.toString();
    }
}
