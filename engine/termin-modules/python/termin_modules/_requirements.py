"""Check module requirements against the interpreter that imports the project."""

import importlib
from importlib import metadata
import subprocess

from packaging.requirements import InvalidRequirement, Requirement
from packaging.utils import canonicalize_name
from packaging.version import InvalidVersion, Version


def _unsatisfied(requirements: dict[str, Requirement]) -> dict[str, str]:
    problems = {}
    for text, requirement in requirements.items():
        try:
            installed = metadata.version(requirement.name)
        except metadata.PackageNotFoundError:
            problems[text] = "not installed"
            continue
        if requirement.specifier:
            try:
                # Match desktop packaging, including an already installed prerelease.
                matches = requirement.specifier.contains(Version(installed), prereleases=True)
            except InvalidVersion:
                matches = False
            if not matches:
                problems[text] = f"installed {installed}"
    return problems


def ensure_requirements(specifications: list[str], installer: str | None) -> tuple[str, str]:
    """Return installer diagnostics and a load error, empty on success."""
    active = {}
    for text in specifications:
        try:
            requirement = Requirement(text)
        except InvalidRequirement as exc:
            return "", f"Invalid Python requirement {text!r}: {exc}"
        if requirement.marker and not requirement.marker.evaluate():
            continue
        if requirement.url or requirement.extras:
            return "", f"Unsupported Python requirement {text!r}: direct URLs and extras are not supported"
        active[text] = requirement

    problems = _unsatisfied(active)
    if not problems:
        return "", ""
    output = ""
    if installer is not None:
        if not installer:
            return "", "Python requirements are unsatisfied, but python_executable is not configured"
        # A distribution may have multiple constraints in the same descriptor.
        # Give pip all of them, including bounds that already matched.
        names = {canonicalize_name(active[text].name) for text in problems}
        requested = [text for text, req in active.items() if canonicalize_name(req.name) in names]
        result = subprocess.run(
            [installer, "-m", "pip", "install", *requested],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            encoding="utf-8",
            errors="replace",
            check=False,
        )
        output = result.stdout
        if result.returncode:
            detail = output.strip().splitlines()[-1] if output.strip() else f"exit code {result.returncode}"
            return output, f"pip install failed: {detail}"
        # A successful pip exit does not guarantee visibility here, and a
        # dependency upgrade may also invalidate a previously satisfied entry.
        importlib.invalidate_caches()
        problems = _unsatisfied(active)
        if not problems:
            return output, ""

    details = ", ".join(f"{text} ({reason})" for text, reason in problems.items())
    stage = " after install" if installer is not None else ""
    return output, f"Unsatisfied Python requirements{stage}: {details}"
