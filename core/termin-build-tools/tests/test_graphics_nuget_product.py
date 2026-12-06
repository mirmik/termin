from __future__ import annotations

import json
import os
from pathlib import Path
import shutil
import subprocess
from xml.etree import ElementTree
import zipfile

import pytest

from termin_build.graphics_nuget_product import (
    GraphicsNugetProductError,
    PACKAGE_OUTPUT_TARGETS,
    PRODUCT_MANIFEST,
    _validate_nuspec,
    build_product,
    load_lock,
    validate_candidate,
)
from termin_build.versioning import public_version


REPO_ROOT = Path(__file__).resolve().parents[3]
SOURCE_REVISION = "1" * 40
VERSION = public_version()
PLOT_D3D11_RUNTIME_LIBRARIES = (
    "tcplot.dll",
    "termin.dll",
    "termin_base.dll",
    "termin_graphics_binding_policy.dll",
    "termin_graphics.dll",
    "termin_graphics2.dll",
    "termin_inspect.dll",
    "termin_materials.dll",
    "termin_mesh.dll",
    "termin_render_core.dll",
    "termin_visual_scene.dll",
    "termin_nodegraph_core.dll",
    "termin_nodegraph_ui.dll",
    "termin_gui_native.dll",
    "termin_gui_native_document_renderer.dll",
)


def _write_file(root: Path, relative: Path | str, payload: bytes = b"payload") -> Path:
    path = root / relative
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(payload)
    return path


def _synthetic_sdk(tmp_path: Path) -> Path:
    sdk_prefix = tmp_path / "sdk-graphics"
    lock = load_lock(REPO_ROOT)
    _write_file(sdk_prefix, lock.runtime_assembly, b"managed-runtime")
    for tfm, source in lock.wpf_assemblies.items():
        _write_file(sdk_prefix, source, tfm.encode("ascii"))
    for name in lock.required_native_libraries:
        _write_file(sdk_prefix, lock.native_runtime_root / name, name.encode("ascii"))
    _write_file(
        sdk_prefix,
        lock.native_runtime_root / "vcruntime140.dll",
        b"Microsoft runtime",
    )
    for relative in lock.required_resources:
        _write_file(sdk_prefix, lock.resource_root / relative, relative.as_posix().encode())
    _write_file(
        sdk_prefix,
        lock.resource_root / "shaders/d3d11/extra.ps.cso",
        b"extra shader",
    )
    return sdk_prefix


def _build(tmp_path: Path, name: str = "candidate") -> Path:
    sdk_prefix = _synthetic_sdk(tmp_path)
    return build_product(
        REPO_ROOT,
        sdk_prefix,
        tmp_path / name,
        source_revision=SOURCE_REVISION,
        source_dirty=False,
    )


def test_lock_matches_plot_d3d11_runtime_closure() -> None:
    lock = load_lock(REPO_ROOT)

    assert lock.required_native_libraries == PLOT_D3D11_RUNTIME_LIBRARIES
    assert not (
        {name.casefold() for name in lock.required_native_libraries}
        & {name.casefold() for name in lock.forbidden_native_libraries}
    )


