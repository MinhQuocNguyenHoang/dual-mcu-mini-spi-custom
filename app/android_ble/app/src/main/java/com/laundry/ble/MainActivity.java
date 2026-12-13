package com.laundry.ble;

import android.Manifest;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.pm.PackageManager;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.inputmethod.EditorInfo;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import androidx.annotation.NonNull;
import androidx.appcompat.app.AppCompatActivity;
import androidx.appcompat.widget.SwitchCompat;
import androidx.core.app.ActivityCompat;
import androidx.core.content.ContextCompat;

import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

public class MainActivity extends AppCompatActivity implements LaundryBleManager.Listener {

    private static final int REQ_BLE_PERMS = 1001;
    private static final long AUTO_SYNC_INTERVAL_MS = 1500L;
    private static final long SUITE_STEP_TIMEOUT_MS = 6000L;
    private static final int MAX_LOG_CHARS = 18000;

    /* Matches master_session.c STAT notify: "M1:BOOKED(25) M2:WASH(12)" */
    private static final Pattern STAT_PATTERN = Pattern.compile(
            "M1:([A-Z]+)\\((\\d+)\\)\\s+M2:([A-Z]+)\\((\\d+)\\)");
    /* Matches single-machine notify: "M1 BOOKED 30s" */
    private static final Pattern SINGLE_PATTERN = Pattern.compile(
            "M([12])\\s+([A-Z]+)\\s+(\\d+)s");
    /* Matches TEST IDEMP notify: "IDEMP OK M1 BOOKED" */
    private static final Pattern IDEMP_PATTERN = Pattern.compile(
            "IDEMP OK M([12])\\s+([A-Z]+)");

    private static class SuiteStep {
        final String name;
        final String command;
        final String expectedPrefix;

        SuiteStep(String name, String command, String expectedPrefix) {
            this.name = name;
            this.command = command;
            this.expectedPrefix = expectedPrefix;
        }
    }

    private final Handler handler = new Handler(Looper.getMainLooper());
    private final SimpleDateFormat timeFmt = new SimpleDateFormat("HH:mm:ss.SSS", Locale.US);

    private LaundryBleManager bleManager;

    private TextView tvConnStatus;
    private Button btnConnect;
    private Button btnDisconnect;
    private SwitchCompat swAutoSync;
    private CheckBox cbHideAutoStat;

    private TextView tvM1State, tvM1Time, tvM2State, tvM2Time;
    private EditText etM1Dur, etM2Dur, etBurstCnt, etRawCmd;
    private TextView tvSuiteResult;
    private Button btnRunAutoSuite;
    private ScrollView svLog;
    private TextView tvLog;

    private String lastM1State = "IDLE";
    private String lastM2State = "IDLE";

    private boolean isConnected = false;
    private boolean userCmdInFlight = false;
    private boolean lastSentWasAutoStat = false;

    /* Sequential Automated Protocol Test Suite state */
    private final List<SuiteStep> suiteSteps = new ArrayList<>();
    private boolean suiteRunning = false;
    private int suiteIdx = 0;
    private int suitePass = 0;
    private int suiteFail = 0;

    private final Runnable userCmdTimeoutTask = () -> userCmdInFlight = false;

    private final Runnable autoSyncTask = new Runnable() {
        @Override
        public void run() {
            if (isConnected && bleManager.isReady()
                    && swAutoSync.isChecked()
                    && !userCmdInFlight
                    && !suiteRunning) {
                lastSentWasAutoStat = true;
                bleManager.sendCommand("STAT");
            }
            if (isConnected) {
                handler.postDelayed(this, AUTO_SYNC_INTERVAL_MS);
            }
        }
    };

    private final Runnable suiteTimeoutTask = () -> {
        if (!suiteRunning) {
            return;
        }
        SuiteStep step = suiteSteps.get(suiteIdx);
        suiteFail++;
        appendLog("[SUITE][FAIL] " + step.name + " -> TIMEOUT (không nhận phản hồi)");
        advanceSuite();
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_main);

