# Canonical Shader Program Resource

`tc_shader_program` is the canonical, backend-independent identity of an
authored multi-phase shader program. Its UUID registry and payload live in
`termin-graphics`; they do not contain a render device, compiled backend
modules, pipelines, or device caches.

The payload contains program metadata, the ordered material-property schema,
and ordered phase descriptors. Each phase owns a strong `tc_shader_handle`
and retains the exact `shader_version` selected at publication.
The shader UUID is derived deterministically from the program UUID and phase
mark with `tc_shader_program_make_phase_uuid()`, so reloads preserve phase
identity even when the payload is rebuilt.

`tc_shader_program_edit_begin()` takes an expected program version and
validates the replacement metadata. For each changed phase, the importer
fills a private shader returned by `tc_shader_program_edit_phase()`.
`tc_shader_program_edit_commit()` validates the program and phase versions
together and publishes all changes in one batch. A stale writer or a rejected
phase leaves all previous versions intact. Discard the edit on failure.
`tc_shader_program_set_payload()` handles metadata-only changes, retaining the
current versions of existing phase shaders.

The Python binding encodes property defaults according to the declared
`property_type`. Vector defaults require exactly 2, 3, or 4 components and a
`Mat4` default requires exactly 16. Matrix values are stored and exposed as a
flat column-major tuple matching `Mat44f`. Material construction converts that
tuple back to a typed `Mat44f` before publishing the uniform.

Ownership follows the canonical resource contract.

- `create` rejects duplicate UUIDs. Each successful `create`, `declare` or
  `get_or_create` returns one owner of the record.
- `find` returns a weak C handle. Use `tc_shader_program_acquire` to retain
  the record and `tc_shader_program_release` to drop an owner. C++ and Python
  wrappers manage ownership automatically.
- The last owner removes the UUID mapping. Explicit `unpublish` detaches the
  mapping earlier. Existing reads keep the selected program and all its
  phase data alive until `tc_shader_program_read_release`.
- In Python, call `program.pinned()` before reading several fields together.
  Both `program.phases` and `program.find_phase(mark)` return read-only
  snapshots of phase shaders. Use `TcShader.from_uuid(uuid)` to follow future
  publications or `shader.pinned()` to retain the selected shader version.

The authored `.shader` importer parses `ShaderMultyPhaseProgramm` only as a
temporary source-domain IR. `ShaderAsset` declares and strongly retains the
program handle with the catalog UUID and captures the expected version before
reading the file. The native `configure_shader_from_parsed` binding takes the
target, expected version, parsed program, name and source path. It prepares
the property schema, phase options, sources, contracts and layouts in one
call. The private edit is discarded on any error or committed with all its
phases as a single transaction. The asset releases the parsed IR after import.

`TcMaterial` resolves its shader reference to a canonical program UUID. Its
phases, render state, defaults, property schema and phase shader handles are
read from a pinned `TcShaderProgram`. The material records the program UUID and version
used to build it. Source-only reloads keep phase identity and merely advance
that dependency version, while schema changes rebuild loaded materials and
invalidate dependent material-pass pipelines.

Runtime packages serialize this layer explicitly as versioned
`shaders/*.shader-program.json` resources. A program descriptor contains the
backend-independent property schema, ordered phase metadata, render states and
references to the independently packaged phase `TcShader` resources. Backend
artifacts remain attached to those phase shader resources rather than becoming
program payload. `termin-runtime` loads phase shaders first, reconstructs each
`TcShaderProgram` without the authored `.shader` parser, then restores material
program UUID/version dependencies. An unsupported descriptor schema, a missing
phase shader or a phase UUID that does not match the deterministic program
identity fails package loading with a diagnostic.
