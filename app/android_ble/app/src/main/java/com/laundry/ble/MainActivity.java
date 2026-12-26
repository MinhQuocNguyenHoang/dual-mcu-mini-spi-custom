package com.laundry.ble;

import android.Manifest;
import android.annotation.SuppressLint;
import android.bluetooth.BluetoothAdapter;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.view.View;
import android.webkit.JavascriptInterface;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Toast;

import androidx.annotation.NonNull;
import androidx.appcompat.app.AppCompatActivity;
import androidx.core.app.ActivityCompat;
import androidx.core.content.ContextCompat;

import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

public class MainActivity extends AppCompatActivity implements LaundryBleManager.Listener {

    private static final int REQ_BLE_PERMS = 1001;
    private static final int REQ_ENABLE_BT = 1002;

    private WebView webView;
    private LaundryBleManager bleManager;
    private boolean pageLoaded = false;

    @SuppressLint("SetJavaScriptEnabled")
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_main);

        bleManager = new LaundryBleManager(this, this);

        webView = findViewById(R.id.webView);
        webView.setBackgroundColor(Color.parseColor("#EEF2F9"));
        webView.setOverScrollMode(View.OVER_SCROLL_NEVER);

        WebSettings settings = webView.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        settings.setAllowFileAccess(true);
        settings.setBuiltInZoomControls(false);
        settings.setDisplayZoomControls(false);
        settings.setUseWideViewPort(true);
        settings.setLoadWithOverviewMode(true);

        webView.setWebChromeClient(new WebChromeClient());
        webView.setWebViewClient(new WebViewClient() {
            @Override
            public void onPageFinished(WebView view, String url) {
                pageLoaded = true;
            }
        });

        webView.addJavascriptInterface(new BleJsBridge(), "AndroidBle");
        webView.loadUrl("file:///android_asset/index.html");
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        bleManager.disconnect();
        if (webView != null) {
            webView.removeJavascriptInterface("AndroidBle");
            webView.destroy();
            webView = null;
        }
    }

    private void evalJs(String script) {
        if (webView != null && pageLoaded) {
            webView.evaluateJavascript(script, null);
        }
    }

    private void requestConnectFlow() {
        if (!ensureBlePermissions()) {
            return;
        }
        if (!bleManager.isBluetoothEnabled()) {
            try {
                Intent enableBtIntent = new Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE);
                startActivityForResult(enableBtIntent, REQ_ENABLE_BT);
                onLog("[BLE] Đang yêu cầu bật Bluetooth...", "warn");
            } catch (SecurityException e) {
                onLog("[BLE] Vui lòng bật Bluetooth trong Cài đặt rồi thử lại.", "warn");
                Toast.makeText(this, "Vui lòng bật Bluetooth", Toast.LENGTH_SHORT).show();
            }
            return;
        }
        bleManager.startScanAndConnect();
    }

    /* ----------------------------------------------------------------------
     * JS -> Native Bridge (window.AndroidBle)
     * ---------------------------------------------------------------------- */
    private class BleJsBridge {
        @JavascriptInterface
        public void connect() {
            runOnUiThread(MainActivity.this::requestConnectFlow);
        }

        @JavascriptInterface
        public void disconnect() {
            runOnUiThread(() -> bleManager.disconnect());
        }

        @JavascriptInterface
        public boolean sendCommand(String cmd) {
            if (cmd == null || cmd.trim().isEmpty()) {
                return false;
            }
            return bleManager.sendCommand(cmd.trim());
        }

        @JavascriptInterface
        public void copyLog(String text) {
            runOnUiThread(() -> {
                ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
                if (cm != null) {
                    cm.setPrimaryClip(ClipData.newPlainText("LaundryBLE_Log", text == null ? "" : text));
                    Toast.makeText(MainActivity.this, "Đã copy nhật ký vào clipboard", Toast.LENGTH_SHORT).show();
                }
            });
        }

        @JavascriptInterface
        public void showToast(String msg) {
            if (msg != null && !msg.isEmpty()) {
                runOnUiThread(() -> Toast.makeText(MainActivity.this, msg, Toast.LENGTH_SHORT).show());
            }
        }
    }

    /* ----------------------------------------------------------------------
     * LaundryBleManager.Listener -> JS callbacks (window.AppBridge)
     * ---------------------------------------------------------------------- */
    @Override
    public void onStateChanged(String statusText, boolean connected) {
        String js = "window.AppBridge && window.AppBridge.onBleState("
                + JSONObject.quote(statusText) + "," + connected + ");";
        evalJs(js);
    }

    @Override
    public void onLog(String message, String level) {
        String js = "window.AppBridge && window.AppBridge.onBleLog("
                + JSONObject.quote(message) + "," + JSONObject.quote(level) + ");";
        evalJs(js);
    }

    @Override
    public void onNotifyReceived(String payload) {
        String js = "window.AppBridge && window.AppBridge.onBleNotify("
                + JSONObject.quote(payload) + ");";
        evalJs(js);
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
                requestConnectFlow();
            } else {
                onLog("[BLE] Cần cấp quyền Bluetooth để quét LAUNDRY_BLE.", "fail");
                Toast.makeText(this, "Cần cấp quyền Bluetooth để quét LAUNDRY_BLE", Toast.LENGTH_LONG).show();
            }
        }
    }

    @SuppressWarnings("deprecation")
    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQ_ENABLE_BT) {
            if (bleManager.isBluetoothEnabled()) {
                bleManager.startScanAndConnect();
            } else {
                onLog("[BLE] Bluetooth vẫn đang tắt.", "warn");
            }
        }
    }
}
