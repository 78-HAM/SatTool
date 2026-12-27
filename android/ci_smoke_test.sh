#!/usr/bin/env bash
set -Eeuo pipefail
apk=$1
adb install -r -g "$apk"
adb logcat -c
adb shell am start -W -n org.satdump.SatDump/com.altillimity.satdump.MainActivity
for attempt in $(seq 1 12); do
    sleep 5
    if ! adb shell pidof org.satdump.SatDump > /dev/null; then
        adb logcat -d > android-startup.log
        cat android-startup.log
        echo 'SatDump exited during the Android startup test' >&2
        exit 1
    fi
done
adb logcat -d > android-startup.log
if grep -E 'FATAL EXCEPTION|Fatal signal|UnsatisfiedLinkError|dlopen failed' android-startup.log; then
    exit 1
fi
adb shell am force-stop org.satdump.SatDump
echo 'PASS: Android APK installed and stayed running for 60 seconds'
