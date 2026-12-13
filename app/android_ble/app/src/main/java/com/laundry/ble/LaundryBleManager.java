package com.laundry.ble;

import android.annotation.SuppressLint;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.Context;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;

import androidx.annotation.NonNull;

import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.Queue;
import java.util.UUID;

/**
 * BLE GATT client for ESP32 "LAUNDRY_BLE" peripheral.
 * Matches firmware/mcu1_esp32/main/ble_gatt_svc.c UUIDs and protocol.
 */
@SuppressLint("MissingPermission")
public class LaundryBleManager {

    public static final String TARGET_DEVICE_NAME = "LAUNDRY_BLE";

    public static final UUID SERVICE_UUID =
            UUID.fromString("12340001-1234-1234-1234-123456789abc");
    public static final UUID CMD_CHAR_UUID =
            UUID.fromString("12340002-1234-1234-1234-123456789abc");
    public static final UUID STAT_CHAR_UUID =
            UUID.fromString("12340003-1234-1234-1234-123456789abc");
    private static final UUID CCCD_UUID =
            UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");

    private static final long SCAN_TIMEOUT_MS = 12000L;
    private static final long WRITE_TIMEOUT_MS = 2500L;

    public interface Listener {
        void onStateChanged(String statusText, boolean connected);
        void onLog(String message);
        void onNotifyReceived(String payload);
    }

    private final Context appContext;
    private final Listener listener;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final Queue<String> txQueue = new ArrayDeque<>();

    private BluetoothAdapter bluetoothAdapter;
    private BluetoothLeScanner scanner;
    private volatile BluetoothGatt bluetoothGatt;
    private volatile BluetoothGattCharacteristic cmdChar;
    private volatile BluetoothGattCharacteristic statChar;

    private boolean isScanning = false;
    private volatile boolean isReady = false;
    private boolean isWriting = false;

    private final Runnable scanTimeoutTask = () -> {
        if (isScanning) {
            stopScan();
            postState("Không tìm thấy " + TARGET_DEVICE_NAME, false);
            postLog("[BLE] Hết thời gian quét (12s). Kiểm tra nguồn ESP32 & Bluetooth.");
        }
    };

    private final Runnable writeTimeoutTask = () -> {
        if (isWriting) {
            isWriting = false;
            postLog("[BLE] Cảnh báo: GATT write timeout, chuyển sang lệnh tiếp theo.");
            drainTxQueue();
        }
    };

    public LaundryBleManager(@NonNull Context context, @NonNull Listener listener) {
        this.appContext = context.getApplicationContext();
        this.listener = listener;
        BluetoothManager mgr = (BluetoothManager) appContext.getSystemService(Context.BLUETOOTH_SERVICE);
        if (mgr != null) {
            this.bluetoothAdapter = mgr.getAdapter();
        }
    }

    public boolean isBluetoothEnabled() {
        return bluetoothAdapter != null && bluetoothAdapter.isEnabled();
    }

    public boolean isReady() {
        return isReady;
    }

    public void startScanAndConnect() {
        if (!isBluetoothEnabled()) {
            postState("Bluetooth đang tắt", false);
            postLog("[BLE] Vui lòng bật Bluetooth trên điện thoại.");
            return;
        }

        disconnect();

        scanner = bluetoothAdapter.getBluetoothLeScanner();
        if (scanner == null) {
            postState("Không hỗ trợ BLE Scanner", false);
            return;
        }

        isScanning = true;
        postState("Đang quét " + TARGET_DEVICE_NAME + "...", false);
        postLog("[BLE] Đang quét thiết bị " + TARGET_DEVICE_NAME + "...");

        ScanSettings settings = new ScanSettings.Builder()
                .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
                .build();
        scanner.startScan(null, settings, scanCallback);
        mainHandler.removeCallbacks(scanTimeoutTask);
        mainHandler.postDelayed(scanTimeoutTask, SCAN_TIMEOUT_MS);
    }

