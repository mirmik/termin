using Termin.Native;
using System.Runtime.InteropServices;

Console.WriteLine("Testing SWIG bindings...");

// Test Vec3
var v1 = new Vec3(1.0, 2.0, 3.0);
var v2 = new Vec3(4.0, 5.0, 6.0);

Console.WriteLine($"v1 = ({v1.x}, {v1.y}, {v1.z})");
Console.WriteLine($"v2 = ({v2.x}, {v2.y}, {v2.z})");

var v3 = v1.Add(v2);
Console.WriteLine($"v1 + v2 = ({v3.x}, {v3.y}, {v3.z})");

Console.WriteLine($"v1.norm() = {v1.norm()}");
Console.WriteLine($"v1.dot(v2) = {v1.dot(v2)}");

// Test Quat
var q = Quat.identity();
Console.WriteLine($"identity quaternion = ({q.x}, {q.y}, {q.z}, {q.w})");

var axis = Vec3.unit_z();
var q2 = Quat.from_axis_angle(axis, Math.PI / 2.0);
Console.WriteLine($"90 deg rotation around Z = ({q2.x:F4}, {q2.y:F4}, {q2.z:F4}, {q2.w:F4})");

// Test Camera
var camera = Camera.perspective_deg(60.0, 16.0 / 9.0);
Console.WriteLine($"Camera projection_type = {camera.projection_type}");
Console.WriteLine($"Camera fov_y = {camera.fov_y}");
Console.WriteLine($"Camera aspect = {camera.aspect}");
Console.WriteLine($"Camera near = {camera.near}");
Console.WriteLine($"Camera far = {camera.far}");

var projMatrix = camera.projection_matrix();
Console.WriteLine("Projection matrix created successfully");

if (OperatingSystem.IsLinux())
{
    // SWIG has already loaded the graphics dependencies through termin.so.
    // The direct call must resolve to the same ELF object in normal .NET output.
    _ = TerminCore.Tgfx2GetGraphicsDomainKey();
    var graphicsMappings = File.ReadLines("/proc/self/maps")
        .Where(line => line.Contains("/libtermin_graphics2.so", StringComparison.Ordinal))
        .Select(line => line.Split(' ', StringSplitOptions.RemoveEmptyEntries)[4])
        .Distinct()
        .ToArray();
    if (graphicsMappings.Length != 1)
        throw new InvalidOperationException(
            $"Expected one graphics2 ELF object, found {graphicsMappings.Length}");
}

// Custom owner-ref constructors must preserve SWIG's pending-exception check.
// A null string is rejected by the native-input typemap before owner setup.
try
{
    using var invalidPass = new DepthPass(null!, "depth", "invalid");
    throw new InvalidOperationException("DepthPass accepted a null input resource");
}
catch (ArgumentNullException)
{
    // Expected: the generated constructor observed SWIGPendingException.
}

// Test view matrix
var eye = new Vec3(0, -5, 2);
var target = new Vec3(0, 0, 0);
var viewMatrix = Camera.view_matrix_look_at(eye, target);
Console.WriteLine("View matrix created successfully");

// Test TcValue ABI and dict helpers used by ComponentRef asset field setters.
if (Marshal.SizeOf<TcValue>() != 32)
    throw new InvalidOperationException($"TcValue ABI size mismatch: {Marshal.SizeOf<TcValue>()}");

var dict = TerminCore.ValueDictNew();
try
{
    if (dict.Type != TcValueType.Dict)
        throw new InvalidOperationException($"Expected TcValueType.Dict, got {dict.Type}");
    TerminCore.ValueDictSet(ref dict, "uuid", TerminCore.ValueString("test-uuid"));
    TerminCore.ValueDictSet(ref dict, "name", TerminCore.ValueString("test-name"));
}
finally
{
    TerminCore.ValueFree(ref dict);
}

// Test managed tc_render_surface ownership transfer.
var unownedSurface = new ManagedRenderSurfaceProbe();
unownedSurface.Dispose();
if (unownedSurface.DestroyCount != 1)
    throw new InvalidOperationException("Unowned render surface was not destroyed exactly once");

