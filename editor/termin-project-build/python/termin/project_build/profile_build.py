"""CLI and target dispatch for typed Termin product build profiles."""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path
from typing import Any, Sequence

from termin.project.prepare_resources import ResourcePreparationError, prepare_project_resources
from termin.project_build.android_build import build_android_project
from termin.project_build.capability_reports import (
    ToolchainCapabilityReport,
    inspect_profile_capabilities,
    inspect_request_capabilities,
)
from termin.project_build.desktop_build import build_desktop_project
from termin.project_build.pipeline import ProjectBuildPipelineError
from termin.project_build.profile_requests import (
    ProfileBuildRequest,
    ToolchainContext,
    compile_profile_build_request,
    validate_resolved_profile_request,
)
from termin.project_build.profiles import (
    BuildProfile,
    BuildProfileStore,
    ProfileBuildError,
    load_build_profile,
)
from termin.project_build.quest_openxr_build import build_quest_openxr_project
from termin.project_build.toolchains import create_local_toolchain_context


SUPPORTED_TARGETS = ("android", "desktop", "quest_openxr")
SUPPORTED_SHADER_TARGETS = ("vulkan", "opengl", "opengl330", "webgl2", "d3d11", "webgpu")


def main(argv: Sequence[str] | None = None) -> int:
    parser = _create_parser()
    args = parser.parse_args(argv)

    try:
        if args.command == "build":
            return build_profile_from_args(args)
        if args.command == "profiles":
            return list_profiles_from_args(args)
        if args.command == "profile":
            return show_profile_from_args(args)
        if args.command == "resolve":
            return resolve_profile_from_args(args)
        if args.command == "capabilities":
            return capabilities_from_args(args)
        if args.command == "desktop":
            return _build_desktop_from_args(args)
    except (ProfileBuildError, ResourcePreparationError) as exc:
        print(f"termin profile build: {exc}", file=sys.stderr)
        return exc.exit_code

    return 1


def build_profile_from_args(args: argparse.Namespace) -> int:
    profile = load_build_profile(
        project_root=args.project_root,
        profiles_path=args.profiles_path,
        profile_name=args.profile,
    )
    if args.target is not None and args.target != profile.target_kind:
        raise ProfileBuildError(
            f"profile '{profile.name}' target mismatch: C++ launcher selected "
            f"'{args.target}', profile file contains '{profile.target_kind}'"
        )
    report = inspect_profile_capabilities(
        profile,
        invocation_overrides=_toolchain_context_from_args(args),
    )
    request = compile_profile_build_request(profile, report.context)
    if args.dry_run:
        _print_request_summary(request)
        _print_capability_report(report)
        print("Dry run: build execution skipped.")
        return 0
    # Validation already preflights project files, before the target pipeline.
    prepare_project_resources(request.context.project_root)
    validate_resolved_profile_request(request)
    _raise_for_capability_errors(report)
    return execute_profile_build_request(request)


def list_profiles_from_args(args: argparse.Namespace) -> int:
    store = BuildProfileStore.load(args.project_root, args.profiles_path)
    print(f"Project: {store.project_root}")
    print(f"Profiles: {store.path}")
    names = store.profile_names()
    if not names:
        print("No build profiles defined.")
        return 0
    for name in names:
        print(f"{name} ({store.get_profile(name).target_kind})")
    return 0


def show_profile_from_args(args: argparse.Namespace) -> int:
    profile = load_build_profile(args.project_root, args.profiles_path, args.profile)
    request = compile_profile_build_request(profile)
    _print_request_summary(request)
    return 0


def resolve_profile_from_args(args: argparse.Namespace) -> int:
    profile = load_build_profile(args.project_root, args.profiles_path, args.profile)
    request = compile_profile_build_request(profile)
    destination = args.request_output.resolve()
    destination.parent.mkdir(parents=True, exist_ok=True)
    temporary = destination.with_name(f".{destination.name}.tmp")
    try:
        temporary.write_text(
            json.dumps(_request_summary(request), indent=2, sort_keys=True) + "\n",
            encoding="utf-8",
        )
        os.replace(temporary, destination)
    except OSError as exc:
        temporary.unlink(missing_ok=True)
        raise ProfileBuildError(f"failed to write resolved profile request {destination}: {exc}") from exc
    return 0


def capabilities_from_args(args: argparse.Namespace) -> int:
    profile = load_build_profile(args.project_root, args.profiles_path, args.profile)
    report = inspect_profile_capabilities(
        profile,
        invocation_overrides=_toolchain_context_from_args(args),
    )
    if args.json:
        print(json.dumps(report.to_dict(), indent=2, sort_keys=True))
    else:
        _print_capability_report(report)
    return 0 if report.buildable else 2


