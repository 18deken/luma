#!/bin/bash
# The phone app on the emulator (x86_64 with Android's ARM translation): installed, opened, pictured upright,
# turned and upright again; its log (and a crash's tombstone) beside the pictures.
mkdir -p shots
adb wait-for-device; adb shell 'while [ "$(getprop sys.boot_completed)" != 1 ]; do sleep 2; done'
adb root >/dev/null 2>&1; sleep 3; adb wait-for-device; sleep 15
adb shell input keyevent 82 >/dev/null 2>&1   # (the lock screen away)
APK=$(ls apks/luma-movil-*-arm64-v8a.apk | head -1)
# the emulator's ARM translation cannot run Go's start (it reads MIDR_EL1, which a real phone's kernel answers): the
# download engine (libsbdl, Go) is taken out of this copy only, which is signed again with a throwaway key
BT=$(ls -d "$ANDROID_HOME"/build-tools/* | sort -V | tail -1)
cp "$APK" /tmp/cap.apk && zip -q -d /tmp/cap.apk 'lib/*/libsbdl.so' 'META-INF/*' || true
"$BT/zipalign" -f -p 4 /tmp/cap.apk /tmp/cap-a.apk
keytool -genkeypair -keystore /tmp/cap.jks -storepass captura -keypass captura -alias c -keyalg RSA -keysize 2048 -validity 30 -dname CN=captura >/dev/null 2>&1
"$BT/apksigner" sign --ks /tmp/cap.jks --ks-pass pass:captura --key-pass pass:captura --out /tmp/cap-s.apk /tmp/cap-a.apk && APK=/tmp/cap-s.apk
adb install -r -g "$APK" > shots/instalar.txt 2>&1; cat shots/instalar.txt
adb shell am start -W -n app.lumatv.mx/app.lumatv.mx.movil.MainActivity >> shots/instalar.txt 2>&1
sleep 8;  adb exec-out screencap -p > shots/01-inicio.png
sleep 30; adb exec-out screencap -p > shots/02-vertical.png
adb shell settings put system accelerometer_rotation 0; adb shell settings put system user_rotation 1
sleep 12; adb exec-out screencap -p > shots/03-horizontal.png
adb shell settings put system user_rotation 0
sleep 10; adb exec-out screencap -p > shots/04-vertical.png
echo "pid: $(adb shell pidof app.lumatv.mx | tr -d '\r')" >> shots/instalar.txt
adb logcat -d -v time > shots/logcat-todo.txt
grep -iE "lumatv|SDL|libmain|FATAL|AndroidRuntime|DEBUG|crash_dump|ndk_translation|tombstone|Luma" shots/logcat-todo.txt | grep -viE "linkerconfig|WaitForGc" | tail -600 > shots/logcat.txt
rm -f shots/logcat-todo.txt
T=$(adb shell 'ls -t /data/tombstones/ 2>/dev/null | head -1' | tr -d '\r'); [ -n "$T" ] && adb shell "cat /data/tombstones/$T" > shots/tombstone.txt 2>&1
true