TerminCore.DisplayPoolInit();
try
{
    var transferredSurface = new ManagedRenderSurfaceProbe();
    var display = TerminCore.DisplayNew("csharp-surface-ownership", transferredSurface.SurfacePtr);
    if (!display.IsValid)
        throw new InvalidOperationException("Failed to create display for managed render surface");
    transferredSurface.MarkTransferred();
    transferredSurface.Dispose();
    if (transferredSurface.DestroyCount != 0)
        throw new InvalidOperationException("Transferred surface was destroyed by its managed wrapper");
    if (!TerminCore.DisplayResize(display, 320, 180))
        throw new InvalidOperationException("Display did not route resize to the managed surface");
    TerminCore.DisplayGetSize(display, out var displayWidth, out var displayHeight);
    if (displayWidth != 320 || displayHeight != 180)
        throw new InvalidOperationException($"Unexpected resized display size: {displayWidth}x{displayHeight}");
    if (!TerminCore.DisplayFree(display))
        throw new InvalidOperationException("Failed to destroy display-owned managed surface");
    if (transferredSurface.DestroyCount != 1)
        throw new InvalidOperationException("Display-owned managed surface was not destroyed exactly once");
}
finally
{
    TerminCore.DisplayPoolShutdown();
}

TerminCore.InitFull();
try
{
    EntityPoolTests.Run();
    SwigLifetimeChecks.Run();
    using var scene = new Scene("managed scene lifecycle");
    if (scene.Mode != SceneMode.Inactive || scene.IsActive || scene.IsPlaying ||
        TerminCore.CollisionWorldGetScene(scene.Handle) != IntPtr.Zero)
        throw new InvalidOperationException("A new scene must start inactive and without a collision world.");

    scene.Mode = SceneMode.Stop;
    if (!scene.IsActive || scene.IsPlaying)
        throw new InvalidOperationException("A stopped scene must be active with its simulation paused.");
    scene.Mode = SceneMode.Play;
    if (!scene.IsActive || !scene.IsPlaying)
        throw new InvalidOperationException("A playing scene must be active and executing.");
    scene.Mode = SceneMode.Inactive;
    if (scene.IsActive || scene.IsPlaying)
        throw new InvalidOperationException("Parking a scene must leave its active lifecycle.");

    var entity = scene.Entities.CreateEntity("Component capabilities");
    foreach (var (type, drawable, handlesInput) in new[]
    {
        ("LineRenderer", true, false),
        ("CameraComponent", false, false),
        ("OrbitCameraController", false, true),
    })
    {
        var component = entity.AddComponentByName(type);
        if (!component.IsValid)
            throw new InvalidOperationException($"Could not create {type}.");
        if (component.IsDrawable != drawable || component.IsInputHandler != handlesInput)
            throw new InvalidOperationException($"Incorrect capabilities for {type}.");
        component.Enabled = false;
        if (component.IsDrawable != drawable || component.IsInputHandler != handlesInput)
            throw new InvalidOperationException($"Disabling {type} changed its capabilities.");
    }
    var empty = default(ComponentRef);
    if (empty.IsDrawable || empty.IsInputHandler)
        throw new InvalidOperationException("An empty component reference has capabilities.");

    // Cover both P/Invoke out parameters and the stride of native info arrays.
    if (Marshal.SizeOf<TcMeshInfo>() != (IntPtr.Size == 8 ? 128 : 108))
        throw new InvalidOperationException($"TcMeshInfo ABI size mismatch: {Marshal.SizeOf<TcMeshInfo>()}");
    const string meshUuid = "csharp-mesh-with-a-uuid-longer-than-forty-bytes-for-abi-checks";
    const string meshName = "Проверка меша";
    var mesh = TerminCore.MeshCreate(meshUuid);
    var other = TerminCore.MeshCreate("csharp-mesh-array-stride");
    try
    {
        var layout = TerminCore.VertexLayoutPos();
        if (!TerminCore.MeshSetData(mesh, IntPtr.Zero, 3, ref layout, IntPtr.Zero, 3, meshName) ||
            !TerminCore.MeshGetInfo(mesh, out var info) || info.GetUuid() != meshUuid || info.GetName() != meshName ||
            info.RefCount != 1 || info.VertexCount != 3 || info.IndexCount != 3 || info.Stride != 12 ||
            info.Version != 1 || info.IsLoaded == 0)
            throw new InvalidOperationException("Managed mesh publication or metadata failed.");
        var infos = TerminCore.GetAllMeshInfos();
        if (!infos.Any(value => value.GetUuid() == meshUuid && value.GetName() == meshName) ||
            !infos.Any(value => value.GetUuid() == "csharp-mesh-array-stride" && value.IsLoaded == 0))
            throw new InvalidOperationException("Managed mesh info array lost a record.");
        using (var preview = new Scene())
        {
            preview.Entities.CreateEntity("Mesh owner").AddComponentByName("MeshComponent").SetField("mesh", mesh);
            if (!TerminCore.MeshGetInfo(mesh, out info) || info.RefCount != 2)
                throw new InvalidOperationException("MeshComponent did not retain exactly one reference.");
        }
        if (!TerminCore.MeshGetInfo(mesh, out info) || info.RefCount != 1)
            throw new InvalidOperationException("MeshComponent did not release its mesh.");
    }
    finally
    {
        TerminCore.MeshRelease(other);
        TerminCore.MeshRelease(mesh);
    }
    if (TerminCore.MeshAcquire(mesh))
        throw new InvalidOperationException("A stale mesh handle acquired a new reference.");

    CheckPrimitiveMeshes();

    const string shaderUuid = "csharp-shader-publication";
    var sources = new TcShaderSources
    {
        Name = "Проверка шейдера",
        Vertex = "void main() { gl_Position = vec4(0.0); }",
        Fragment = "out vec4 color; void main() { color = vec4(1.0); }"
    };
    var shader = TerminCore.ShaderFromSources(sources, TcShaderLanguage.Glsl, TcShaderArtifactPolicy.Optional, shaderUuid);
    try
    {
        var version = TerminCore.ShaderVersion(shader);
        if (version == 0 || !TerminCore.ShaderAcquire(shader))
            throw new InvalidOperationException("Could not acquire the shader created by managed code.");
        TerminCore.ShaderRelease(shader);
        sources.Fragment = "out vec4 color; void main() { color = vec4(0.0); }";
        var updated = TerminCore.ShaderFromSources(sources, TcShaderLanguage.Glsl, TcShaderArtifactPolicy.Optional, shaderUuid);
        try
        {
            if (updated.Index != shader.Index || updated.Generation != shader.Generation ||
                TerminCore.ShaderVersion(shader) <= version)
                throw new InvalidOperationException("Shader reimport failed to publish to the same record.");
        }
        finally
        {
            TerminCore.ShaderRelease(updated);
        }
    }
    finally
    {
        TerminCore.ShaderRelease(shader);
    }
    if (TerminCore.ShaderAcquire(shader) || TerminCore.ShaderVersion(shader) != 0)
        throw new InvalidOperationException("A stale shader handle still resolves.");

    if (Marshal.SizeOf<TcMaterialInfo>() != (IntPtr.Size == 8 ? 112 : 100))
        throw new InvalidOperationException($"TcMaterialInfo ABI size mismatch: {Marshal.SizeOf<TcMaterialInfo>()}");
    const string materialUuid = "csharp-material-ownership";
    const string materialName = "Проверка материала";
    var declaration = TerminCore.MaterialDeclare(materialUuid, materialName);
    try
    {
        if (!TerminCore.MaterialGetInfo(declaration, out var info) || info.RefCount != 1 ||
            info.IsLoaded != 0 || info.Version != 0 || info.GetUuid() != materialUuid || info.GetName() != materialName)
            throw new InvalidOperationException("A material declaration must own one unloaded record.");
    }
    finally
    {
        TerminCore.MaterialRelease(declaration);
    }

    var material = TerminCore.MaterialCreate(materialUuid, materialName);
    using (var preview = new Scene())
    {
        var first = preview.Entities.CreateEntity("First");
        var second = preview.Entities.CreateEntity("Second");
        try
        {
            if (TerminCore.MaterialIsValid(declaration) || !TerminCore.MaterialGetInfo(material, out var info) ||
                info.RefCount != 1 || info.IsLoaded == 0 || info.Version != 1 || info.PhaseCount != 0)
                throw new InvalidOperationException("A fresh material must own an independent loaded record.");

            var noShader = TcShaderHandle.Invalid;
            using (var stale = new MaterialEdit(material))
            using (var edit = new MaterialEdit(material))
            {
                if (!edit.AddPhase(noShader) ||
                    !edit.SetLinearColor("u_color", new TcLinearColor(1.0f, 0.5f, 0.25f, 1.0f)) || !edit.Commit())
                    throw new InvalidOperationException("Could not publish the managed material edit.");
                if (stale.Commit())
                    throw new InvalidOperationException("A stale material edit replaced the published content.");
            }
            using (var abandoned = new MaterialEdit(material))
            {
                if (!abandoned.AddPhase(noShader, "transparent", transparent: true))
                    throw new InvalidOperationException("Could not prepare an unrelated private phase.");
            }
            if (!TerminCore.MaterialGetInfo(material, out info) || info.PhaseCount != 1 ||
                info.Version != 2 || info.RefCount != 1 || info.GetName() != materialName)
                throw new InvalidOperationException("Material discard changed the published content or ownership.");
            first.AddComponentByName("MeshRenderer").SetField("material", material);
            second.AddComponentByName("MeshRenderer").SetField("material", material);
        }
        finally
        {
            TerminCore.MaterialRelease(material);
        }
        if (!TerminCore.MaterialGetInfo(material, out var attached) || attached.RefCount != 2)
            throw new InvalidOperationException("Each renderer must retain exactly one material reference.");
        if (!material.AddPhase(TcShaderHandle.Invalid, "transparent", priority: 1, transparent: true))
            throw new InvalidOperationException("Could not add a phase directly to a shared material.");
        CheckLiveUniforms(material);
        first.Destroy();
        if (!TerminCore.MaterialGetInfo(material, out attached) || attached.RefCount != 1)
            throw new InvalidOperationException("The second renderer must keep the material alive.");
    }
    if (TerminCore.MaterialIsValid(material) || TerminCore.MaterialAcquire(material) ||
        material.SetUniform("u_roughness", 0.4f))
        throw new InvalidOperationException("A raw material handle must not outlive the last renderer.");

    var world = scene.CollisionWorldPtr;
    if (world == IntPtr.Zero || scene.CollisionWorldSize != 0 ||
        TerminCore.CollisionWorldGetScene(scene.Handle) != world || scene.CollisionWorldPtr != world)
        throw new InvalidOperationException("An explicit collision query must reuse the scene-owned world.");
}
finally
{
    TerminCore.Shutdown();
}