def normalize_profile_build_request(
    profile: BuildProfile,
    shader_compiler: Path | None = None,
    toolchain: ToolchainContext | None = None,
) -> ProfileBuildRequest:
    """Compatibility name for the canonical pure profile request compiler."""

    if shader_compiler is not None and toolchain is not None:
        raise ValueError("pass either shader_compiler or toolchain, not both")
    local = toolchain or ToolchainContext(shader_compiler=shader_compiler)
    return compile_profile_build_request(profile, local)


def build_profile(
    profile: BuildProfile,
    shader_compiler: Path | None = None,
    toolchain: ToolchainContext | None = None,
) -> int:
    if shader_compiler is not None and toolchain is not None:
        raise ValueError("pass either shader_compiler or toolchain, not both")
    invocation = toolchain or ToolchainContext(shader_compiler=shader_compiler)
    request = resolve_profile_build_request(profile, toolchain=invocation)
    return execute_profile_build_request(request)


def resolve_profile_build_request(
    profile: BuildProfile,
    *,
    user_settings: ToolchainContext | None = None,
    toolchain: ToolchainContext | None = None,
) -> ProfileBuildRequest:
    """Resolve and validate the exact request used by every profile frontend."""

    local = create_local_toolchain_context(
        user_settings=user_settings,
        invocation_overrides=toolchain or ToolchainContext(),
    )
    request = compile_profile_build_request(profile, local)
    validate_resolved_profile_request(request)
    _raise_for_capability_errors(inspect_request_capabilities(request))
    return request


def build_profile_result(
    profile: BuildProfile,
    *,
    user_settings: ToolchainContext | None = None,
    toolchain: ToolchainContext | None = None,
    log_callback=None,
    use_editor_resources: bool = False,
) -> Any:
    """Build one profile and return its target result to interactive frontends."""

    request = resolve_profile_build_request(
        profile,
        user_settings=user_settings,
        toolchain=toolchain,
    )
    return execute_profile_build_request_result(
        request, log_callback=log_callback, use_editor_resources=use_editor_resources,
    )


def execute_profile_build_request(request: ProfileBuildRequest) -> int:
    try:
        result = execute_profile_build_request_result(request)
        if request.target == "desktop":
            _print_desktop_result(result)
            return _exit_code_for_diagnostics(result.diagnostics)
        if request.target == "android":
            _print_android_result(result)
            return _exit_code_for_diagnostics(result.diagnostics)
        if request.target == "quest_openxr":
            _print_quest_openxr_result(result)
            return _exit_code_for_diagnostics(result.diagnostics)
    except ProjectBuildPipelineError as exc:
        _print_diagnostics(exc.diagnostics)
        return 1

    raise AssertionError(f"Unhandled typed build request target: {request.target}")


def execute_profile_build_request_result(
    request: ProfileBuildRequest,
    *,
    log_callback=None,
    use_editor_resources: bool = False,
) -> Any:
    """Execute a validated request and preserve the target-specific result."""

    if request.target == "desktop":
        return build_desktop_project(
            use_editor_resources=use_editor_resources,
            project_root=request.context.project_root,
            entry_scene=request.context.entry_scene,
            scenes=request.scenes,
            output_dir=request.context.dist_dir,
            shader_compiler=request.shader_compiler,
            fxc=request.fxc,
            default_shader_language=request.default_shader_language,
            shader_targets=request.runtime_backends,
            sdk_root=request.sdk_root,
            target_os=request.target_os,
            target_arch=request.target_arch,
            configuration=request.context.configuration,
            resource_policy=request.context.resource_policy,
            python_package_policy=request.python_package_policy,
            python_requirements=request.python_requirements,
            modules=request.modules,
            resource_includes=request.resource_includes,
        )
    if request.target == "android":
        if request.abi is None or request.platform is None:
            raise AssertionError("typed Android request must contain ABI and NDK platform")
        return build_android_project(
            use_editor_resources=use_editor_resources,
            project_root=request.context.project_root,
            entry_scene=request.context.entry_scene,
            scenes=request.scenes,
            output_dir=request.context.dist_dir,
            sdk_root=request.toolchain.sdk_root,
            termin_root=request.termin_root,
            android_sdk_root=request.toolchain.android_sdk_root,
            android_home=request.toolchain.android_home,
            android_ndk_root=request.toolchain.android_ndk_root,
            java_home=request.toolchain.java_home,
            build_script=request.build_script,
            gradle=request.gradle,
            shader_compiler=request.shader_compiler,
            default_shader_language=request.default_shader_language,
            shader_targets=request.runtime_backends,
            abi=request.abi,
            platform=request.platform,
            configuration=request.context.configuration,
            resource_policy=request.context.resource_policy,
        )
    if request.target == "quest_openxr":
        if request.abi is None or request.platform is None:
            raise AssertionError("typed Quest request must contain ABI and NDK platform")
        return build_quest_openxr_project(
            use_editor_resources=use_editor_resources,
            project_root=request.context.project_root,
            entry_scene=request.context.entry_scene,
            scenes=request.scenes,
            output_dir=request.context.dist_dir,
            sdk_root=request.toolchain.sdk_root,
            termin_root=request.termin_root,
            android_sdk_root=request.toolchain.android_sdk_root,
            android_home=request.toolchain.android_home,
            android_ndk_root=request.toolchain.android_ndk_root,
            java_home=request.toolchain.java_home,
            build_script=request.build_script,
            gradle=request.gradle,
            shader_compiler=request.shader_compiler,
            default_shader_language=request.default_shader_language,
            shader_targets=request.runtime_backends,
            abi=request.abi,
            platform=request.platform,
            configuration=request.context.configuration,
            resource_policy=request.context.resource_policy,
            log_callback=log_callback,
        )
    raise AssertionError(f"Unhandled typed build request target: {request.target}")


