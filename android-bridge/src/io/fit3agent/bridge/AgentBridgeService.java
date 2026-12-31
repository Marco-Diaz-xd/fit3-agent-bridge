package io.fit3agent.bridge;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.content.Intent;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.SystemClock;
import java.io.BufferedReader;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.Date;
import java.util.Deque;
import java.util.HashSet;
import java.util.Iterator;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;
import java.util.Locale;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Parallel BLE GATT relay for Samsung Galaxy Fit3 (SM-R390, R390XXU0AZA3).
 *
 * Rules enforced:
 *  - Never call requestMtu (leaves Fit3-App / Galaxy Wearable MTU 517 untouched).
 *  - Never answer SAP control frame 0x14.
 *  - Never write services 11 (settings) or 30 (OTA).
 *  - Subscribe read-only to notify char, write single SAP frames strictly to svc=25.
 *  - Serialize GATT writes with >= 160 ms gap and requeue on rc=201 (GATT write busy).
 */
public final class AgentBridgeService extends Service {
    public static final String ACTION_START = "io.fit3agent.bridge.START";
    public static final String ACTION_STOP = "io.fit3agent.bridge.STOP";
    public static final String ACTION_SEND_PING = "io.fit3agent.bridge.SEND_PING";
    public static final String ACTION_RESET_SEQ = "io.fit3agent.bridge.RESET_SEQ";
    public static final String ACTION_TEST_ALERT = "io.fit3agent.bridge.TEST_ALERT";

    private static final String CH_ID = "agent_bridge";
    private static final String CH_ALERT_ID = "agent_alerts";
    private static final int NOTIF_ID = 731;
    private static final int ALERT_NOTIF_BASE = 800;
    private static final int APPROVAL_NOTIF_BASE = 1824;
    private static final long MIN_WRITE_GAP_MS = 160L;
    private static final long WRITE_STUCK_MS = 2000L;
    private static final long ALERT_POLL_MS = 60000L;
    private static final long ALERT_FAST_POLL_MS = 3000L;
    private static final long ALERT_FAST_WINDOW_MS = 180000L;
    private static final int SETTLED_JOB_IDS_CAP = 64;
    private static final long ALERT_FIRST_DELAY_MS = 5000L;
    private static final int WRITE_QUEUE_MAX = 24;
    private static final int MAX_HTTP_BODY_CHARS = 16384;
    private static final int MAX_WRITE_BUSY_RETRIES = 6;
    private static final long WRITE_BUSY_RETRY_MS = 250L;

    private static final UUID UUID_SVC = UUID.fromString(AgentProto.GATT_SVC_STR);
    private static final UUID UUID_NOTIFY = UUID.fromString(AgentProto.GATT_NOTIFY_STR);
    private static final UUID UUID_WRITE = UUID.fromString(AgentProto.GATT_WRITE_STR);
    private static final UUID UUID_CCCD = UUID.fromString(AgentProto.GATT_CCCD_STR);

    private final Handler main = new Handler(Looper.getMainLooper());
    private final AgentProto.SapResyncDecoder decoder = new AgentProto.SapResyncDecoder();
    private final Deque<byte[]> writeQueue = new ArrayDeque<>();
    private final ExecutorService cmdExec = Executors.newSingleThreadExecutor();
    private final ExecutorService alertExec = Executors.newSingleThreadExecutor();

    private BluetoothGatt gatt;
    private BluetoothGattCharacteristic writeChar;
    private volatile boolean ready = false;
    private boolean writeInFlight = false;
    private long lastWriteAt = 0L;
    private int writeBusyRetries = 0;

    private boolean hasWatchSeq = false;
    private int lastWatchSeq = 0;
    private boolean alertPollInFlight = false;
    private final Set<Integer> pendingJobIds = new HashSet<>(); // Main thread only.
    private final LinkedHashSet<Integer> settledJobIds = new LinkedHashSet<>(); // Main thread only.
    private long fastPollUntilMs = 0L; // Main thread only.