ManagedComponentTests.Run();

static void CheckPrimitiveMeshes()
{
    static void CheckOwned(TcMeshHandle mesh, nuint vertices, nuint indices, string name)
    {
        if (mesh.Index == uint.MaxValue)
            throw new InvalidOperationException($"Could not create {name}.");
        try
        {
            if (!TerminCore.MeshGetInfo(mesh, out var info) || info.RefCount != 1 || info.IsLoaded == 0 ||
                info.VertexCount != vertices || info.IndexCount != indices)
                throw new InvalidOperationException($"Unexpected ownership or geometry for {name}.");
        }
        finally
        {
            TerminCore.MeshRelease(mesh);
        }
        if (TerminCore.MeshGetInfo(mesh, out _))
            throw new InvalidOperationException($"{name} survived its only owner.");
    }

    CheckOwned(TerminCore.PrimitiveCube(2, 4, 6), 24, 36, "cube");
    CheckOwned(TerminCore.PrimitiveSphere(2, 8, 4), 40, 192, "sphere");
    CheckOwned(TerminCore.PrimitiveCylinder(2, 6, 8), 34, 96, "cylinder");
    CheckOwned(TerminCore.PrimitiveCone(2, 6, 8), 18, 48, "cone");
    CheckOwned(TerminCore.PrimitivePlane(2, 4, 3, 2), 12, 36, "plane");
    if (TerminCore.PrimitiveCone(1, 0, 3).Index != uint.MaxValue)
        throw new InvalidOperationException("A zero-height cone should return an invalid handle.");

    foreach (var borrow in new Func<TcMeshHandle>[]
    {
        TerminCore.PrimitiveUnitCube, TerminCore.PrimitiveUnitSphere, TerminCore.PrimitiveUnitCylinder,
        TerminCore.PrimitiveUnitCone, TerminCore.PrimitiveUnitPlane
    })
    {
        var mesh = borrow();
        if (!mesh.Equals(borrow()) || !TerminCore.MeshGetInfo(mesh, out var info) || info.RefCount != 1 ||
            info.IsLoaded == 0 || !TerminCore.MeshAcquire(mesh))
            throw new InvalidOperationException($"{borrow.Method.Name} did not borrow a cached mesh.");
        if (!TerminCore.MeshRelease(mesh) || !TerminCore.MeshGetInfo(mesh, out info) || info.RefCount != 1)
            throw new InvalidOperationException($"{borrow.Method.Name} lost its cache owner.");
    }
}

