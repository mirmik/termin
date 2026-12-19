"""Shared project build pipeline orchestration."""

from __future__ import annotations

from collections.abc import Iterable
from contextlib import AbstractContextManager, nullcontext
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Generic, TypeVar

from termin.project_build.build_context import BuildContext
from termin.project_build.common import (
    cleanup_project_build_runtime_state,
    initialize_project_build_runtime_state,
    preload_project_resources,
)
from termin.project_build.diagnostics import DiagnosticLike, format_diagnostics
from termin.project_build.runtime_package_exporter import (
    RuntimePackageExportResult,
    export_runtime_package,
)
from termin.project_build.runtime_package_validator import validate_runtime_package
from termin.project_build.target_preflight import (
    ProjectBuildContextPreflightResult,
    preflight_project_build_context,
)


PreflightPayloadT = TypeVar("PreflightPayloadT")
TargetPayloadT = TypeVar("TargetPayloadT")


@dataclass
class TargetPreflightStepResult(Generic[PreflightPayloadT]):
    payload: PreflightPayloadT
    diagnostics: list[DiagnosticLike] = field(default_factory=list)


@dataclass
class TargetPackageStepResult(Generic[TargetPayloadT]):
    payload: TargetPayloadT
    diagnostics: list[DiagnosticLike] = field(default_factory=list)


@dataclass
class ProjectBuildPipelineResult(Generic[PreflightPayloadT, TargetPayloadT]):
    context: BuildContext
    project_preflight_result: ProjectBuildContextPreflightResult
    target_preflight_result: TargetPreflightStepResult[PreflightPayloadT]
    package_result: RuntimePackageExportResult
    package_validation_diagnostics: list[DiagnosticLike]
    target_package_result: TargetPackageStepResult[TargetPayloadT]
    diagnostics: list[DiagnosticLike] = field(default_factory=list)


class ProjectBuildPipelineError(RuntimeError):
    def __init__(
        self,
        target_name: str,
        diagnostics: list[DiagnosticLike],
        *,
        package_result: RuntimePackageExportResult | None = None,
        package_validation_diagnostics: list[DiagnosticLike] | None = None,
    ) -> None:
        self.target_name = target_name
        self.diagnostics = diagnostics
        self.package_result = package_result
        self.package_validation_diagnostics = list(package_validation_diagnostics or [])
        super().__init__(format_diagnostics(f"{target_name} build failed:", diagnostics))


PrepareOutputStep = Callable[[BuildContext], None]
TargetPreflightStep = Callable[[], TargetPreflightStepResult[PreflightPayloadT]]
TargetPackageStep = Callable[
    [BuildContext, RuntimePackageExportResult, PreflightPayloadT],
    TargetPackageStepResult[TargetPayloadT],
]
RuntimePackageExporter = Callable[..., RuntimePackageExportResult]
RuntimePackageValidator = Callable[[Path], list[DiagnosticLike]]
RuntimeStateInitializer = Callable[[str], None]
RuntimeStateCleanup = Callable[[str], None]


def run_project_build_pipeline(
    context: BuildContext,
    target_name: str,
    preload_log_tag: str,
    prepare_output: PrepareOutputStep,
    run_target_preflight: TargetPreflightStep[PreflightPayloadT],
    package_target: TargetPackageStep[PreflightPayloadT, TargetPayloadT],
    shader_compiler: str | Path | None = None,
    fxc: str | Path | None = None,
    default_shader_language: str = "slang",
    shader_targets: Iterable[str] | None = None,
    target_platform: tuple[str, str] | None = None,
    export_package: RuntimePackageExporter = export_runtime_package,
    validate_package: RuntimePackageValidator = validate_runtime_package,
    initialize_runtime_state: RuntimeStateInitializer = initialize_project_build_runtime_state,
    cleanup_runtime_state: RuntimeStateCleanup = cleanup_project_build_runtime_state,
    use_editor_resources: bool = False,
    component_types: Callable[[], AbstractContextManager[None]] = nullcontext,
    resource_includes: Iterable[str] = (),
) -> ProjectBuildPipelineResult[PreflightPayloadT, TargetPayloadT]:
    """Borrow the editor's open project or own a standalone build's resource lifecycle."""
    project_preflight_result = preflight_project_build_context(
        context=context,
        target_name=target_name,
    )
    target_preflight_result = run_target_preflight()
    try:
        prepare_output(context)

        if not use_editor_resources:
            initialize_runtime_state(preload_log_tag)
            preload_project_resources(context.project_root, preload_log_tag)

        export_kwargs = dict(
            project_root=context.project_root,
            entry_scene=context.entry_scene,
            scenes=context.scenes,
            output_dir=context.package_dir,
            shader_compiler=shader_compiler,
            default_shader_language=default_shader_language,
            shader_targets=shader_targets,
            resource_policy=context.resource_policy,
        )
        if resource_includes:
            export_kwargs["resource_includes"] = tuple(resource_includes)
        if target_platform is not None:
            export_kwargs["target_platform"] = target_platform
        if fxc is not None:
            export_kwargs["fxc"] = fxc
        with component_types():
            package_result = export_package(**export_kwargs)
            package_validation_diagnostics = validate_package(package_result.package_dir)
        pre_target_diagnostics = [
            *project_preflight_result.diagnostics,
            *target_preflight_result.diagnostics,
            *package_result.diagnostics,
            *package_validation_diagnostics,
        ]
        if _has_error_diagnostic(pre_target_diagnostics):
            raise ProjectBuildPipelineError(
                target_name,
                pre_target_diagnostics,
                package_result=package_result,
                package_validation_diagnostics=package_validation_diagnostics,
            )

        target_package_result = package_target(
            context,
            package_result,
            target_preflight_result.payload,
        )
        all_diagnostics = [
            *pre_target_diagnostics,
            *target_package_result.diagnostics,
        ]
        if _has_error_diagnostic(all_diagnostics):
            raise ProjectBuildPipelineError(
                target_name,
                all_diagnostics,
                package_result=package_result,
                package_validation_diagnostics=package_validation_diagnostics,
            )

        return ProjectBuildPipelineResult(
            context=context,
            project_preflight_result=project_preflight_result,
            target_preflight_result=target_preflight_result,
            package_result=package_result,
            package_validation_diagnostics=package_validation_diagnostics,
            target_package_result=target_package_result,
            diagnostics=all_diagnostics,
        )
    finally:
        if not use_editor_resources:
            cleanup_runtime_state(preload_log_tag)


def _has_error_diagnostic(diagnostics: list[DiagnosticLike]) -> bool:
    return any(diagnostic.level == "error" for diagnostic in diagnostics)
