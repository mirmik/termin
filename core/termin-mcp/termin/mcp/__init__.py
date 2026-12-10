"""Shared MCP helpers for Termin runtime processes."""

from importlib import import_module
from typing import TYPE_CHECKING

from .session import canonical_sdk_root, new_sdk_session_file, sdk_session_registry_dir

if TYPE_CHECKING:
    from .python_executor import PythonExecutionResult, PythonScriptExecutor
    from .server import TerminMcpConfig, TerminMcpServer, create_secure_mcp_config

_RUNTIME_EXPORTS = {
    "PythonExecutionResult": ".python_executor",
    "PythonScriptExecutor": ".python_executor",
    "TerminMcpConfig": ".server",
    "TerminMcpServer": ".server",
    "create_secure_mcp_config": ".server",
}


def __getattr__(name: str):
    # Clients and session discovery also run outside the native Termin runtime.
    module = _RUNTIME_EXPORTS.get(name)
    if module is None:
        raise AttributeError(f"module {__name__!r} has no attribute {name!r}")
    return getattr(import_module(module, __name__), name)


__all__ = [
    "PythonExecutionResult",
    "PythonScriptExecutor",
    "TerminMcpConfig",
    "TerminMcpServer",
    "canonical_sdk_root",
    "create_secure_mcp_config",
    "new_sdk_session_file",
    "sdk_session_registry_dir",
]