static void CheckLiveUniforms(TcMaterialHandle material)
{
    // Keep a native reader from before the writes, as a collected frame would.
    [DllImport(NativeLibraryNames.Graphics, CallingConvention = CallingConvention.Cdecl)]
    static extern IntPtr tc_material_read(TcMaterialHandle handle);
    [DllImport(NativeLibraryNames.Graphics, CallingConvention = CallingConvention.Cdecl)]
    static extern void tc_material_read_release(IntPtr data);
    [DllImport(NativeLibraryNames.Graphics, CallingConvention = CallingConvention.Cdecl)]
    static extern IntPtr tc_material_find_phase(IntPtr data, [MarshalAs(UnmanagedType.LPUTF8Str)] string mark);
    [DllImport(NativeLibraryNames.Graphics, CallingConvention = CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.U1)]
    static extern bool tc_material_phase_get_linear_color(IntPtr phase,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string name, out TcLinearColor value);

    if (!TerminCore.MaterialGetInfo(material, out var before) || before.PhaseCount != 2 || before.RefCount != 2)
        throw new InvalidOperationException("Expected two phases and two renderer owners.");
    var read = tc_material_read(material);
    if (read == IntPtr.Zero)
        throw new InvalidOperationException("Could not retain the current material.");
    try
    {
        var opaque = tc_material_find_phase(read, "opaque");
        var transparent = tc_material_find_phase(read, "transparent");
        var red = new TcLinearColor(1, 0, 0, 1);
        var green = new TcLinearColor(0, 1, 0, 0.5f);
        if (!TerminCore.MaterialSetLinearColor(material, "u_color", red) ||
            !tc_material_phase_get_linear_color(transparent, "u_color", out var color) || !color.Equals(red) ||
            !material.SetLinearColor("u_color", green, phase: 1) ||
            !tc_material_phase_get_linear_color(opaque, "u_color", out color) || !color.Equals(red) ||
            !tc_material_phase_get_linear_color(transparent, "u_color", out color) || !color.Equals(green))
            throw new InvalidOperationException("A retained reader missed a shared or per-phase color change.");

        if (!material.SetUniform("u_enabled", true) || !material.SetUniform("u_count", 42) ||
            !material.SetUniform("u_roughness", 0.4f) || !material.SetUniform("u_uv", System.Numerics.Vector2.One) ||
            !material.SetUniform("u_normal", System.Numerics.Vector3.UnitZ) ||
            !material.SetUniform("u_vector", System.Numerics.Vector4.One) ||
            !material.SetUniform("u_model", System.Numerics.Matrix4x4.Identity) ||
            !material.SetSrgbColor("u_tint", new VisualSrgbColor(1, 1, 1)) ||
            material.SetUniform("u_enabled", 1) || material.SetUniform("u_color", System.Numerics.Vector4.Zero) ||
            material.SetUniform("u_missing", 1f, phase: 2))
            throw new InvalidOperationException("Unexpected material uniform type or phase handling.");

        if (!TerminCore.MaterialGetInfo(material, out var after) ||
            after.Version != before.Version || after.RefCount != before.RefCount)
            throw new InvalidOperationException("A uniform write republished the material or changed its ownership.");
    }
    finally
    {
        tc_material_read_release(read);
    }
}
Console.WriteLine("\nAll tests passed!");