        bleManager = new LaundryBleManager(this, this);
        bindViews();
        wireEvents();
        updateMachineCard(1, "IDLE", 0);
        updateMachineCard(2, "IDLE", 0);
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        handler.removeCallbacksAndMessages(null);
        bleManager.disconnect();
    }

    private void bindViews() {
        tvConnStatus = findViewById(R.id.tvConnStatus);
        btnConnect = findViewById(R.id.btnConnect);
        btnDisconnect = findViewById(R.id.btnDisconnect);
        swAutoSync = findViewById(R.id.swAutoSync);
        cbHideAutoStat = findViewById(R.id.cbHideAutoStat);

        tvM1State = findViewById(R.id.tvM1State);
        tvM1Time = findViewById(R.id.tvM1Time);
        tvM2State = findViewById(R.id.tvM2State);
        tvM2Time = findViewById(R.id.tvM2Time);

        etM1Dur = findViewById(R.id.etM1Dur);
        etM2Dur = findViewById(R.id.etM2Dur);
        etBurstCnt = findViewById(R.id.etBurstCnt);
        etRawCmd = findViewById(R.id.etRawCmd);

        tvSuiteResult = findViewById(R.id.tvSuiteResult);
        btnRunAutoSuite = findViewById(R.id.btnRunAutoSuite);
        svLog = findViewById(R.id.svLog);
        tvLog = findViewById(R.id.tvLog);
    }

    private void wireEvents() {
        btnConnect.setOnClickListener(v -> {
            if (ensureBlePermissions()) {
                bleManager.startScanAndConnect();
            }
        });

        btnDisconnect.setOnClickListener(v -> {
            stopSuite();
            bleManager.disconnect();
        });

        swAutoSync.setOnCheckedChangeListener((btn, checked) -> {
            appendLog("[SYNC] Auto-Sync 2 chiều: " + (checked ? "BẬT" : "TẮT"));
            if (checked && isConnected) {
                handler.removeCallbacks(autoSyncTask);
                handler.postDelayed(autoSyncTask, 300L);
            }
        });

        findViewById(R.id.btnPing).setOnClickListener(v -> sendUserCommand("PING"));
        findViewById(R.id.btnStat).setOnClickListener(v -> sendUserCommand("STAT"));

        /* Washer 1 controls */
        findViewById(R.id.btnM1Book).setOnClickListener(v -> sendUserCommand("BOOK 1"));
        findViewById(R.id.btnM1Start).setOnClickListener(v -> sendStartCommand(1, etM1Dur));
        findViewById(R.id.btnM1Ext).setOnClickListener(v -> sendUserCommand("EXT 1"));
        findViewById(R.id.btnM1Cancel).setOnClickListener(v -> sendUserCommand("CANCEL 1"));
        findViewById(R.id.btnM1Reset).setOnClickListener(v -> sendUserCommand("RESET 1"));

        /* Washer 2 controls */
        findViewById(R.id.btnM2Book).setOnClickListener(v -> sendUserCommand("BOOK 2"));
        findViewById(R.id.btnM2Start).setOnClickListener(v -> sendStartCommand(2, etM2Dur));
        findViewById(R.id.btnM2Ext).setOnClickListener(v -> sendUserCommand("EXT 2"));
        findViewById(R.id.btnM2Cancel).setOnClickListener(v -> sendUserCommand("CANCEL 2"));
        findViewById(R.id.btnM2Reset).setOnClickListener(v -> sendUserCommand("RESET 2"));

        /* Fault-injection SPI protocol tests */
        findViewById(R.id.btnTestCrc).setOnClickListener(v -> sendUserCommand("TEST CRC"));
        findViewById(R.id.btnTestNoise).setOnClickListener(v -> sendUserCommand("TEST NOISE"));
        findViewById(R.id.btnTestVer).setOnClickListener(v -> sendUserCommand("TEST VER"));
        findViewById(R.id.btnTestCmd).setOnClickListener(v -> sendUserCommand("TEST CMD"));
        findViewById(R.id.btnTestIdemp1).setOnClickListener(v -> sendUserCommand("TEST IDEMP 1"));
        findViewById(R.id.btnTestIdemp2).setOnClickListener(v -> sendUserCommand("TEST IDEMP 2"));
        findViewById(R.id.btnTestBurst).setOnClickListener(v -> {
            String cnt = etBurstCnt.getText().toString().trim();
            sendUserCommand(cnt.isEmpty() ? "TEST BURST 20" : ("TEST BURST " + cnt));
        });

        /* Negative input validation tests */
        findViewById(R.id.btnErrBook0).setOnClickListener(v -> sendUserCommand("BOOK 0"));
        findViewById(R.id.btnErrBook3).setOnClickListener(v -> sendUserCommand("BOOK 3"));
        findViewById(R.id.btnErrStart2).setOnClickListener(v -> sendUserCommand("START 1 2"));
        findViewById(R.id.btnErrFoo).setOnClickListener(v -> sendUserCommand("FOO"));

        /* Automated Full Test Suite */
        btnRunAutoSuite.setOnClickListener(v -> {
            if (suiteRunning) {
                stopSuite();
            } else {
                startAutoSuite();
            }
        });

        /* Custom raw command */
        findViewById(R.id.btnSendRaw).setOnClickListener(v -> sendRawInput());
        etRawCmd.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_SEND) {
                sendRawInput();
                return true;
            }
            return false;
        });

        /* Console utilities */
        findViewById(R.id.btnClearLog).setOnClickListener(v -> tvLog.setText(""));
        findViewById(R.id.btnCopyLog).setOnClickListener(v -> {
            ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
            if (cm != null) {
                cm.setPrimaryClip(ClipData.newPlainText("BLE_Log", tvLog.getText()));
                Toast.makeText(this, "Đã copy log vào clipboard", Toast.LENGTH_SHORT).show();
            }
        });
    }

    private void sendStartCommand(int machineId, EditText etDur) {
        String dur = etDur.getText().toString().trim();
        if (dur.isEmpty()) {
            sendUserCommand("START " + machineId);
        } else {
            sendUserCommand("START " + machineId + " " + dur);
        }
    }

    private void sendRawInput() {
        String cmd = etRawCmd.getText().toString().trim();
        if (!cmd.isEmpty()) {
            sendUserCommand(cmd);
            etRawCmd.setText("");
        }
    }

    private void sendUserCommand(String cmd) {
        if (!isConnected || !bleManager.isReady()) {
            Toast.makeText(this, "Chưa kết nối LAUNDRY_BLE", Toast.LENGTH_SHORT).show();
            return;
        }
        if (suiteRunning) {
            Toast.makeText(this, "Đang chạy Test Suite tự động...", Toast.LENGTH_SHORT).show();
            return;
        }

        lastSentWasAutoStat = false;
        userCmdInFlight = true;
        long lockMs = cmd.toUpperCase(Locale.US).startsWith("TEST BURST") ? 12000L : 3000L;
        handler.removeCallbacks(userCmdTimeoutTask);
        handler.postDelayed(userCmdTimeoutTask, lockMs);

        if (bleManager.sendCommand(cmd)) {
            appendLog("TX -> " + cmd);
        } else {
            userCmdInFlight = false;
        }
    }

    /* ----------------------------------------------------------------------
     * Automated Protocol Test Suite (exercises normal, error, and 6 TEST cmds)
     * ---------------------------------------------------------------------- */
    private void startAutoSuite() {
        if (!isConnected || !bleManager.isReady()) {
            Toast.makeText(this, "Hãy kết nối LAUNDRY_BLE trước", Toast.LENGTH_SHORT).show();
            return;
        }

        suiteSteps.clear();
        suiteSteps.add(new SuiteStep("1. PING kết nối SPI", "PING", "OK PING"));
        suiteSteps.add(new SuiteStep("2. RESET M2 về IDLE (chuẩn bị IDEMP)", "RESET 2", "M2 IDLE"));
        suiteSteps.add(new SuiteStep("3. TEST CRC (đảo bit + tự Retry)", "TEST CRC", "OK PING"));
        suiteSteps.add(new SuiteStep("4. TEST NOISE (4B rác + Resync)", "TEST NOISE", "OK PING"));
        suiteSteps.add(new SuiteStep("5. TEST VER (sai version -> NACK)", "TEST VER", "NACK ERR_UNSUPPORTED_VER"));
        suiteSteps.add(new SuiteStep("6. TEST CMD (lệnh lạ -> NACK)", "TEST CMD", "NACK ERR_UNKNOWN_CMD"));
        suiteSteps.add(new SuiteStep("7. TEST IDEMP 2 (trùng SEQ -> cache)", "TEST IDEMP 2", "IDEMP OK M2 BOOKED"));
        suiteSteps.add(new SuiteStep("8. BOOK 2 lần 2 (SEQ mới -> ERR_BUSY)", "BOOK 2", "NACK ERR_BUSY"));
        suiteSteps.add(new SuiteStep("9. CANCEL 2 trả về IDLE", "CANCEL 2", "M2 IDLE"));
        suiteSteps.add(new SuiteStep("10. TEST BURST 10 gói liên tiếp", "TEST BURST 10", "BURST 10/10"));
        suiteSteps.add(new SuiteStep("11. Chặn lệnh sai BOOK 3", "BOOK 3", "ERR_OUT_OF_RANGE"));
        suiteSteps.add(new SuiteStep("12. STAT đồng bộ trạng thái", "STAT", "M1:"));

        suiteRunning = true;
        suiteIdx = 0;
        suitePass = 0;
        suiteFail = 0;
        btnRunAutoSuite.setText("Dừng Test Suite");
        tvSuiteResult.setText("Đang chạy 1/" + suiteSteps.size() + "...");
        appendLog("========== BẮT ĐẦU TEST SUITE (" + suiteSteps.size() + " bước) ==========");
        runCurrentSuiteStep();
    }

    private void runCurrentSuiteStep() {
        if (!suiteRunning || suiteIdx >= suiteSteps.size()) {
            finishSuite();
            return;
        }
        SuiteStep step = suiteSteps.get(suiteIdx);
        tvSuiteResult.setText("Đang chạy " + (suiteIdx + 1) + "/" + suiteSteps.size() + ": " + step.command);
        lastSentWasAutoStat = false;
        appendLog("TX -> " + step.command + "   (" + step.name + ")");
        bleManager.sendCommand(step.command);

        long timeout = step.command.startsWith("TEST BURST") ? 12000L : SUITE_STEP_TIMEOUT_MS;
        handler.removeCallbacks(suiteTimeoutTask);
        handler.postDelayed(suiteTimeoutTask, timeout);
    }

    private void handleSuiteNotify(String payload) {
        handler.removeCallbacks(suiteTimeoutTask);
        SuiteStep step = suiteSteps.get(suiteIdx);
        boolean passed = payload.startsWith(step.expectedPrefix);
        if (passed) {
            suitePass++;
            appendLog("[SUITE][PASS] " + step.name + " -> " + payload);
        } else {
            suiteFail++;
            appendLog("[SUITE][FAIL] " + step.name + " | mong đợi '" + step.expectedPrefix + "...' nhưng nhận '" + payload + "'");
        }
        advanceSuite();
    }

    private void advanceSuite() {
        suiteIdx++;
        if (suiteIdx >= suiteSteps.size()) {
            finishSuite();
        } else {
            handler.postDelayed(this::runCurrentSuiteStep, 250L);
        }
    }

    private void finishSuite() {
        handler.removeCallbacks(suiteTimeoutTask);
        suiteRunning = false;
        btnRunAutoSuite.setText("Chạy Test Suite tự động (Full Protocol)");
        String summary = "Kết quả Test Suite: " + suitePass + "/" + suiteSteps.size()
                + " PASS, " + suiteFail + " FAIL";
        tvSuiteResult.setText(summary);
        appendLog("========== " + summary + " ==========");
    }

    private void stopSuite() {
        if (suiteRunning) {
            handler.removeCallbacks(suiteTimeoutTask);
            suiteRunning = false;
            btnRunAutoSuite.setText("Chạy Test Suite tự động (Full Protocol)");
            tvSuiteResult.setText("Test Suite đã dừng.");
            appendLog("[SUITE] Đã dừng.");
        }
    }

    /* ----------------------------------------------------------------------
     * LaundryBleManager.Listener callbacks
     * ---------------------------------------------------------------------- */
    @Override
    public void onStateChanged(String statusText, boolean connected) {
        tvConnStatus.setText(statusText);
        isConnected = connected;
        btnConnect.setEnabled(!connected);
        btnDisconnect.setEnabled(connected);

        handler.removeCallbacks(autoSyncTask);
        if (connected) {
            /* Initial sync right after Notify is enabled */
            handler.postDelayed(() -> {
                if (isConnected && bleManager.isReady()) {
                    lastSentWasAutoStat = false;
                    bleManager.sendCommand("STAT");
                    handler.postDelayed(autoSyncTask, AUTO_SYNC_INTERVAL_MS);
                }
            }, 250L);
        } else {
            userCmdInFlight = false;
            stopSuite();
        }
    }

    @Override
    public void onLog(String message) {
        appendLog(message);
    }

    @Override
    public void onNotifyReceived(String payload) {
        userCmdInFlight = false;
        handler.removeCallbacks(userCmdTimeoutTask);

        boolean wasAutoStat = lastSentWasAutoStat;
        lastSentWasAutoStat = false;

        boolean stateChanged = parseAndUpdateWasherUi(payload, wasAutoStat);

        if (suiteRunning) {
            handleSuiteNotify(payload);
            return;
        }

        if (!(wasAutoStat && cbHideAutoStat.isChecked() && !stateChanged)) {
            appendLog("RX <- " + payload);
        }
    }

    private boolean parseAndUpdateWasherUi(String payload, boolean fromAutoStat) {
        Matcher statM = STAT_PATTERN.matcher(payload);
        if (statM.find()) {
            String s1 = statM.group(1);
            int t1 = parseIntSafe(statM.group(2));
            String s2 = statM.group(3);
            int t2 = parseIntSafe(statM.group(4));

            boolean changed = !s1.equals(lastM1State) || !s2.equals(lastM2State);
            if (fromAutoStat) {
                if (!s1.equals(lastM1State)) {
                    appendLog("[SYNC 2 CHIỀU] M1 đổi trạng thái (nút bấm/timer): "
                            + lastM1State + " -> " + s1 + " (" + t1 + "s)");
                }
                if (!s2.equals(lastM2State)) {
                    appendLog("[SYNC 2 CHIỀU] M2 đổi trạng thái (nút bấm/timer): "
                            + lastM2State + " -> " + s2 + " (" + t2 + "s)");
                }
            }
            updateMachineCard(1, s1, t1);
            updateMachineCard(2, s2, t2);
            return changed;
        }

        Matcher singleM = SINGLE_PATTERN.matcher(payload);
        if (singleM.find()) {
            int id = parseIntSafe(singleM.group(1));
            String st = singleM.group(2);
            int sec = parseIntSafe(singleM.group(3));
            updateMachineCard(id, st, sec);
            return true;
        }

        Matcher idempM = IDEMP_PATTERN.matcher(payload);
        if (idempM.find()) {
            int id = parseIntSafe(idempM.group(1));
            String st = idempM.group(2);
            int sec = "BOOKED".equals(st) ? 30 : 0;
            updateMachineCard(id, st, sec);
            return true;
        }

        return false;
    }

    private void updateMachineCard(int id, String state, int sec) {
        TextView tvState = (id == 1) ? tvM1State : tvM2State;
        TextView tvTime = (id == 1) ? tvM1Time : tvM2Time;

        if (id == 1) {
            lastM1State = state;
        } else if (id == 2) {
            lastM2State = state;
        }

        String label = "IDLE".equals(state) ? "FREE" : state;
        tvState.setText(label);
        tvTime.setText(sec + "s");

        int bgRes;
        int fgRes;
        switch (state) {
            case "BOOKED":
                bgRes = R.color.state_booked_bg;
                fgRes = R.color.state_booked_fg;
                break;
            case "WASH":
                bgRes = R.color.state_wash_bg;
                fgRes = R.color.state_wash_fg;
                break;
            case "DONE":
                bgRes = R.color.state_done_bg;
                fgRes = R.color.state_done_fg;
                break;
            default:
                bgRes = R.color.state_idle_bg;
                fgRes = R.color.state_idle_fg;
                break;
        }

        tvState.setTextColor(ContextCompat.getColor(this, fgRes));
        if (tvState.getBackground() instanceof GradientDrawable) {
            ((GradientDrawable) tvState.getBackground().mutate())
                    .setColor(ContextCompat.getColor(this, bgRes));
        }
    }

    private int parseIntSafe(String s) {
        try {
            return Integer.parseInt(s);
        } catch (Exception e) {
            return 0;
        }
    }

    private void appendLog(String line) {
        String ts = timeFmt.format(new Date());
        CharSequence existing = tvLog.getText();
        if (existing.length() > MAX_LOG_CHARS) {
            tvLog.setText(existing.subSequence(existing.length() - (MAX_LOG_CHARS / 2), existing.length()));
        }
        tvLog.append(ts + " " + line + "\n");
        svLog.post(() -> svLog.fullScroll(ScrollView.FOCUS_DOWN));
    }

    /* ----------------------------------------------------------------------
     * Runtime BLE Permissions (Android 8..11 vs Android 12+)
     * ---------------------------------------------------------------------- */
    private boolean ensureBlePermissions() {
        List<String> needed = new ArrayList<>();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            if (ContextCompat.checkSelfPermission(this, Manifest.permission.BLUETOOTH_SCAN)
                    != PackageManager.PERMISSION_GRANTED) {
                needed.add(Manifest.permission.BLUETOOTH_SCAN);
            }
            if (ContextCompat.checkSelfPermission(this, Manifest.permission.BLUETOOTH_CONNECT)
                    != PackageManager.PERMISSION_GRANTED) {
                needed.add(Manifest.permission.BLUETOOTH_CONNECT);
            }
        } else {
            if (ContextCompat.checkSelfPermission(this, Manifest.permission.ACCESS_FINE_LOCATION)
                    != PackageManager.PERMISSION_GRANTED) {
                needed.add(Manifest.permission.ACCESS_FINE_LOCATION);
            }
        }

        if (!needed.isEmpty()) {
            ActivityCompat.requestPermissions(this, needed.toArray(new String[0]), REQ_BLE_PERMS);
            return false;
        }
        return true;
    }

    @Override
    public void onRequestPermissionsResult(int requestCode,
                                           @NonNull String[] permissions,
                                           @NonNull int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQ_BLE_PERMS) {
            boolean allGranted = grantResults.length > 0;
            for (int r : grantResults) {
                if (r != PackageManager.PERMISSION_GRANTED) {
                    allGranted = false;
                    break;
                }
            }
            if (allGranted) {
                bleManager.startScanAndConnect();
            } else {
                Toast.makeText(this, "Cần cấp quyền Bluetooth để quét LAUNDRY_BLE", Toast.LENGTH_LONG).show();
            }
        }
    }
}
