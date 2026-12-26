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
import android.location.LocationManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelUuid;

import androidx.annotation.NonNull;

import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.List;
import java.util.Queue;
import java.util.UUID;

/**
 * Native Android BLE GATT client for ESP32 "LAUNDRY_BLE" peripheral.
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

    private static final int REQUESTED_MTU = 128;
    private static final long SCAN_TIMEOUT_MS = 12000L;
    private static final long WRITE_TIMEOUT_MS = 2500L;
    private static final long MTU_FALLBACK_MS = 1500L;

    public interface Listener {
        void onStateChanged(String statusText, boolean connected);
        void onLog(String message, String level);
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
    private boolean servicesDiscoveryStarted = false;

    private final Runnable scanTimeoutTask = () -> {
        if (isScanning) {
            stopScan();
            postState("Không tìm thấy " + TARGET_DEVICE_NAME, false);
            postLog("[BLE] Hết thời gian quét (12s). Kiểm tra nguồn ESP32 & Bluetooth.", "fail");
        }
    };

    private final Runnable writeTimeoutTask = () -> {
        if (isWriting) {
            isWriting = false;
            postLog("[BLE] Cảnh báo: GATT write timeout, chuyển sang lệnh tiếp theo.", "warn");
            drainTxQueue();
        }
    };

    private final Runnable mtuFallbackTask = () -> {
        BluetoothGatt gatt = bluetoothGatt;
        if (gatt != null && !servicesDiscoveryStarted) {
            servicesDiscoveryStarted = true;
            gatt.discoverServices();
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

    private boolean isLocationEnabledLegacy() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            return true;
        }
        LocationManager lm = (LocationManager) appContext.getSystemService(Context.LOCATION_SERVICE);
        if (lm == null) {
            return true;
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            return lm.isLocationEnabled();
        }
        return lm.isProviderEnabled(LocationManager.GPS_PROVIDER)
                || lm.isProviderEnabled(LocationManager.NETWORK_PROVIDER);
    }

    public void startScanAndConnect() {
        if (!isBluetoothEnabled()) {
            postState("Bluetooth đang tắt", false);
            postLog("[BLE] Vui lòng bật Bluetooth trên điện thoại.", "warn");
            return;
        }
        if (!isLocationEnabledLegacy()) {
            postLog("[BLE] Lưu ý: Android 8–11 cần bật Vị trí (GPS) để quét BLE.", "warn");
        }

        disconnectInternal(false);

        scanner = bluetoothAdapter.getBluetoothLeScanner();
        if (scanner == null) {
            postState("Không hỗ trợ BLE Scanner", false);
            postLog("[BLE] Thiết bị không hỗ trợ Bluetooth LE Scanner.", "fail");
            return;
        }

        isScanning = true;
        postState("Đang quét " + TARGET_DEVICE_NAME + "...", false);
        postLog("[BLE] Đang quét thiết bị " + TARGET_DEVICE_NAME + "...", "sys");

        ScanSettings settings = new ScanSettings.Builder()
                .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
                .build();
        scanner.startScan(null, settings, scanCallback);
        mainHandler.removeCallbacks(scanTimeoutTask);
        mainHandler.postDelayed(scanTimeoutTask, SCAN_TIMEOUT_MS);
    }

    public void disconnect() {
        disconnectInternal(true);
    }

    private void disconnectInternal(boolean notifyDisconnectedState) {
        stopScan();
        mainHandler.removeCallbacks(writeTimeoutTask);
        mainHandler.removeCallbacks(mtuFallbackTask);
        txQueue.clear();
        isWriting = false;
        isReady = false;
        servicesDiscoveryStarted = false;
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
        if (notifyDisconnectedState) {
            postState("Chưa kết nối BLE", false);
        }
    }

    public boolean sendCommand(@NonNull String command) {
        if (!isReady || bluetoothGatt == null || cmdChar == null) {
            return false;
        }
        mainHandler.post(() -> enqueueOnMain(command));
        return true;
    }

    private void enqueueOnMain(@NonNull String command) {
        if (!isReady || bluetoothGatt == null || cmdChar == null) {
            return;
        }
        if (txQueue.size() >= 8) {
            postLog("[BLE] Hàng đợi TX đầy, bỏ qua: " + command, "warn");
            return;
        }
        txQueue.offer(command);
        drainTxQueue();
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
            postLog("[BLE] Lỗi ghi GATT cho lệnh: " + next, "fail");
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

    private boolean isTargetDevice(ScanResult result) {
        BluetoothDevice device = result.getDevice();
        String name = device.getName();
        if ((name == null || name.isEmpty()) && result.getScanRecord() != null) {
            name = result.getScanRecord().getDeviceName();
        }
        if (name != null && TARGET_DEVICE_NAME.equalsIgnoreCase(name.trim())) {
            return true;
        }
        if (result.getScanRecord() != null) {
            List<ParcelUuid> uuids = result.getScanRecord().getServiceUuids();
            if (uuids != null) {
                for (ParcelUuid pu : uuids) {
                    if (pu != null && SERVICE_UUID.equals(pu.getUuid())) {
                        return true;
                    }
                }
            }
        }
        return false;
    }

    private final ScanCallback scanCallback = new ScanCallback() {
        @Override
        public void onScanResult(int callbackType, ScanResult result) {
            if (!isScanning || result == null || result.getDevice() == null) {
                return;
            }
            if (isTargetDevice(result)) {
                BluetoothDevice device = result.getDevice();
                String name = device.getName();
                if (name == null || name.isEmpty()) {
                    name = TARGET_DEVICE_NAME;
                }
                stopScan();
                servicesDiscoveryStarted = false;
                postState("Đang kết nối " + name + "...", false);
                postLog("[BLE] Tìm thấy " + name + " [" + device.getAddress() + "] RSSI=" + result.getRssi(), "sys");
                bluetoothGatt = device.connectGatt(appContext, false, gattCallback, BluetoothDevice.TRANSPORT_LE);
            }
        }

        @Override
        public void onScanFailed(int errorCode) {
            stopScan();
            postState("Lỗi quét BLE (code=" + errorCode + ")", false);
            postLog("[BLE] Quét thất bại (code=" + errorCode + ")", "fail");
        }
    };

    private final BluetoothGattCallback gattCallback = new BluetoothGattCallback() {
        @Override
        public void onConnectionStateChange(BluetoothGatt gatt, int status, int newState) {
            if (status != BluetoothGatt.GATT_SUCCESS) {
                postLog("[BLE] Mất kết nối GATT (status=" + status + ")", "fail");
                mainHandler.post(() -> disconnectInternal(true));
                return;
            }
            if (newState == BluetoothProfile.STATE_CONNECTED) {
                postState("Đang cấu hình GATT...", false);
                postLog("[BLE] Đã kết nối. Đang thương lượng MTU & đọc Service...", "sys");
                mainHandler.post(() -> {
                    servicesDiscoveryStarted = false;
                    boolean mtuRequested = false;
                    try {
                        mtuRequested = gatt.requestMtu(REQUESTED_MTU);
                    } catch (Exception ignored) {
                    }
                    if (mtuRequested) {
                        mainHandler.removeCallbacks(mtuFallbackTask);
                        mainHandler.postDelayed(mtuFallbackTask, MTU_FALLBACK_MS);
                    } else {
                        servicesDiscoveryStarted = true;
                        gatt.discoverServices();
                    }
                });
            } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                postLog("[BLE] Đã ngắt kết nối khỏi " + TARGET_DEVICE_NAME + ".", "sys");
                mainHandler.post(() -> disconnectInternal(true));
            }
        }

        @Override
        public void onMtuChanged(BluetoothGatt gatt, int mtu, int status) {
            mainHandler.post(() -> {
                mainHandler.removeCallbacks(mtuFallbackTask);
                if (!servicesDiscoveryStarted) {
                    servicesDiscoveryStarted = true;
                    gatt.discoverServices();
                }
            });
        }

        @Override
        public void onServicesDiscovered(BluetoothGatt gatt, int status) {
            if (status != BluetoothGatt.GATT_SUCCESS) {
                postLog("[BLE] Đọc GATT Service thất bại: " + status, "fail");
                mainHandler.post(() -> disconnectInternal(true));
                return;
            }

            BluetoothGattService svc = gatt.getService(SERVICE_UUID);
            if (svc == null) {
                postLog("[BLE] Không tìm thấy Service " + SERVICE_UUID, "fail");
                mainHandler.post(() -> disconnectInternal(true));
                return;
            }

            cmdChar = svc.getCharacteristic(CMD_CHAR_UUID);
            statChar = svc.getCharacteristic(STAT_CHAR_UUID);
            if (cmdChar == null || statChar == null) {
                postLog("[BLE] Thiếu Command hoặc Status Characteristic!", "fail");
                mainHandler.post(() -> disconnectInternal(true));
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
                postLog("[BLE] Kết nối thành công — Sẵn sàng điều khiển 2 chiều!", "pass");
            }
        }

        @Override
        public void onDescriptorWrite(BluetoothGatt gatt, BluetoothGattDescriptor descriptor, int status) {
            if (status == BluetoothGatt.GATT_SUCCESS) {
                isReady = true;
                postState("Đã kết nối: " + TARGET_DEVICE_NAME, true);
                postLog("[BLE] Kết nối thành công (" + TARGET_DEVICE_NAME + ") — Đồng bộ 2 chiều đã bật.", "pass");
            } else {
                postLog("[BLE] Bật Notify thất bại (status=" + status + ")", "fail");
                mainHandler.post(() -> disconnectInternal(true));
            }
        }

        @Override
        public void onCharacteristicWrite(BluetoothGatt gatt, BluetoothGattCharacteristic characteristic, int status) {
            mainHandler.post(() -> {
                mainHandler.removeCallbacks(writeTimeoutTask);
                isWriting = false;
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    postLog("[BLE] Ghi lệnh lỗi (status=" + status + ")", "fail");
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

    private void postLog(String msg, String level) {
        mainHandler.post(() -> listener.onLog(msg, level));
    }
}