sealed class ManagedRenderSurfaceProbe : IDisposable
{
    private IntPtr _surfacePtr;
    private GCHandle _selfHandle;
    private bool _transferred;
    private bool _disposed;
    private int _width = 64;
    private int _height = 64;
    private readonly TerminCore.RenderSurfaceGetSizeDelegate _getSize;
    private readonly TerminCore.RenderSurfaceResizeDelegate _resize;
    private readonly TerminCore.RenderSurfaceGetColorTextureIdDelegate _getColorTextureId;
    private readonly TerminCore.RenderSurfaceGetGraphicsDomainKeyDelegate _getGraphicsDomainKey;
    private readonly TerminCore.RenderSurfaceDestroyDelegate _destroy;
    private TerminCore.RenderSurfaceVTable _vtable;

    public IntPtr SurfacePtr => _transferred ? IntPtr.Zero : _surfacePtr;
    public int DestroyCount { get; private set; }

    public ManagedRenderSurfaceProbe()
    {
        _selfHandle = GCHandle.Alloc(this);
        _getSize = GetSize;
        _resize = Resize;
        _getColorTextureId = _ => 0;
        _getGraphicsDomainKey = _ => 0;
        _destroy = Destroy;
        _vtable = new TerminCore.RenderSurfaceVTable
        {
            get_size = Marshal.GetFunctionPointerForDelegate(_getSize),
            resize = Marshal.GetFunctionPointerForDelegate(_resize),
            get_color_texture_id = Marshal.GetFunctionPointerForDelegate(_getColorTextureId),
            get_graphics_domain_key = Marshal.GetFunctionPointerForDelegate(_getGraphicsDomainKey),
            destroy = Marshal.GetFunctionPointerForDelegate(_destroy),
        };
        _surfacePtr = TerminCore.RenderSurfaceNewExternal(
            GCHandle.ToIntPtr(_selfHandle),
            ref _vtable,
            (nuint)Marshal.SizeOf<TerminCore.RenderSurfaceVTable>(),
            2);
        if (_surfacePtr == IntPtr.Zero)
        {
            _selfHandle.Free();
            throw new InvalidOperationException("Failed to create managed render surface probe");
        }
    }