def _raise_for_capability_errors(report: ToolchainCapabilityReport) -> None:
    if report.diagnostics:
        raise ProfileBuildError(diagnostics=report.diagnostics)


def _create_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Execute a resolved Termin build profile")
    subparsers = parser.add_subparsers(dest="command", required=True)

    build_parser = subparsers.add_parser("build", help="Build a resolved project profile")
    build_parser.add_argument("--project-root", type=Path, required=True)
    build_parser.add_argument("--profiles-path", type=Path, required=True)
    build_parser.add_argument("--profile", required=True)
    build_parser.add_argument("--target", default=None)
    _add_toolchain_args(build_parser)
    build_parser.add_argument("--dry-run", action="store_true")

    profiles_parser = subparsers.add_parser("profiles", help="List typed project build profiles")
    _add_profile_document_args(profiles_parser)

    profile_parser = subparsers.add_parser("profile", help="Show one normalized build profile")
    _add_profile_document_args(profile_parser)
    profile_parser.add_argument("--profile", required=True)

    resolve_parser = subparsers.add_parser(
        "resolve",
        help=argparse.SUPPRESS,
    )
    _add_profile_document_args(resolve_parser)
    resolve_parser.add_argument("--profile", required=True)
    resolve_parser.add_argument("--request-output", type=Path, required=True)

    capabilities_parser = subparsers.add_parser(
        "capabilities",
        help="Inspect local toolchain capabilities for one profile",
    )
    _add_profile_document_args(capabilities_parser)
    capabilities_parser.add_argument("--profile", required=True)
    _add_toolchain_args(capabilities_parser)
    capabilities_parser.add_argument("--json", action="store_true")

    desktop_parser = subparsers.add_parser(
        "desktop",
        help="Build desktop project artifacts using the direct argument form",
    )
    desktop_parser.add_argument("--project-root", type=Path, required=True)
    desktop_parser.add_argument("--entry-scene", type=Path, required=True)
    desktop_parser.add_argument("--output-dir", type=Path, required=True)
    desktop_parser.add_argument("--shader-compiler", type=Path, default=None)
    desktop_parser.add_argument("--fxc", type=Path, default=None)
    desktop_parser.add_argument(
        "--shader-target",
        action="append",
        dest="shader_targets",
        choices=SUPPORTED_SHADER_TARGETS,
        default=None,
        help="Add a runtime backend/shader artifact target. Repeat for multiple targets.",
    )
    return parser


def _add_profile_document_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--project-root", type=Path, required=True)
    parser.add_argument("--profiles-path", type=Path, required=True)


def _add_toolchain_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--sdk-root", type=Path, default=None)
    parser.add_argument("--termin-root", type=Path, default=None)
    parser.add_argument("--android-sdk-root", type=Path, default=None)
    parser.add_argument("--android-home", type=Path, default=None)
    parser.add_argument("--android-ndk-root", type=Path, default=None)
    parser.add_argument("--java-home", type=Path, default=None)
    parser.add_argument("--shader-compiler", type=Path, default=None)
    parser.add_argument("--fxc", type=Path, default=None)
    parser.add_argument("--android-build-script", type=Path, default=None)
    parser.add_argument("--quest-openxr-build-script", type=Path, default=None)
    parser.add_argument("--gradle", type=Path, default=None)
    parser.add_argument("--adb", type=Path, default=None)


def _toolchain_context_from_args(args: argparse.Namespace) -> ToolchainContext:
    return ToolchainContext(
        sdk_root=args.sdk_root,
        termin_root=args.termin_root,
        android_sdk_root=args.android_sdk_root,
        android_home=args.android_home,
        android_ndk_root=args.android_ndk_root,
        java_home=args.java_home,
        shader_compiler=args.shader_compiler,
        fxc=args.fxc,
        android_build_script=args.android_build_script,
        quest_openxr_build_script=args.quest_openxr_build_script,
        gradle=args.gradle,
        adb=args.adb,
    )