def test_builds_single_package_candidate_with_exact_metadata(tmp_path: Path) -> None:
    candidate = _build(tmp_path)
    manifest = validate_candidate(REPO_ROOT, candidate)

    assert manifest["version"] == VERSION
    assert manifest["platform"] == "windows-x64"
    assert manifest["runtime_identifier"] == "win-x64"
    assert manifest["target_framework"] == "net8.0-windows7.0"
    assert manifest["csharp_profile"] == "plot-d3d11"
    assert manifest["source"] == {
        "repository": "https://github.com/mirmik/termin.git",
        "revision": SOURCE_REVISION,
        "dirty": False,
    }
    packages = {package["id"]: package for package in manifest["packages"]}
    assert set(packages) == {"Termin.Graphics"}
    assert packages["Termin.Graphics"]["dependencies"] == []

    runtime_package = candidate / packages["Termin.Graphics"]["filename"]
    with zipfile.ZipFile(runtime_package) as archive:
        names = set(archive.namelist())
        assert "lib/netstandard2.1/Termin.Native.dll" in names
        for tfm in ("netcoreapp3.1", "net8.0-windows7.0"):
            assert archive.read(f"wpf/{tfm}/Termin.Wpf.dll") == tfm.encode("ascii")
        assert {
            f"runtimes/win-x64/native/{name}"
            for name in PLOT_D3D11_RUNTIME_LIBRARIES
        } <= names
        assert "share/termin/builtin_shaders/engine-shader-catalog.json" in names
        assert "licenses/Termin/LICENSE" in names
        assert "licenses/Clipper2/LICENSE" in names
        assert "README.md" in names
        targets_name = (
            "buildTransitive/netstandard2.1/Termin.Graphics.targets"
        )
        targets = archive.read(targets_name).decode("utf-8")
        root = ElementTree.fromstring(targets)
        package_import = root.find(".//{*}Import")
        assert package_import is not None
        assert package_import.attrib["Project"] == PACKAGE_OUTPUT_TARGETS.name
        assert archive.read(f"buildTransitive/netstandard2.1/{PACKAGE_OUTPUT_TARGETS.name}") == (
            REPO_ROOT / PACKAGE_OUTPUT_TARGETS
        ).read_bytes()
        content = root.find(".//{*}Content")
        assert content is not None
        assert content.attrib["Link"] == r"share\termin\%(RecursiveDir)%(Filename)%(Extension)"
        assert content.attrib["CopyToOutputDirectory"] == "PreserveNewest"
        assert content.attrib["CopyToPublishDirectory"] == "PreserveNewest"
        nuspec = archive.read("Termin.Graphics.nuspec").decode("utf-8")
        assert "<id>Termin.Graphics</id>" in nuspec
        assert f"<version>{VERSION}</version>" in nuspec
        assert '<license type="file">licenses/Termin/LICENSE</license>' in nuspec
        assert "<licenseUrl>https://aka.ms/deprecateLicenseUrl</licenseUrl>" in nuspec
        assert "<readme>README.md</readme>" in nuspec
        assert f'commit="{SOURCE_REVISION}"' in nuspec
        assert "{{TERMIN_VERSION}}" not in archive.read("README.md").decode("utf-8")

def test_candidate_bytes_are_deterministic(tmp_path: Path) -> None:
    sdk_prefix = _synthetic_sdk(tmp_path)
    first = build_product(
        REPO_ROOT,
        sdk_prefix,
        tmp_path / "first",
        source_revision=SOURCE_REVISION,
        source_dirty=False,
    )
    second = build_product(
        REPO_ROOT,
        sdk_prefix,
        tmp_path / "second",
        source_revision=SOURCE_REVISION,
        source_dirty=False,
    )

    first_files = {path.name: path.read_bytes() for path in first.iterdir()}
    second_files = {path.name: path.read_bytes() for path in second.iterdir()}
    assert first_files == second_files


def test_extensionless_licenses_have_package_content_types(tmp_path: Path) -> None:
    candidate = _build(tmp_path)
    manifest = validate_candidate(REPO_ROOT, candidate)
    for package in manifest["packages"]:
        with zipfile.ZipFile(candidate / package["filename"]) as archive:
            content_types = ElementTree.fromstring(archive.read("[Content_Types].xml"))
            overrides = {
                element.get("PartName"): element.get("ContentType")
                for element in content_types.findall(
                    "{http://schemas.openxmlformats.org/package/2006/content-types}Override"
                )
            }
            for name in archive.namelist():
                if not Path(name).suffix:
                    assert overrides["/" + name] == "application/octet"


def test_rejects_license_without_package_content_type(tmp_path: Path) -> None:
    candidate = _build(tmp_path)
    manifest = validate_candidate(REPO_ROOT, candidate)
    package = candidate / manifest["packages"][0]["filename"]
    with zipfile.ZipFile(package) as archive:
        payloads = {name: archive.read(name) for name in archive.namelist()}
    content_types = ElementTree.fromstring(payloads["[Content_Types].xml"])
    for element in list(content_types):
        if element.get("PartName") == "/licenses/Termin/LICENSE":
            content_types.remove(element)
    payloads["[Content_Types].xml"] = ElementTree.tostring(content_types)
    with zipfile.ZipFile(package, "w") as archive:
        for name, payload in payloads.items():
            archive.writestr(name, payload)
    with pytest.raises(GraphicsNugetProductError, match="without content types: licenses/Termin/LICENSE"):
        _validate_nuspec(
            package, package_id="Termin.Graphics", version=VERSION, dependency=None,
            target_frameworks=("netstandard2.1",),
        )