    public void disconnect() {
        stopScan();
        mainHandler.removeCallbacks(writeTimeoutTask);
        txQueue.clear();
        isWriting = false;
        isReady = false;
        cmdChar = null;
        statChar = null;

        if (bluetoothGatt != null) {
            try {
                bluetoothGatt.disconnect();
                bluetoothGatt.close();
            } catch (Exception ignored) {
            }
            bluetoothGatt = null;
        }
        postState("Chưa kết nối", false);
    }

    public boolean sendCommand(@NonNull String command) {
        if (!isReady || bluetoothGatt == null || cmdChar == null) {
            return false;
        }
        if (txQueue.size() >= 8) {
            postLog("[BLE] Hàng đợi TX đầy, bỏ qua: " + command);
            return false;
        }
        txQueue.offer(command);
        drainTxQueue();
        return true;
    }

    private void drainTxQueue() {
        if (isWriting || !isReady || bluetoothGatt == null || cmdChar == null) {
            return;
        }
        String next = txQueue.poll();
        if (next == null) {
            return;
        }

        byte[] payload = next.getBytes(StandardCharsets.UTF_8);
        isWriting = true;
        mainHandler.removeCallbacks(writeTimeoutTask);
        mainHandler.postDelayed(writeTimeoutTask, WRITE_TIMEOUT_MS);

        boolean ok;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            int rc = bluetoothGatt.writeCharacteristic(
                    cmdChar, payload, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT);
            ok = (rc == android.bluetooth.BluetoothStatusCodes.SUCCESS);
        } else {
            ok = writeCharLegacy(bluetoothGatt, cmdChar, payload);
        }