def _build_desktop_from_args(args: argparse.Namespace) -> int:
    project_root = args.project_root.resolve()
    result = build_desktop_project(
        project_root=project_root,
        entry_scene=_resolve_direct_path(project_root, args.entry_scene),
        output_dir=_resolve_direct_path(project_root, args.output_dir),
        shader_compiler=args.shader_compiler,
        fxc=args.fxc,
        shader_targets=tuple(args.shader_targets) if args.shader_targets is not None else None,
    )
    _print_desktop_result(result)
    return _exit_code_for_diagnostics(result.diagnostics)


def _resolve_direct_path(project_root: Path, path: Path) -> Path:
    if path.is_absolute():
        return path.resolve()
    return (project_root / path).resolve()


def _request_summary(request: ProfileBuildRequest) -> dict[str, object]:
    return {
        "backends": list(request.runtime_backends),
        "entry_scene": str(request.context.entry_scene),
        "modules": list(request.modules),
        "output_dir": str(request.context.dist_dir),
        "profile": request.name,
        "scenes": [str(scene) for scene in request.scenes],
        "target": request.target,
        "target_arch": request.target_arch,
        "target_os": request.target_os,
    }


def _print_request_summary(request: ProfileBuildRequest) -> None:
    summary = _request_summary(request)
    print(f"Profile: {summary['profile']}")
    print(f"Project: {request.context.project_root}")
    print(f"Target: {summary['target']}")
    if summary["target_os"] is not None:
        print(f"Target platform: {summary['target_os']}/{summary['target_arch']}")
    print(f"Entry scene: {summary['entry_scene']}")
    print(f"Output dir: {summary['output_dir']}")
    print(f"Runtime backends: {', '.join(request.runtime_backends)}")


def _print_capability_report(report: ToolchainCapabilityReport) -> None:
    print(f"Local capabilities: {'buildable' if report.buildable else 'unavailable'}")
    for diagnostic in report.diagnostics:
        print(f"{diagnostic.code}: {diagnostic.path}: {diagnostic.message}")


def _print_desktop_result(result: Any) -> None:
    print(f"Bundle: {result.dist_dir}")
    print(f"App manifest: {result.app_manifest_path}")
    print(f"Package: {result.package_result.package_dir}")
    print(f"Manifest: {result.package_result.manifest_path}")
    print(f"Resources: {len(_manifest_resources(result.package_result.manifest_path))}")
    _print_diagnostics(result.diagnostics)


def _print_android_result(result: Any) -> None:
    print(f"APK: {result.apk_path}")
    print(f"Package: {result.package_result.package_dir}")
    print(f"Manifest: {result.package_result.manifest_path}")
    print(f"Log: {result.log_path}")
    print(f"Application ID: {result.application_id}")
    print(f"Application label: {result.application_label}")
    print(f"Version: {result.version_name} ({result.version_code})")
    print(f"Launch activity: {result.launch_activity}")
    print(f"Resources: {len(_manifest_resources(result.package_result.manifest_path))}")
    _print_diagnostics(result.diagnostics)


def _print_quest_openxr_result(result: Any) -> None:
    print(f"Quest/OpenXR APK: {result.apk_path}")
    print(f"Package: {result.package_result.package_dir}")
    print(f"Manifest: {result.package_result.manifest_path}")
    print(f"Log: {result.log_path}")
    print(f"Application ID: {result.application_id}")
    print(f"Application label: {result.application_label}")
    print(f"Version: {result.version_name} ({result.version_code})")
    print(f"Launch activity: {result.launch_activity}")
    print(f"Resources: {len(_manifest_resources(result.package_result.manifest_path))}")
    _print_diagnostics(result.diagnostics)


def _manifest_resources(manifest_path: Path) -> list[object]:
    with manifest_path.open("r", encoding="utf-8") as stream:
        data = json.load(stream)
    if not isinstance(data, dict):
        raise ProfileBuildError(f"runtime package manifest must be a JSON object: {manifest_path}")
    resources = data.get("resources")
    return resources if isinstance(resources, list) else []


def _print_diagnostics(diagnostics: Sequence[Any]) -> None:
    for diagnostic in diagnostics:
        print(f"{diagnostic.level}: {diagnostic.path}: {diagnostic.message}")


def _exit_code_for_diagnostics(diagnostics: Sequence[Any]) -> int:
    return 1 if any(diagnostic.level == "error" for diagnostic in diagnostics) else 0


if __name__ == "__main__":
    sys.exit(main())
