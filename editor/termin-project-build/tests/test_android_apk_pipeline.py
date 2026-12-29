from pathlib import Path
from unittest.mock import Mock

import pytest

from termin.project_build import android_apk_pipeline
from termin.project_build.android_apk_pipeline import build_android_apk
from termin.project_build.android_build import ANDROID_APK_PRODUCT
from termin.project_build.quest_openxr_build import QUEST_OPENXR_APK_PRODUCT

from desktop_runtime_packager_test_support import write_json


def _build(root, product, configuration):
    (root / "dist/apk").mkdir(parents=True)
    (root / "package").mkdir()
    return build_android_apk(
        product=product, configuration=configuration, project_name="Game", application_id="org.example.game",
        termin_root=root, build_script=root / "build-apk", package_dir=root / "package",
        dist_dir=root / "dist", logs_dir=root / "dist/logs", gradle=root / "gradle",
        android_sdk_root=root / "sdk/android", abi="arm64-v8a", platform="android-26",
    )


@pytest.mark.parametrize(
    ("product", "configuration", "variant", "artifact_name"),
    [
        (ANDROID_APK_PRODUCT, "dev", "debug", "Game-debug.apk"),
        (QUEST_OPENXR_APK_PRODUCT, "debug", "debug", "Game-quest-openxr-debug.apk"),
        (ANDROID_APK_PRODUCT, "release", "release", "Game-release.apk"),
        (QUEST_OPENXR_APK_PRODUCT, "release", "release", "Game-quest-openxr-release.apk"),
    ],
    ids=["dev", "quest-debug", "release", "quest-release"],
)
def test_build_android_apk_maps_configuration_and_uses_gradle_metadata(
    tmp_path, monkeypatch, product, configuration, variant, artifact_name,
):
    for name in android_apk_pipeline.ANDROID_RELEASE_SIGNING_ENV:
        monkeypatch.delenv(name, raising=False)
    if configuration == "release":
        keystore = tmp_path / "release.keystore"
        keystore.touch()
        monkeypatch.setenv("TERMIN_ANDROID_SIGNING_KEYSTORE", str(keystore))
        monkeypatch.setenv("TERMIN_ANDROID_SIGNING_KEY_ALIAS", "termin")
        monkeypatch.setenv("TERMIN_ANDROID_SIGNING_STORE_PASSWORD", "store-secret")
        monkeypatch.setenv("TERMIN_ANDROID_SIGNING_KEY_PASSWORD", "key-secret")

    def fake_gradle(*, cmd, **kwargs):
        assert cmd[cmd.index("--variant") + 1] == variant
        output = tmp_path / "build" / product.gradle_build_dir / "app/outputs/apk" / variant
        output.mkdir(parents=True)
        (output / "other.apk").write_bytes(b"unrelated")
        apk = output / "from-gradle.apk"
        apk.write_bytes(b"selected")
        write_json(output / "output-metadata.json", {
            "applicationId": "org.example.game", "elements": [{"outputFile": apk.name}],
        })

    monkeypatch.setattr(android_apk_pipeline, "_run_logged_process", fake_gradle)
    result = _build(tmp_path, product, configuration)
    assert result.variant.task == ("assembleDebug" if variant == "debug" else "assembleRelease")
    assert result.apk_path == tmp_path / "dist/apk" / artifact_name
    assert result.apk_path.read_bytes() == b"selected"


def test_release_build_fails_before_launch_when_signing_is_missing(tmp_path, monkeypatch):
    for name in android_apk_pipeline.ANDROID_RELEASE_SIGNING_ENV:
        monkeypatch.delenv(name, raising=False)
    launch = Mock()
    monkeypatch.setattr(android_apk_pipeline, "_run_logged_process", launch)
    with pytest.raises(RuntimeError, match="release builds require signing configuration"):
        _build(tmp_path, ANDROID_APK_PRODUCT, "release")
    launch.assert_not_called()


def test_powershell_build_script_uses_explicit_host(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    wrapper = tmp_path / "scripts/build/android-apk.ps1"
    monkeypatch.setattr(
        android_apk_pipeline.shutil,
        "which",
        lambda name: "C:/Program Files/PowerShell/7/pwsh.exe" if name == "pwsh" else None,
    )

    assert android_apk_pipeline._build_script_command(wrapper) == [
        "C:/Program Files/PowerShell/7/pwsh.exe",
        "-NoProfile",
        "-File",
        str(wrapper),
    ]


def test_gradle_metadata_rejects_wrong_application_id(
    tmp_path: Path,
) -> None:
    output_dir = tmp_path / "build/android-gradle/app/outputs/apk/debug"
    output_dir.mkdir(parents=True)
    (output_dir / "game.apk").write_bytes(b"apk")
    write_json(output_dir / "output-metadata.json", {
        "applicationId": "org.example.wrong", "elements": [{"outputFile": "game.apk"}],
    })

    with pytest.raises(RuntimeError, match="applicationId mismatch"):
        android_apk_pipeline.discover_gradle_apk(
            termin_root=tmp_path,
            product=ANDROID_APK_PRODUCT,
            variant=android_apk_pipeline.resolve_android_gradle_variant("debug"),
            expected_application_id="org.example.game",
        )


def test_quest_launch_uses_exact_application_identity(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    from termin.project_build import android_deploy, quest_openxr_build

    adb = tmp_path / "adb"
    commands: list[list[str]] = []
    monkeypatch.setattr(android_deploy, "resolve_adb", lambda _adb: adb)

    def fake_run_deploy_command(cmd, _log_path, _log_callback):
        commands.append(cmd)
        return android_deploy.AndroidDeployResult(cmd, None, "")

    monkeypatch.setattr(
        android_deploy,
        "run_deploy_command",
        fake_run_deploy_command,
    )

    results = quest_openxr_build.launch_quest_openxr_app("com.example.quest")

    assert len(results) == 2
    assert commands[-1] == [str(adb), "shell", "monkey", "-p", "com.example.quest", "1"]