    private static ManagedRenderSurfaceProbe? Self(IntPtr surface)
    {
        if (surface == IntPtr.Zero) return null;
        var body = Marshal.ReadIntPtr(surface, IntPtr.Size);
        return body == IntPtr.Zero
            ? null
            : GCHandle.FromIntPtr(body).Target as ManagedRenderSurfaceProbe;
    }

    private static void GetSize(IntPtr surface, out int width, out int height)
    {
        var self = Self(surface);
        width = self?._width ?? 0;
        height = self?._height ?? 0;
    }

    private static bool Resize(IntPtr surface, int width, int height)
    {
        var self = Self(surface);
        if (self is null || width <= 0 || height <= 0) return false;
        self._width = width;
        self._height = height;
        return true;
    }

    private static void Destroy(IntPtr surface)
    {
        var self = Self(surface);
        if (self is null) return;
        self.DestroyCount++;
        self._surfacePtr = IntPtr.Zero;
        self._transferred = true;
        self._disposed = true;
        if (self._selfHandle.IsAllocated) self._selfHandle.Free();
    }

    public void MarkTransferred()
    {
        if (_surfacePtr == IntPtr.Zero)
            throw new ObjectDisposedException(nameof(ManagedRenderSurfaceProbe));
        _transferred = true;
    }

    public void Dispose()
    {
        if (_disposed) return;
        if (_surfacePtr != IntPtr.Zero && !_transferred)
        {
            if (!TerminCore.RenderSurfaceDeleteUnowned(_surfacePtr)) return;
            _surfacePtr = IntPtr.Zero;
        }
        _disposed = true;
        GC.SuppressFinalize(this);
    }
}
