package io.fit3agent.bridge;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.text.InputType;
import android.view.Gravity;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.ArrayList;
import java.util.List;

public final class MainActivity extends Activity {
    private static final int REQ_PERMS = 42;

    private TextView tvStatus;
    private TextView tvLast;
    private TextView tvLog;
    private EditText etMac;
    private EditText etUrl;
    private EditText etToken;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.BLACK);
        int pad = dp(16);
        root.setPadding(pad, dp(24), pad, pad);

        TextView title = new TextView(this);
        title.setText("FIT3 AGENT BRIDGE");
        title.setTextColor(Color.parseColor("#60D4FF"));
        title.setTextSize(22f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        tvStatus = label("BLE: STOPPED", "#E8F0FF", 15f);
        tvLast = label("RX: -  |  TX: -", "#8298C6", 12f);
        root.addView(tvStatus);
        root.addView(tvLast);

        root.addView(label("Fit3 Bluetooth MAC", "#8298C6", 12f));
        etMac = input(BridgeConfig.getMac(this), "AA:BB:CC:DD:EE:FF", false);
        root.addView(etMac);

        root.addView(label("Server URL (HTTPS recommended)", "#8298C6", 12f));
        etUrl = input(BridgeConfig.getUrl(this), "https://agent.example.com", false);
        root.addView(etUrl);

        root.addView(label("Bearer Token", "#8298C6", 12f));
        etToken = input(BridgeConfig.getToken(this), "token from ~/.config/fit3-agent/token", true);
        root.addView(etToken);

        LinearLayout row1 = row();
        row1.addView(btn("SAVE", "#1E3A4C", v -> saveInputs()));
        row1.addView(btn("START", "#2A4AE0", v -> startBridge()));
        row1.addView(btn("STOP", "#5C2626", v -> stopBridge()));
        root.addView(row1);

        LinearLayout row2 = row();
        row2.addView(btn("TEST SERVER", "#224B42", v -> testServer()));
        row2.addView(btn("SEND PING", "#373B66", v -> sendPing()));
        row2.addView(btn("RESET SEQ", "#4A3A20", v -> resetSeq()));
        root.addView(row2);

        LinearLayout row3 = row();
        row3.addView(btn("TEST ALERT", "#6B3A2A", v -> testAlert()));
        root.addView(row3);

        root.addView(label("Live Log", "#8298C6", 12f));
        tvLog = new TextView(this);
        tvLog.setTextColor(Color.parseColor("#B8F2FF"));
        tvLog.setTextSize(11f);
        tvLog.setTypeface(Typeface.MONOSPACE);
        tvLog.setBackgroundColor(Color.parseColor("#0A1226"));
        tvLog.setPadding(dp(10), dp(10), dp(10), dp(10));

        ScrollView scroll = new ScrollView(this);
        LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f);
        sp.topMargin = dp(6);
        scroll.setLayoutParams(sp);
        scroll.addView(tvLog);
        root.addView(scroll);

        setContentView(root);
        BridgeState.setListener(() -> runOnUiThread(this::refreshUi));
        requestNeededPerms();
        refreshUi();
    }

    @Override
    protected void onResume() {
        super.onResume();
        refreshUi();
    }

    @Override
    protected void onDestroy() {
        BridgeState.setListener(null);
        super.onDestroy();
    }

    private void saveInputs() {
        BridgeConfig.save(this,
                etMac.getText().toString(),
                etUrl.getText().toString(),
                etToken.getText().toString());
        BridgeState.log("Config saved");
    }

    private void startBridge() {
        saveInputs();
        String mac = BridgeConfig.getMac(this);
        if (!mac.matches("([0-9A-F]{2}:){5}[0-9A-F]{2}")) {
            BridgeState.log("Set a valid Fit3 MAC (AA:BB:CC:DD:EE:FF)");
            return;
        }
        String url = BridgeConfig.getUrl(this);
        if (!url.startsWith("https://") && !url.startsWith("http://")) {
            BridgeState.log("Set Server URL starting with https:// or http://");
            return;
        }
        if (!requestNeededPerms()) {
            Intent i = new Intent(this, AgentBridgeService.class);
            i.setAction(AgentBridgeService.ACTION_START);
            startForegroundService(i);
        }
    }

    private void stopBridge() {
        Intent i = new Intent(this, AgentBridgeService.class);
        i.setAction(AgentBridgeService.ACTION_STOP);
        startService(i);
    }

    private void sendPing() {
        Intent i = new Intent(this, AgentBridgeService.class);
        i.setAction(AgentBridgeService.ACTION_SEND_PING);
        startService(i);
    }

    private void resetSeq() {
        BridgeConfig.resetWatchSeq(this);
        Intent i = new Intent(this, AgentBridgeService.class);
        i.setAction(AgentBridgeService.ACTION_RESET_SEQ);
        startService(i);
        BridgeState.log("Watch anti-replay sequence reset");
    }

    private void testAlert() {
        if (!BridgeState.isRunning()) {
            BridgeState.log("Start bridge before TEST ALERT");
            return;
        }
        Intent i = new Intent(this, AgentBridgeService.class);
        i.setAction(AgentBridgeService.ACTION_TEST_ALERT);
        startService(i);
    }

    private void testServer() {
        saveInputs();
        String baseUrl = BridgeConfig.getUrl(this);
        if (!baseUrl.startsWith("https://") && !baseUrl.startsWith("http://")) {
            BridgeState.log("Set Server URL first");
            return;
        }
        String urlStr = baseUrl + "/health";
        new Thread(() -> {
            HttpURLConnection c = null;
            try {
                c = (HttpURLConnection) new URL(urlStr).openConnection();
                c.setConnectTimeout(3000);
                c.setReadTimeout(3000);
                int code = c.getResponseCode();
                String body = "";
                try (BufferedReader br = new BufferedReader(new InputStreamReader(c.getInputStream()))) {
                    String line = br.readLine();
                    if (line != null) body = line;
                }
                BridgeState.log("Server /health " + code + " " + body);
            } catch (Exception e) {
                BridgeState.log("Server /health FAIL: " + e.getMessage());
            } finally {
                if (c != null) c.disconnect();
            }
        }).start();
    }

    private boolean requestNeededPerms() {
        if (Build.VERSION.SDK_INT < 31) return false;
        List<String> missing = new ArrayList<>();
        String[] req = (Build.VERSION.SDK_INT >= 33)
                ? new String[]{
                        Manifest.permission.BLUETOOTH_CONNECT,
                        Manifest.permission.BLUETOOTH_SCAN,
                        Manifest.permission.POST_NOTIFICATIONS
                }
                : new String[]{
                        Manifest.permission.BLUETOOTH_CONNECT,
                        Manifest.permission.BLUETOOTH_SCAN
                };
        for (String p : req) {
            if (checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) missing.add(p);
        }
        if (missing.isEmpty()) return false;
        requestPermissions(missing.toArray(new String[0]), REQ_PERMS);
        return true;
    }

    private void refreshUi() {
        tvStatus.setText("BLE: " + BridgeState.getBleStatus());
        tvLast.setText("RX: " + BridgeState.getLastRx() + "\nTX: " + BridgeState.getLastTx());
        String logs = BridgeState.getLogText();
        tvLog.setText(logs.isEmpty() ? "(no events yet)" : logs);
    }

    private TextView label(String text, String colorHex, float sp) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextColor(Color.parseColor(colorHex));
        tv.setTextSize(sp);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(8);
        tv.setLayoutParams(lp);
        return tv;
    }

    private EditText input(String value, String hint, boolean secret) {
        EditText et = new EditText(this);
        et.setText(value);
        et.setHint(hint);
        et.setTextColor(Color.WHITE);
        et.setHintTextColor(Color.parseColor("#5C6E90"));
        et.setBackgroundColor(Color.parseColor("#14203E"));
        et.setPadding(dp(10), dp(8), dp(10), dp(8));
        et.setSingleLine(true);
        et.setInputType(secret
                ? (InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD)
                : (InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS));
        return et;
    }

    private LinearLayout row() {
        LinearLayout ll = new LinearLayout(this);
        ll.setOrientation(LinearLayout.HORIZONTAL);
        ll.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(10);
        ll.setLayoutParams(lp);
        return ll;
    }

    private Button btn(String text, String bgHex, android.view.View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(text);
        b.setTextColor(Color.WHITE);
        b.setBackgroundColor(Color.parseColor(bgHex));
        b.setTextSize(12f);
        b.setOnClickListener(l);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        lp.setMargins(dp(3), 0, dp(3), 0);
        b.setLayoutParams(lp);
        return b;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }
}
