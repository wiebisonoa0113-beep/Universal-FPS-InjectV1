# Universal FPS Inject v1.0 (hakuba)

Modul Zygisk terpisah (standalone) untuk membuka batas *frame rate* game tanpa mengubah atau menimpa modul `rog165_spoof`.

## Identitas Modul
- **ID Modul:** `universal_fps_inject`
- **Folder instalasi:** `/data/adb/modules/universal_fps_inject`
- **Library native:** `libuniversalfps.so` (`zygisk/arm64-v8a.so` & `zygisk/armeabi-v7a.so`)
- **Logcat tag:** `UniversalFpsInject`

## Konfigurasi Setelah Flash
Edit `/data/adb/modules/universal_fps_inject/config.conf` atau `target.txt`:
- `TARGET_FPS=120` — Target FPS untuk `ANativeWindow_setFrameRate`
- `SWAP_INTERVAL=0` — `0` melepas batas interval EGL, `1` mengikuti refresh rate panel
- `SPOOF_BUILD=1` — `1` aktifkan spoof `android.os.Build`, `0` nonaktifkan
- `HOOK_EGL=1` — `1` aktifkan PLT hook EGL & NativeWindow
- `WILDCARD=0` — `0` hanya paket di `target.txt`, `1` semua aplikasi user non-sistem/non-keuangan
