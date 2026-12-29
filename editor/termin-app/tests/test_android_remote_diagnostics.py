import os
from pathlib import Path
import re
import subprocess
from xml.etree import ElementTree

import pytest


ROOT = Path(__file__).resolve().parents[3]
ANDROID = ROOT / "platform/termin-android"
OPENXR = ROOT / "platform/termin-openxr"
DEFAULT_ACTIVITY = "org.termin.android/org.termin.android.TerminActivity"


def test_diagnostics_permission_does_not_force_debuggable_builds():
    android = "{http://schemas.android.com/apk/res/android}"
    for project in (ANDROID, OPENXR):
        manifest = ElementTree.parse(project / "platform/app/src/main/AndroidManifest.xml")
        assert manifest.find("application").get(android + "debuggable") != "true", project
        permissions = {entry.get(android + "name") for entry in manifest.findall("uses-permission")}
        assert "android.permission.INTERNET" in permissions, project


def test_remote_intents_require_debuggable_apk_and_keep_tokens_out_of_logs():
    # The APK entry points run outside the host SDK. Check their Intent keys against the adb helpers.
    java = ANDROID / "platform/app/src/main/java/org/termin/android/TerminActivity.java"
    native = OPENXR / "platform/app/src/main/cpp/termin_openxr_native_activity.cpp"
    activity = " ".join(java.read_text(encoding="utf-8").split())
    quest = " ".join(native.read_text(encoding="utf-8").split())
    assert "ApplicationInfo.FLAG_DEBUGGABLE" in activity
    for service, port, request in (
        ("profiler", 46051, "remoteRequested"),
        ("framegraph", 46052, "remoteFramegraphRequested"),
    ):
        assert f'getBooleanExtra("termin.{service}.remote", false)' in activity
        assert f'getIntExtra("termin.{service}.port", {port})' in activity
        assert f'getStringExtra("termin.{service}.token")' in activity
        name = service.capitalize()
        assert f"enableRemote{name} = debuggable && {request}" in activity
        assert f"!remote{name}Token.isEmpty()" in activity
    for key in ("remote", "port", "token"):
        assert f'"termin.profiler.{key}"' in quest
    assert "application_flag_debuggable = 0x2" in quest
    assert "requested && debuggable && valid_port && !config.token.empty()" in quest

    log_call = re.compile(r"\b(?:Log\.\w+|(?:__android_log|android_log|tc_log)_\w+)\s*\([^;]*;")
    token = re.compile(
        r"remote(?:Profiler|Framegraph)Token|remote_(?:profiler|framegraph)_token|\.token\b|authentication_token"
    )
    for source in (activity, quest, (ANDROID / "src/bootstrap.cpp").read_text(encoding="utf-8")):
        for call in log_call.findall(source):
            assert not token.search(call), call


@pytest.mark.skipif(os.name == "nt", reason="POSIX Android diagnostic shell helpers")
@pytest.mark.parametrize(("helper", "service", "port", "activity", "options"), [
    ("android-profiler-forward", "profiler", 46051, DEFAULT_ACTIVITY, []),
    ("android-framegraph-forward", "framegraph", 46052, DEFAULT_ACTIVITY, []),
    ("android-diagnostics-forward", "profiler", 46051, "org.example.openxr/android.app.NativeActivity",
     ["--service", "profiler", "--package", "org.example.openxr", "--activity", "android.app.NativeActivity"]),
])
def test_forward_launches_requested_diagnostics(tmp_path, helper, service, port, activity, options):
    adb = tmp_path / "adb"
    adb.write_text('#!/bin/sh\necho "$*" >> "$0.calls"\n', encoding="utf-8")
    adb.chmod(0o755)
    result = subprocess.run(
        [ROOT / "scripts" / helper, "--serial", "device-1", "--token", "launch-secret", *options],
        env={**os.environ, "PATH": f"{tmp_path}:{os.environ['PATH']}"},
        check=True, capture_output=True, text=True,
    )
    calls = (tmp_path / "adb.calls").read_text(encoding="utf-8").splitlines()
    assert f"-s device-1 forward tcp:{port} tcp:{port}" in calls
    launch, = (line for line in calls if line.startswith("-s device-1 shell am start "))
    assert f"-n {activity}" in launch
    assert f"--ez termin.{service}.remote true" in launch
    assert f"--ei termin.{service}.port {port}" in launch
    assert f"--es termin.{service}.token launch-secret" in launch
    assert "127.0.0.1" in result.stdout and f"editor port: {port}" in " ".join(result.stdout.split())