        if (!ok) {
            isWriting = false;
            mainHandler.removeCallbacks(writeTimeoutTask);
            postLog("[BLE] Lỗi ghi GATT cho lệnh: " + next);
        }
    }

    @SuppressWarnings("deprecation")
    private boolean writeCharLegacy(BluetoothGatt gatt, BluetoothGattCharacteristic ch, byte[] value) {
        ch.setWriteType(BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT);
        ch.setValue(value);
        return gatt.writeCharacteristic(ch);
    }

    @SuppressWarnings("deprecation")
    private boolean writeDescLegacy(BluetoothGatt gatt, BluetoothGattDescriptor desc, byte[] value) {
        desc.setValue(value);
        return gatt.writeDescriptor(desc);
    }

    private void stopScan() {
        mainHandler.removeCallbacks(scanTimeoutTask);
        if (isScanning && scanner != null && isBluetoothEnabled()) {
            try {
                scanner.stopScan(scanCallback);
            } catch (Exception ignored) {
            }
        }
        isScanning = false;
    }

    private final ScanCallback scanCallback = new ScanCallback() {
        @Override
        public void onScanResult(int callbackType, ScanResult result) {
            if (!isScanning || result == null || result.getDevice() == null) {
                return;
            }
            BluetoothDevice device = result.getDevice();
            String name = device.getName();
            if ((name == null || name.isEmpty()) && result.getScanRecord() != null) {
                name = result.getScanRecord().getDeviceName();
            }
            if (TARGET_DEVICE_NAME.equals(name)) {
                stopScan();
                postState("Đang kết nối tới " + name + " (" + device.getAddress() + ")...", false);
                postLog("[BLE] Tìm thấy " + name + " [" + device.getAddress() + "] RSSI=" + result.getRssi());
                bluetoothGatt = device.connectGatt(appContext, false, gattCallback, BluetoothDevice.TRANSPORT_LE);
            }
        }

        @Override
        public void onScanFailed(int errorCode) {
            stopScan();
            postState("Lỗi quét BLE (code=" + errorCode + ")", false);
            postLog("[BLE] onScanFailed code=" + errorCode);
        }
    };

    private final BluetoothGattCallback gattCallback = new BluetoothGattCallback() {
        @Override
        public void onConnectionStateChange(BluetoothGatt gatt, int status, int newState) {
            if (status != BluetoothGatt.GATT_SUCCESS) {
                postLog("[BLE] Lỗi kết nối GATT status=" + status);
                mainHandler.post(() -> disconnect());
                return;
            }
            if (newState == BluetoothProfile.STATE_CONNECTED) {
                postState("Đã kết nối, đang đọc GATT Service...", false);
                postLog("[BLE] Connected. Discovering services...");
                gatt.discoverServices();
            } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                postLog("[BLE] Đã ngắt kết nối khỏi " + TARGET_DEVICE_NAME);
                mainHandler.post(() -> disconnect());
            }
        }

        @Override
        public void onServicesDiscovered(BluetoothGatt gatt, int status) {
            if (status != BluetoothGatt.GATT_SUCCESS) {
                postLog("[BLE] discoverServices thất bại: " + status);
                mainHandler.post(() -> disconnect());
                return;
            }

            BluetoothGattService svc = gatt.getService(SERVICE_UUID);
            if (svc == null) {
                postLog("[BLE] Không tìm thấy Service " + SERVICE_UUID);
                mainHandler.post(() -> disconnect());
                return;
            }

            cmdChar = svc.getCharacteristic(CMD_CHAR_UUID);
            statChar = svc.getCharacteristic(STAT_CHAR_UUID);
            if (cmdChar == null || statChar == null) {
                postLog("[BLE] Thiếu Command hoặc Status Characteristic!");
                mainHandler.post(() -> disconnect());
                return;
            }

            gatt.setCharacteristicNotification(statChar, true);
            BluetoothGattDescriptor cccd = statChar.getDescriptor(CCCD_UUID);
            if (cccd != null) {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                    gatt.writeDescriptor(cccd, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
                } else {
                    writeDescLegacy(gatt, cccd, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
                }
            } else {
                isReady = true;
                postState("Đã kết nối: " + TARGET_DEVICE_NAME, true);
                postLog("[BLE] Sẵn sàng (không có CCCD).");
            }
        }

        @Override
        public void onDescriptorWrite(BluetoothGatt gatt, BluetoothGattDescriptor descriptor, int status) {
            if (status == BluetoothGatt.GATT_SUCCESS) {
                isReady = true;
                String addr = gatt.getDevice() != null ? gatt.getDevice().getAddress() : "";
                postState("Đã kết nối: " + TARGET_DEVICE_NAME + " (" + addr + ")", true);
                postLog("[BLE] Đã bật Notify trên Status Characteristic. Sẵn sàng 2 chiều!");
            } else {
                postLog("[BLE] Bật Notify thất bại (status=" + status + ")");
                mainHandler.post(() -> disconnect());
            }
        }

        @Override
        public void onCharacteristicWrite(BluetoothGatt gatt, BluetoothGattCharacteristic characteristic, int status) {
            mainHandler.post(() -> {
                mainHandler.removeCallbacks(writeTimeoutTask);
                isWriting = false;
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    postLog("[BLE] Write lỗi status=" + status);
                }
                drainTxQueue();
            });
        }

        @Override
        public void onCharacteristicChanged(@NonNull BluetoothGatt gatt,
                                            @NonNull BluetoothGattCharacteristic characteristic,
                                            @NonNull byte[] value) {
            if (STAT_CHAR_UUID.equals(characteristic.getUuid())) {
                handleNotifyBytes(value);
            }
        }

        @SuppressWarnings("deprecation")
        @Override
        public void onCharacteristicChanged(BluetoothGatt gatt, BluetoothGattCharacteristic characteristic) {
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU
                    && STAT_CHAR_UUID.equals(characteristic.getUuid())) {
                byte[] value = characteristic.getValue();
                if (value != null) {
                    handleNotifyBytes(value);
                }
            }
        }
    };

    private void handleNotifyBytes(byte[] value) {
        String text = new String(value, StandardCharsets.UTF_8).trim();
        mainHandler.post(() -> listener.onNotifyReceived(text));
    }

    private void postState(String text, boolean connected) {
        mainHandler.post(() -> listener.onStateChanged(text, connected));
    }

    private void postLog(String msg) {
        mainHandler.post(() -> listener.onLog(msg));
    }
}