@pytest.mark.parametrize("license_url", [None, "https://example.test/license"])
def test_rejects_missing_or_wrong_file_license_compatibility_url(
    tmp_path: Path, license_url: str | None,
) -> None:
    candidate = _build(tmp_path)
    manifest = validate_candidate(REPO_ROOT, candidate)
    package = candidate / manifest["packages"][0]["filename"]
    with zipfile.ZipFile(package) as archive:
        payloads = {name: archive.read(name) for name in archive.namelist()}
    root = ElementTree.fromstring(payloads["Termin.Graphics.nuspec"])
    namespace = "{http://schemas.microsoft.com/packaging/2013/05/nuspec.xsd}"
    metadata = root.find(namespace + "metadata")
    assert metadata is not None
    element = metadata.find(namespace + "licenseUrl")
    assert element is not None
    if license_url is None:
        metadata.remove(element)
    else:
        element.text = license_url
    payloads["Termin.Graphics.nuspec"] = ElementTree.tostring(root)
    with zipfile.ZipFile(package, "w") as archive:
        for name, payload in payloads.items():
            archive.writestr(name, payload)
    with pytest.raises(GraphicsNugetProductError, match="compatibility licenseUrl"):
        _validate_nuspec(
            package, package_id="Termin.Graphics", version=VERSION, dependency=None,
            target_frameworks=("netstandard2.1",),
        )


@pytest.mark.skipif(shutil.which("dotnet") is None, reason="dotnet is not installed")
@pytest.mark.parametrize("tfm,wpf_tfm", [
    ("netstandard2.1", None),
    ("net8.0-windows7.0", None),
    ("netcoreapp3.1", "netcoreapp3.1"),
    ("net8.0-windows7.0", "net8.0-windows7.0"),
])
def test_dotnet_selects_managed_assets_for_each_framework(
    tmp_path: Path, tfm: str, wpf_tfm: str | None,
) -> None:
    project = tmp_path / "consumer" / "Consumer.csproj"
    project.parent.mkdir()
    project.write_text(
        f"""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>{tfm}</TargetFramework>
    <UseWPF>{str(wpf_tfm is not None).lower()}</UseWPF>
    <EnableWindowsTargeting>true</EnableWindowsTargeting>
    <DisableImplicitFrameworkReferences>true</DisableImplicitFrameworkReferences>
  </PropertyGroup>
  <ItemGroup>
    <PackageReference Include="Termin.Graphics" Version="[{VERSION}]" />
  </ItemGroup>
</Project>
""",
        encoding="utf-8",
    )
    packages = tmp_path / "packages"
    environment = {
        **os.environ,
        "DOTNET_CLI_HOME": str(tmp_path / "dotnet-home"),
        "DOTNET_NOLOGO": "1",
        "DOTNET_SKIP_FIRST_TIME_EXPERIENCE": "1",
        "DOTNET_CLI_TELEMETRY_OPTOUT": "1",
        "NUGET_PACKAGES": str(packages),
    }

    if wpf_tfm is not None:
        # Ask the SDK selected for this project before importing WPF targets.
        sdk_query = subprocess.run(
            [
                "dotnet", "msbuild", str(project), "-nologo",
                "-p:UseWPF=false", "-getProperty:MSBuildSDKsPath",
            ],
            text=True,
            capture_output=True,
            env=environment,
            check=False,
        )
        assert sdk_query.returncode == 0, sdk_query.stdout + sdk_query.stderr
        sdk_path = Path(sdk_query.stdout.strip())
        assert sdk_path.is_absolute() and sdk_path.is_dir(), sdk_query.stdout
        wpf_targets = (
            sdk_path / "Microsoft.NET.Sdk.WindowsDesktop" / "targets"
            / "Microsoft.NET.Sdk.WindowsDesktop.targets"
        )
        if not wpf_targets.is_file():
            pytest.skip(f"WindowsDesktop targets are missing from the selected .NET SDK ({sdk_path})")

    candidate = _build(tmp_path)
    result = subprocess.run(
        [
            "dotnet",
            "restore",
            str(project),
            "--source",
            str(candidate),
            "--packages",
            str(packages),
            "--no-cache",
        ],
        text=True,
        capture_output=True,
        env=environment,
        check=False,
    )

    assert result.returncode == 0, result.stdout + result.stderr
    assets = json.loads(
        (project.parent / "obj/project.assets.json").read_text(encoding="utf-8")
    )
    (packages_by_name,) = assets["targets"].values()
    assert set(packages_by_name) == {f"Termin.Graphics/{VERSION}"}
    runtime = packages_by_name[f"Termin.Graphics/{VERSION}"]
    assert set(runtime["compile"]) == {"lib/netstandard2.1/Termin.Native.dll"}
    assert "buildTransitive/netstandard2.1/Termin.Graphics.targets" in runtime["build"]
    assert "runtimes/win-x64/native/termin_graphics2.dll" in runtime["runtimeTargets"]
    result = subprocess.run(
        ["dotnet", "msbuild", str(project), "-getItem:Reference"],
        text=True, capture_output=True, env=environment, check=False,
    )
    assert result.returncode == 0, result.stdout + result.stderr
    references = json.loads(result.stdout)["Items"]["Reference"]
    wpf_references = [item for item in references if Path(item["Identity"]).name == "Termin.Wpf.dll"]
    if wpf_tfm is None:
        assert not wpf_references
    else:
        (wpf_reference,) = wpf_references
        expected = packages / "termin.graphics" / VERSION / "wpf" / wpf_tfm / "Termin.Wpf.dll"
        assert Path(wpf_reference["FullPath"]).resolve() == expected.resolve()


