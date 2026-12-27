#!/system/bin/sh
ui_print "- Installing Universal FPS Inject v1.0 (hakuba)"

if [ ! -d "$MODPATH/zygisk" ]; then
  abort "! Folder zygisk/ tidak ditemukan. Pastikan ZIP berasal dari artifact GitHub Actions."
fi

OLD_MOD="/data/adb/modules/universal_fps_inject"
for f in config.conf target.txt; do
  if [ -f "$OLD_MOD/$f" ]; then
    cp -f "$OLD_MOD/$f" "$MODPATH/$f"
    ui_print "- Mempertahankan $f yang sudah ada"
  fi
done

set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/service.sh" 0 0 0755
set_perm "$MODPATH/uninstall.sh" 0 0 0755
ui_print "- Selesai. Pastikan ZygiskNext/ReZygisk aktif lalu reboot."