    private final Runnable drainRunnable = this::drainWriteQueue;
    private final Runnable alertPollRunnable = () -> {
        scheduleAlertPoll(nextAlertPollDelayMs());
        triggerAlertPoll();
    };
    private final Runnable stuckRunnable = () -> {
        if (writeInFlight) {
            writeInFlight = false;
            BridgeState.log("BLE write timeout reset");
            drainWriteQueue();
        }
    };

    @Override
    public void onCreate() {
        super.onCreate();
        createChannel();
        hasWatchSeq = BridgeConfig.hasWatchSeq(this);
        lastWatchSeq = BridgeConfig.getLastWatchSeq(this);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = (intent == null) ? ACTION_START : intent.getAction();
        if (ACTION_STOP.equals(action)) {
            BridgeState.log("Stopping bridge");
            disconnectGatt();
            BridgeState.setRunning(false);
            BridgeState.setBleStatus("STOPPED");
            stopForeground(true);
            stopSelf();
            return START_NOT_STICKY;
        }
        if (ACTION_RESET_SEQ.equals(action)) {
            hasWatchSeq = false;
            lastWatchSeq = 0;
            BridgeConfig.resetWatchSeq(this);
            BridgeState.log("Anti-replay seq cleared");
            return START_STICKY;
        }
        if (ACTION_SEND_PING.equals(action)) {
            String ts = new SimpleDateFormat("HH:mm:ss", Locale.US).format(new Date());
            enqueueFaMulti('r', "BRIDGE PING " + ts);
            return START_STICKY;
        }
        if (ACTION_TEST_ALERT.equals(action)) {
            triggerTestAlert();
            return START_STICKY;
        }
        startForeground(NOTIF_ID, buildNotif("Connecting..."));
        BridgeState.setRunning(true);
        connectFit3();
        return START_STICKY;
    }