def test_rejects_missing_required_native_library(tmp_path: Path) -> None:
    sdk_prefix = _synthetic_sdk(tmp_path)
    lock = load_lock(REPO_ROOT)
    (sdk_prefix / lock.native_runtime_root / "termin_graphics2.dll").unlink()

    with pytest.raises(
        GraphicsNugetProductError,
        match="missing required libraries: termin_graphics2.dll",
    ):
        build_product(
            REPO_ROOT,
            sdk_prefix,
            tmp_path / "candidate",
            source_revision=SOURCE_REVISION,
            source_dirty=False,
        )


def test_rejects_full_profile_native_library(tmp_path: Path) -> None:
    sdk_prefix = _synthetic_sdk(tmp_path)
    lock = load_lock(REPO_ROOT)
    _write_file(
        sdk_prefix,
        lock.native_runtime_root / "termin_engine.dll",
        b"forbidden full profile",
    )

    with pytest.raises(
        GraphicsNugetProductError,
        match="libraries from the full C# profile: termin_engine.dll",
    ):
        build_product(
            REPO_ROOT,
            sdk_prefix,
            tmp_path / "candidate",
            source_revision=SOURCE_REVISION,
            source_dirty=False,
        )


def test_rejects_resource_symlink(tmp_path: Path) -> None:
    sdk_prefix = _synthetic_sdk(tmp_path)
    lock = load_lock(REPO_ROOT)
    target = _write_file(tmp_path, "external-shader.cso", b"outside")
    link = sdk_prefix / lock.resource_root / "shaders/d3d11/symlink.cso"
    link.symlink_to(target)

    with pytest.raises(GraphicsNugetProductError, match="contains a symlink"):
        build_product(
            REPO_ROOT,
            sdk_prefix,
            tmp_path / "candidate",
            source_revision=SOURCE_REVISION,
            source_dirty=False,
        )


def test_candidate_validation_rejects_archive_mutation(tmp_path: Path) -> None:
    candidate = _build(tmp_path)
    manifest = json.loads((candidate / PRODUCT_MANIFEST).read_text(encoding="utf-8"))
    package = candidate / manifest["packages"][0]["filename"]
    with package.open("ab") as stream:
        stream.write(b"mutation")

    with pytest.raises(GraphicsNugetProductError, match="package hash mismatch"):
        validate_candidate(REPO_ROOT, candidate)


def test_candidate_validation_rejects_manifest_contract_mutation(
    tmp_path: Path,
) -> None:
    candidate = _build(tmp_path)
    manifest_path = candidate / PRODUCT_MANIFEST
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    manifest["packages"][0]["id"] = "Termin.NotGraphics"
    manifest_path.write_text(
        json.dumps(manifest, indent=2, sort_keys=True) + "\n",
        encoding="utf-8",
    )

    with pytest.raises(GraphicsNugetProductError, match="package identity mismatch"):
        validate_candidate(REPO_ROOT, candidate)