    @Override
    public void onDestroy() {
        main.removeCallbacksAndMessages(null);
        disconnectGatt();
        cmdExec.shutdownNow();
        alertExec.shutdownNow();
        BridgeState.setRunning(false);
        BridgeState.setBleStatus("STOPPED");
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    private void createChannel() {
        NotificationManager nm = getSystemService(NotificationManager.class);
        if (nm == null) return;
        NotificationChannel ch = new NotificationChannel(
                CH_ID, "Agent Bridge", NotificationManager.IMPORTANCE_LOW);
        ch.setDescription("Galaxy Fit3 BLE bridge foreground service");
        nm.createNotificationChannel(ch);

        NotificationChannel al = new NotificationChannel(
                CH_ALERT_ID, "Agent Alerts", NotificationManager.IMPORTANCE_HIGH);
        al.setDescription("Alerts forwarded to Fit3 even when asleep or closed");
        al.enableVibration(true);
        al.setVibrationPattern(new long[]{0, 250, 150, 250});
        nm.createNotificationChannel(al);
    }

    private Notification buildNotif(String text) {
        Intent i = new Intent(this, MainActivity.class);
        PendingIntent pi = PendingIntent.getActivity(
                this, 0, i, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        return new Notification.Builder(this, CH_ID)
                .setContentTitle("Agent Bridge")
                .setContentText(text)
                .setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
                .setContentIntent(pi)
                .setOngoing(true)
                .build();
    }

    private void postAlertNotification(int notifId, String title, String text) {
        try {
            NotificationManager nm = getSystemService(NotificationManager.class);
            if (nm == null) return;
            Intent i = new Intent(this, MainActivity.class);
            PendingIntent pi = PendingIntent.getActivity(
                    this, notifId, i, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
            Notification n = new Notification.Builder(this, CH_ALERT_ID)
                    .setContentTitle(title)
                    .setContentText(text)
                    .setStyle(new Notification.BigTextStyle().bigText(text))
                    .setSmallIcon(android.R.drawable.stat_sys_warning)
                    .setCategory(Notification.CATEGORY_EVENT)
                    .setContentIntent(pi)
                    .setOngoing(false)
                    .setAutoCancel(true)
                    .setWhen(System.currentTimeMillis())
                    .setShowWhen(true)
                    .build();
            nm.notify(notifId, n);
            BridgeState.log("NOTIF id=" + notifId + " posted (" + title + ")");
        } catch (SecurityException se) {
            BridgeState.log("NOTIF denied: " + se.getMessage());
        } catch (Throwable t) {
            BridgeState.log("NOTIF err: " + t.getClass().getSimpleName());
        }
    }

    private void updateNotif(String text) {
        NotificationManager nm = getSystemService(NotificationManager.class);
        if (nm != null) nm.notify(NOTIF_ID, buildNotif(text));
    }

    private void disconnectGatt() {
        main.removeCallbacks(drainRunnable);
        main.removeCallbacks(stuckRunnable);
        main.removeCallbacks(alertPollRunnable);
        ready = false;
        writeChar = null;
        writeInFlight = false;
        writeBusyRetries = 0;
        pendingJobIds.clear();
        settledJobIds.clear();
        fastPollUntilMs = 0L;
        writeQueue.clear();
        if (gatt != null) {
            try { gatt.disconnect(); } catch (Throwable ignored) {}
            try { gatt.close(); } catch (Throwable ignored) {}
            gatt = null;
        }
    }

    private void connectFit3() {
        disconnectGatt();
        String mac = BridgeConfig.getMac(this);
        if (mac.isEmpty()) {
            BridgeState.setBleStatus("NO MAC");
            BridgeState.log("Configure Fit3 MAC in app UI");
            return;
        }
        BluetoothManager bm = getSystemService(BluetoothManager.class);
        BluetoothAdapter ad = (bm == null) ? null : bm.getAdapter();
        if (ad == null || !ad.isEnabled()) {
            BridgeState.setBleStatus("BT OFF");
            BridgeState.log("Bluetooth adapter disabled");
            updateNotif("Bluetooth disabled");
            return;
        }
        BluetoothDevice dev;
        try {
            dev = ad.getRemoteDevice(mac);
        } catch (IllegalArgumentException e) {
            BridgeState.setBleStatus("BAD MAC");
            BridgeState.log("Invalid MAC: " + mac);
            return;
        }
        BridgeState.setBleStatus("CONNECTING");
        BridgeState.log("Connecting LE to " + mac);
        updateNotif("Connecting " + mac);
        try {
            gatt = dev.connectGatt(this, true, gattCb, BluetoothDevice.TRANSPORT_LE);
        } catch (SecurityException se) {
            BridgeState.setBleStatus("NO PERM");
            BridgeState.log("Missing BT permission: " + se.getMessage());
            updateNotif("Grant Bluetooth permission");
        }
    }

    private final GattCb gattCb = new GattCb(this);

    private static final class GattCb extends BluetoothGattCallback {
        private final AgentBridgeService svcRef;

        GattCb(AgentBridgeService svcRef) {
            this.svcRef = svcRef;
        }

        @Override
        public void onConnectionStateChange(BluetoothGatt g, int status, int newState) {
            svcRef.main.post(() -> {
                if (svcRef.gatt != g) return;
                if (newState == BluetoothProfile.STATE_CONNECTED) {
                    svcRef.decoder.reset();
                    BridgeState.setBleStatus("DISCOVERING");
                    BridgeState.log("BLE connected (status=" + status + ")");
                    svcRef.updateNotif("Discovering GATT...");
                    try {
                        g.discoverServices();
                    } catch (SecurityException se) {
                        BridgeState.log("discoverServices denied: " + se.getMessage());
                    }
                } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                    svcRef.main.removeCallbacks(svcRef.drainRunnable);
                    svcRef.main.removeCallbacks(svcRef.stuckRunnable);
                    svcRef.main.removeCallbacks(svcRef.alertPollRunnable);
                    svcRef.ready = false;
                    svcRef.writeChar = null;
                    svcRef.writeInFlight = false;
                    svcRef.writeBusyRetries = 0;
                    svcRef.pendingJobIds.clear();
                    svcRef.settledJobIds.clear();
                    svcRef.fastPollUntilMs = 0L;
                    svcRef.writeQueue.clear();
                    BridgeState.setBleStatus("WAITING");
                    BridgeState.log("BLE disconnected (status=" + status + "), auto-reconnect on");
                    svcRef.updateNotif("Waiting for Fit3...");
                }
            });
        }

        @Override
        public void onServicesDiscovered(BluetoothGatt g, int status) {
            svcRef.main.post(() -> {
                if (svcRef.gatt != g) return;
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    BridgeState.log("GATT discovery failed: " + status);
                    return;
                }
                BluetoothGattService svc = g.getService(UUID_SVC);
                if (svc == null) {
                    BridgeState.setBleStatus("NO 0x1A1A");
                    BridgeState.log("Service 0x1A1A missing");
                    return;
                }
                BluetoothGattCharacteristic notifyChar = svc.getCharacteristic(UUID_NOTIFY);
                svcRef.writeChar = svc.getCharacteristic(UUID_WRITE);
                if (notifyChar == null || svcRef.writeChar == null) {
                    BridgeState.setBleStatus("BAD CHARS");
                    BridgeState.log("Notify/Write characteristics missing");
                    return;
                }
                try {
                    boolean ok = g.setCharacteristicNotification(notifyChar, true);
                    BluetoothGattDescriptor cccd = notifyChar.getDescriptor(UUID_CCCD);
                    if (cccd != null) {
                        byte[] val = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE;
                        if (Build.VERSION.SDK_INT >= 33) {
                            g.writeDescriptor(cccd, val);
                        } else {
                            cccd.setValue(val);
                            g.writeDescriptor(cccd);
                        }
                        BridgeState.log("Subscribing notify CCCD (local=" + ok + ")");
                    } else {
                        svcRef.ready = ok;
                        BridgeState.setBleStatus(svcRef.ready ? "READY" : "CCCD MISS");
                        svcRef.updateNotif(svcRef.ready ? "Connected to Fit3" : "CCCD missing");
                    }
                } catch (SecurityException se) {
                    BridgeState.log("CCCD subscribe denied: " + se.getMessage());
                }
            });
        }

        @Override
        public void onDescriptorWrite(BluetoothGatt g, BluetoothGattDescriptor d, int status) {
            svcRef.main.post(() -> {
                if (svcRef.gatt != g) return;
                if (status == BluetoothGatt.GATT_SUCCESS) {
                    svcRef.ready = true;
                    BridgeState.setBleStatus("CONNECTED");
                    BridgeState.log("READY: parallel notify active (no MTU touch)");
                    svcRef.updateNotif("Connected to Fit3");
                    svcRef.drainWriteQueue();
                    svcRef.scheduleAlertPoll(ALERT_FIRST_DELAY_MS);
                } else {
                    BridgeState.setBleStatus("CCCD ERR");
                    BridgeState.log("CCCD write failed: " + status);
                }
            });
        }

        @Override
        public void onCharacteristicChanged(
                BluetoothGatt g, BluetoothGattCharacteristic c, byte[] value) {
            if (c == null || value == null) return;
            final UUID uuid = c.getUuid();
            final byte[] copy = Arrays.copyOf(value, value.length);
            svcRef.main.post(() -> {
                if (svcRef.gatt == g) svcRef.handleNotifyBytes(uuid, copy);
            });
        }

        @SuppressWarnings("deprecation")
        @Override
        public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c) {
            if (c == null) return;
            byte[] val = c.getValue();
            if (val == null) return;
            final UUID uuid = c.getUuid();
            final byte[] copy = Arrays.copyOf(val, val.length);
            svcRef.main.post(() -> {
                if (svcRef.gatt == g) svcRef.handleNotifyBytes(uuid, copy);
            });
        }

        @Override
        public void onCharacteristicWrite(
                BluetoothGatt g, BluetoothGattCharacteristic c, int status) {
            svcRef.main.post(() -> {
                if (svcRef.gatt != g) return;
                svcRef.main.removeCallbacks(svcRef.stuckRunnable);
                svcRef.writeInFlight = false;
                svcRef.lastWriteAt = System.currentTimeMillis();
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    BridgeState.log("BLE write status=" + status);
                }
                svcRef.main.postDelayed(svcRef.drainRunnable, MIN_WRITE_GAP_MS);
            });
        }
    }

    private void handleNotifyBytes(UUID uuid, byte[] value) {
        if (uuid == null || value == null || !UUID_NOTIFY.equals(uuid)) return;
        List<AgentProto.SapMsg> msgs = decoder.feed(value);
        for (AgentProto.SapMsg m : msgs) {
            if (m.seqId != AgentProto.FA_SEQ_ID_RESERVED) continue;
            AgentProto.FaFrame f = AgentProto.decodeFrame(m.payload);
            if (f == null) {
                BridgeState.log("Dropped bad FA1 frame len=" + m.payload.length);
                continue;
            }
            if (f.kind == 'q') onWatchDataFrame(f);
            else if (f.kind == 'b') BridgeState.log("Watch ACK seq=" + f.seq);
        }
    }

    private void onWatchDataFrame(AgentProto.FaFrame f) {
        String raw = new String(f.data, StandardCharsets.US_ASCII).trim();
        String cmd = (raw.length() >= 4 && raw.regionMatches(true, 0, "ASK:", 0, 4))
                ? "ASK:" + raw.substring(4).trim()
                : raw.toUpperCase(Locale.US);
        enqueueFaAck(f.seq);

        if (!AgentProto.isSeqNewer(f.seq, lastWatchSeq, hasWatchSeq)) {
            BridgeState.log("Replay/dup blocked seq=" + f.seq + " -> ACK only");
            return;
        }
        hasWatchSeq = true;
        lastWatchSeq = f.seq;
        BridgeConfig.setLastWatchSeq(this, f.seq);
        BridgeState.setLastRx(cmd + " (seq " + f.seq + ")");
        BridgeState.log("RX watch seq=" + f.seq + " cmd=" + cmd);

        if (!AgentProto.isAllowedCmd(cmd)) {
            enqueueFaMulti('r', "DENIED");
            BridgeState.log("Blocked non-allowlisted cmd: " + cmd);
            return;
        }
        if (cmdExec.isShutdown()) return;
        cmdExec.execute(() -> enqueueFaMulti('r', callServer(cmd)));
    }

    private long nextAlertPollDelayMs() {
        long now = SystemClock.elapsedRealtime();
        if (!pendingJobIds.isEmpty() && now < fastPollUntilMs) {
            return ALERT_FAST_POLL_MS;
        }
        pendingJobIds.clear();
        fastPollUntilMs = 0L;
        return ALERT_POLL_MS;
    }

    private void onAsyncJobQueued(int jobId) {
        if (jobId <= 0 || settledJobIds.contains(jobId)) return;
        pendingJobIds.add(jobId);
        fastPollUntilMs = SystemClock.elapsedRealtime() + ALERT_FAST_WINDOW_MS;
        scheduleAlertPoll(ALERT_FAST_POLL_MS);
    }

    private void onAsyncJobSettled(List<Integer> jobIds) {
        if (jobIds == null || jobIds.isEmpty()) return;
        for (int jobId : jobIds) {
            if (jobId <= 0) continue;
            settledJobIds.add(jobId);
            while (settledJobIds.size() > SETTLED_JOB_IDS_CAP) {
                Iterator<Integer> it = settledJobIds.iterator();
                it.next();
                it.remove();
            }
            pendingJobIds.remove(jobId);
        }
        if (pendingJobIds.isEmpty()) {
            fastPollUntilMs = 0L;
            scheduleAlertPoll(ALERT_POLL_MS);
        }
    }

    private void scheduleAlertPoll(long delayMs) {
        main.removeCallbacks(alertPollRunnable);
        if (ready) main.postDelayed(alertPollRunnable, delayMs);
    }

    private void triggerAlertPoll() {
        if (!ready || alertPollInFlight || alertExec.isShutdown()) return;
        if (BridgeConfig.getToken(this).isEmpty() || BridgeConfig.getUrl(this).isEmpty()) return;
        alertPollInFlight = true;
        alertExec.execute(() -> {
            try {
                pollAlertsOnce(false);
            } finally {
                main.post(() -> alertPollInFlight = false);
            }
        });
    }

    private void triggerTestAlert() {
        if (alertExec.isShutdown()) return;
        alertExec.execute(() -> {
            String baseUrl = BridgeConfig.getUrl(this);
            String token = BridgeConfig.getToken(this);
            if (baseUrl.isEmpty() || token.isEmpty()) {
                BridgeState.log("Configure Server URL and Token first");
                return;
            }
            HttpURLConnection conn = null;
            try {
                conn = (HttpURLConnection) new URL(baseUrl + "/alerts/test").openConnection();
                conn.setRequestMethod("POST");
                conn.setConnectTimeout(3000);
                conn.setReadTimeout(5000);
                conn.setRequestProperty("Authorization", "Bearer " + token);
                conn.setFixedLengthStreamingMode(0);
                conn.setDoOutput(true);
                int code = conn.getResponseCode();
                BridgeState.log("Test alert HTTP " + code);
                if (code == 200) pollAlertsOnce(false);
            } catch (Exception e) {
                BridgeState.log("Test alert err: " + e.getClass().getSimpleName());
            } finally {
                if (conn != null) conn.disconnect();
            }
        });
    }

    private void pollAlertsOnce(boolean retriedAfterReset) {
        String baseUrl = BridgeConfig.getUrl(this);
        String token = BridgeConfig.getToken(this);
        if (baseUrl.isEmpty() || token.isEmpty()) return;
        int afterId = BridgeConfig.getLastAlertId(this);
        HttpURLConnection conn = null;
        try {
            conn = (HttpURLConnection) new URL(baseUrl + "/alerts?after=" + afterId).openConnection();
            conn.setRequestMethod("GET");
            conn.setConnectTimeout(3000);
            conn.setReadTimeout(5000);
            conn.setRequestProperty("Authorization", "Bearer " + token);
            int code = conn.getResponseCode();
            if (code != 200) {
                BridgeState.log("Alerts HTTP " + code);
                return;
            }
            JSONObject obj = new JSONObject(readAll(conn.getInputStream()));
            int latestId = obj.optInt("latest_id", afterId);
            if (latestId < afterId) {
                BridgeConfig.setLastAlertId(this, 0);
                BridgeState.log("Alert seq reset (" + afterId + "->" + latestId + ")");
                if (latestId > 0 && !retriedAfterReset) {
                    conn.disconnect();
                    conn = null;
                    pollAlertsOnce(true);
                }
                return;
            }
            JSONArray arr = obj.optJSONArray("alerts");
            int maxDelivered = afterId;
            List<Integer> settledIds = new java.util.ArrayList<>();
            if (arr != null) {
                for (int i = 0; i < arr.length(); i++) {
                    JSONObject item = arr.optJSONObject(i);
                    if (item == null) continue;
                    int id = item.optInt("id", 0);
                    String kind = item.optString("kind", "alert");
                    int apvId = item.optInt("approval_id", 0);
                    int jobId = (item.has("job_id") && !item.isNull("job_id")) ? item.optInt("job_id", 0) : 0;
                    String rawText = AgentProto.sanitizeAscii(item.optString("text", ""), AgentProto.MSG_MAX);
                    if (id > afterId && !rawText.isEmpty()) {
                        if ("approval".equals(kind) && apvId >= 1 && apvId <= AgentProto.APPROVAL_ID_MAX) {
                            String pfx = "APV#" + apvId + ":";
                            String wire = rawText.startsWith(pfx)
                                    ? rawText
                                    : AgentProto.sanitizeAscii(pfx + rawText, AgentProto.MSG_MAX);
                            String summary = wire.substring(pfx.length());
                            BridgeState.log("PUSH approval #" + apvId + ": " + summary);
                            postAlertNotification(APPROVAL_NOTIF_BASE + (apvId & 0x3FF), "Approval #" + apvId, summary);
                            if (ready) enqueueFaMulti('p', wire);
                            if (jobId > 0) settledIds.add(jobId);
                        } else {
                            BridgeState.log("PUSH " + kind + " #" + id + ": " + rawText);
                            String title = "job_reply".equals(kind) ? "Agent Reply" : "Agent Alert";
                            postAlertNotification(ALERT_NOTIF_BASE + (id & 0x3FF), title, rawText);
                            if (ready) enqueueFaMulti('p', rawText);
                            if ("job_reply".equals(kind) && jobId > 0) settledIds.add(jobId);
                        }
                        if (id > maxDelivered) maxDelivered = id;
                    }
                }
            }
            if (maxDelivered > afterId) BridgeConfig.setLastAlertId(this, maxDelivered);
            if (!settledIds.isEmpty()) {
                final List<Integer> doneIds = settledIds;
                main.post(() -> onAsyncJobSettled(doneIds));
            }
        } catch (Exception e) {
            BridgeState.log("Alerts err: " + e.getClass().getSimpleName());
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    private String callServer(String cmd) {
        String baseUrl = BridgeConfig.getUrl(this);
        String token = BridgeConfig.getToken(this);
        if (baseUrl.isEmpty() || token.isEmpty()) {
            BridgeState.log("Server URL or token empty");
            return "NO CFG SET";
        }
        HttpURLConnection conn = null;
        try {
            conn = (HttpURLConnection) new URL(baseUrl + "/cmd").openConnection();
            conn.setRequestMethod("POST");
            conn.setConnectTimeout(3000);
            conn.setReadTimeout(cmd.startsWith("ASK:") ? 15000 : 10000);
            conn.setDoOutput(true);
            conn.setRequestProperty("Authorization", "Bearer " + token);
            conn.setRequestProperty("Content-Type", "application/json");
            byte[] body = new JSONObject().put("cmd", cmd).toString().getBytes(StandardCharsets.UTF_8);
            conn.setFixedLengthStreamingMode(body.length);
            try (OutputStream os = conn.getOutputStream()) {
                os.write(body);
            }
            int code = conn.getResponseCode();
            InputStream is = (code >= 200 && code < 300) ? conn.getInputStream() : conn.getErrorStream();
            String resp = readAll(is);
            if (code != 200) {
                BridgeState.log("Server HTTP " + code);
                try {
                    JSONObject errObj = new JSONObject(resp);
                    String er = AgentProto.sanitizeAscii(errObj.optString("reply", ""), AgentProto.MSG_MAX);
                    if (!er.isEmpty()) return er;
                } catch (Exception ignored) {}
                return "SRV ERR HTTP" + code;
            }
            JSONObject obj = new JSONObject(resp);
            if (obj.optBoolean("async", false)) {
                final int queuedJobId = obj.optInt("job_id", 0);
                if (queuedJobId > 0) {
                    main.post(() -> onAsyncJobQueued(queuedJobId));
                }
            }
            String reply = AgentProto.sanitizeAscii(obj.optString("reply", "OK"), AgentProto.MSG_MAX);
            BridgeState.log("Server -> " + reply);
            return reply;
        } catch (Exception e) {
            BridgeState.log("Server err: " + e.getClass().getSimpleName());
            return "SERVER OFFLINE";
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    private static String readAll(InputStream is) throws Exception {
        if (is == null) return "";
        StringBuilder sb = new StringBuilder();
        char[] buf = new char[1024];
        try (BufferedReader br = new BufferedReader(new InputStreamReader(is, StandardCharsets.UTF_8))) {
            int n;
            while ((n = br.read(buf)) != -1) {
                if (sb.length() + n > MAX_HTTP_BODY_CHARS) {
                    throw new java.io.IOException("HTTP response exceeds " + MAX_HTTP_BODY_CHARS + " chars");
                }
                sb.append(buf, 0, n);
            }
        }
        return sb.toString();
    }

    private void enqueueFaAck(int watchSeq) {
        byte[] fa = AgentProto.encodeFrame('a', watchSeq, 0, 0, null);
        enqueueWrite(AgentProto.packSapSvc25(fa, 0), true);
    }

    private void enqueueFaMulti(char kind, String text) {
        String clean = AgentProto.sanitizeAscii(text, AgentProto.MSG_MAX);
        if (clean.isEmpty()) return;
        byte[] raw = clean.getBytes(StandardCharsets.US_ASCII);
        List<byte[]> chunks = AgentProto.splitChunks(raw);
        if (chunks.isEmpty()) return;
        main.post(() -> {
            if (!ready) {
                BridgeState.log("BLE not ready, dropped " + kind + " len=" + raw.length);
                return;
            }
            if (writeQueue.size() + chunks.size() > WRITE_QUEUE_MAX) {
                BridgeState.log("TX queue full, dropped " + kind + " len=" + raw.length);
                return;
            }
            int firstSeq = BridgeConfig.nextTxSeqRange(this, kind, chunks.size());
            int off = 0, idx = 0;
            for (byte[] chunk : chunks) {
                int seq = (firstSeq + idx++) & 0xFFFF;
                byte[] fa = AgentProto.encodeFrame(kind, seq, raw.length, off, chunk);
                writeQueue.addLast(AgentProto.packSapSvc25(fa, 0));
                off += chunk.length;
            }
            BridgeState.setLastTx(clean + " (" + kind + " seq " + firstSeq + ", " + chunks.size() + "c)");
            drainWriteQueue();
        });
    }

    private void enqueueWrite(byte[] sapFrame, boolean priority) {
        main.post(() -> {
            if (!priority && writeQueue.size() >= WRITE_QUEUE_MAX) writeQueue.removeFirst();
            if (priority) writeQueue.addFirst(sapFrame);
            else writeQueue.addLast(sapFrame);
            drainWriteQueue();
        });
    }

    private void drainWriteQueue() {
        if (!ready || gatt == null || writeChar == null || writeInFlight) return;
        long since = System.currentTimeMillis() - lastWriteAt;
        if (since < MIN_WRITE_GAP_MS) {
            main.removeCallbacks(drainRunnable);
            main.postDelayed(drainRunnable, MIN_WRITE_GAP_MS - since);
            return;
        }
        byte[] next = writeQueue.pollFirst();
        if (next == null) {
            writeBusyRetries = 0;
            return;
        }

        int props = writeChar.getProperties();
        int wtype = ((props & BluetoothGattCharacteristic.PROPERTY_WRITE) != 0)
                ? BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
                : BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE;
        try {
            boolean ok;
            int rc = 0;
            if (Build.VERSION.SDK_INT >= 33) {
                rc = gatt.writeCharacteristic(writeChar, next, wtype);
                ok = (rc == 0);
                if (!ok) BridgeState.log("writeCharacteristic rc=" + rc + " len=" + next.length);
            } else {
                writeChar.setWriteType(wtype);
                writeChar.setValue(next);
                ok = gatt.writeCharacteristic(writeChar);
            }
            if (ok) {
                writeBusyRetries = 0;
                writeInFlight = true;
                BridgeState.log("TX BLE len=" + next.length + " wtype=" + wtype + " props=" + props);
                main.removeCallbacks(stuckRunnable);
                main.postDelayed(stuckRunnable, WRITE_STUCK_MS);
            } else if (rc == 201 && writeBusyRetries < MAX_WRITE_BUSY_RETRIES) {
                writeBusyRetries++;
                writeQueue.addFirst(next);
                BridgeState.log("GATT busy (rc=201), requeue retry=" + writeBusyRetries);
                main.removeCallbacks(drainRunnable);
                main.postDelayed(drainRunnable, WRITE_BUSY_RETRY_MS);
            } else {
                writeBusyRetries = 0;
                BridgeState.log("writeCharacteristic refused/dropped");
                main.postDelayed(drainRunnable, MIN_WRITE_GAP_MS);
            }
        } catch (SecurityException se) {
            writeBusyRetries = 0;
            BridgeState.log("BLE write denied: " + se.getMessage());
        }
    }
}
