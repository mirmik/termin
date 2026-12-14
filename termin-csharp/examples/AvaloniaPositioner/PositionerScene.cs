using System;
using System.IO;
using System.Numerics;
using Termin.Native;

namespace AvaloniaPositioner;

internal sealed partial class PositionerScene : IDisposable
{
    private const float LabelSizeDip = 12;
    private static readonly Vector2 LabelOffsetDip = new(8, -17);
    private static readonly Vector3 SourceAnchor = new(1.55f, -1.25f, 0.6f);

    private Scene? _scene;
    private EngineCore? _engine;
    private RenderingManager? _renderer;
    private RenderEngine? _renderEngine;
    private RenderPipeline? _pipeline;
    private ColorPass? _colorPass;
    private TransformGizmo? _gizmo;
    private AnnotationPass? _annotationPass;
    private VisualAnnotationScene? _annotations;
    private float _annotationScale = 1;
    private Vector2 _p1OffsetDip = LabelOffsetDip;
    private (Vector3 P1, Vector3 Reference, Vector2 Offset)? _lastAnnotation;
    private OffscreenDisplay? _display;
    private TcViewportHandle _viewport = TcViewportHandle.Invalid;
    private TcRenderTargetHandle _target = TcRenderTargetHandle.Invalid;
    private tc_display_handle? _displayRef;
    private Entity _turntable;
    private Entity _carriage;
    private Entity _base;
    private Entity _probe;
    private Entity _roll;
    private Entity _camera;
    private CameraComponent? _cameraComponent;
    private TransformGizmoPose _basePose = new(Vector3.Zero, Quaternion.Identity);
    private TransformGizmoPose _probePose = new(new Vector3(-1.7f, 0.65f, 0.9f), Quaternion.Identity);
    private bool _placeProbe;
    private bool _runtimeInitialized;
    private bool _hostAcquired;
    private bool _disposed;

    public PositionerScene(int width, int height)
    {
        try
        {
            string font = Environment.GetEnvironmentVariable("TERMIN_POSITIONER_FONT")
                ?? Path.Combine(AppContext.BaseDirectory, "share", "termin", "fonts", "DroidSans.ttf");
            var backend = OperatingSystem.IsWindows() ? BackendType.D3D11 : BackendType.Vulkan;
            TerminCore.InitFull();
            _runtimeInitialized = true;
            var host = Tgfx2Host.Acquire(font, backend);
            _hostAcquired = true;
            _engine = new EngineCore();
            _renderer = _engine.rendering_manager();
            _renderEngine = new RenderEngine();
            _renderEngine.set_gpu_host(host);
            _renderer.set_render_engine(_renderEngine);

            _scene = new Scene("Azimuth and lift");
            BuildPositioner(_scene.Entities);
            _camera = _scene.Entities.CreateEntity("Camera");
            _cameraComponent = new CameraComponent();
            _camera.AddComponent(_cameraComponent);
            _scene.Mode = SceneMode.Stop;

            _pipeline = new RenderPipeline("Positioner");
            using var colorBuffer = new ResourceSpec
            {
                resource = "empty",
                resource_type = "fbo",
                scale = 1.0f,
                samples = 1,
            };
            colorBuffer.set_format("render_target");
            colorBuffer.set_clear_linear_color(0.0f, 0.0f, 0.0f, 1.0f);
            _pipeline.add_spec(colorBuffer);
            _colorPass = new ColorPass("empty", "color", "", "opaque", "ColorPass") { clear_depth = true };
            _pipeline.add_pass(_colorPass.tc_pass_ptr());
            if (_pipeline.pass_count() != 1)
                throw new InvalidOperationException("Termin could not attach the positioner color pass.");
            _gizmo = new TransformGizmo(_pipeline, "color", "with_gizmo");
            _annotationPass = new AnnotationPass("with_gizmo", "annotated");
            _pipeline.add_pass(_annotationPass.tc_pass_ptr());
            _annotations = new VisualAnnotationScene();
            _annotations.Bind(_annotationPass, _annotationScale, host);
            _pipeline.set_color_export("annotated", ColorContent.DisplayLinear);

            _display = new OffscreenDisplay(width, height, "Avalonia positioner");
            _viewport = TerminCore.ViewportNew("Positioner", _scene.Handle);
            _target = TerminCore.RenderTargetNew("Positioner");
            if (!_viewport.IsValid || !_target.IsValid)
                throw new InvalidOperationException("Termin could not create the offscreen viewport.");
            TerminCore.ViewportSetRect(_viewport, 0, 0, 1, 1);
            TerminCore.RenderTargetSetScene(_target, _scene.Handle);
            using var pipelineHandle = _pipeline.handle();
            TerminCore.RenderTargetSetPipeline(_target, pipelineHandle);
            TerminCore.RenderTargetSetCamera(_target, _cameraComponent.tc_component_ptr());
            TerminCore.RenderTargetSetDynamicResolution(_target, true);
            TerminCore.RenderTargetSetEnabled(_target, true);
            TerminCore.ViewportSetRenderTarget(_viewport, _target);
            TerminCore.DisplayAddViewport(_display.Handle, _viewport);
            _displayRef = SwigHelpers.ToSwigDisplayHandle(_display.Handle);
            _renderer.add_display(_displayRef);

            SetPose(0, 0);
            SetCamera(-45, 27, 5.8);
            Console.WriteLine($"AVALONIA_POSITIONER_BACKEND {backend}");
        }
        catch
        {
            Dispose();
            throw;
        }
    }

    public Vector3 CarriageWorldPosition => _carriage.WorldMatrix.Translation;

    public bool IsPlacing => _gizmo!.IsDragging;

    public void SelectPlacementTarget(int index)
    {
        CancelPlacement();
        _placeProbe = index == 2;
        if (index == 0)
            _gizmo!.ClearTarget();
        else
            _gizmo!.SetTarget(_placeProbe ? _probePose : _basePose,
                _placeProbe ? TransformGizmoMode.Free : TransformGizmoMode.Floor);
    }

    public bool BeginPlacement(Vector2 pointer) => _gizmo!.BeginDrag(pointer);

    public bool MovePlacementPointer(Vector2 pointer)
    {
        bool handled = _gizmo!.MovePointer(pointer);
        if (IsPlacing && _gizmo.PreviewPose is { } preview)
            ApplyPlacement(preview);
        return handled;
    }

    public void LeavePlacementViewport() => _gizmo!.LeaveViewport();

    public void EndPlacement(Vector2 pointer)
    {
        if (_gizmo!.EndDrag(pointer) is not { } edit)
            return;
        ApplyPlacement(edit.After);
        if (edit.HasChanged)
        {
            if (_placeProbe)
                _probePose = edit.After;
            else
                _basePose = edit.After;
        }
    }

    public void CancelPlacement()
    {
        if (_gizmo!.CancelDrag() is { } original)
            ApplyPlacement(original);
    }

    private void ApplyPlacement(TransformGizmoPose pose)
    {
        var target = _placeProbe ? _probe : _base;
        target.Position = pose.Position;
        target.Rotation = pose.Rotation;
    }

    public void SetPose(double azimuthDegrees, double heightMeters)
    {
        _turntable.Rotation = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, Radians(azimuthDegrees));
        _carriage.Position = new Vector3(0.85f, 0, 0.6f + (float)heightMeters);
        _scene!.Entities.UpdateTransforms();
    }

    public void SetCamera(double orbitDegrees, double elevationDegrees, double distanceMeters)
    {
        var yaw = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, Radians(orbitDegrees));
        var pitch = Quaternion.CreateFromAxisAngle(Vector3.UnitX, -Radians(elevationDegrees));
        _camera.Rotation = yaw * pitch;
        var forward = Vector3.Transform(Vector3.UnitY, _camera.Rotation);
        _camera.Position = new Vector3(0, 0, 1.08f) - forward * (float)distanceMeters;
    }

    public void Resize(int width, int height) => _display!.Resize(width, height);

    public void SetAnnotationScale(float pixelsPerDip)
    {
        if (_annotationScale == pixelsPerDip)
            return;
        _annotations!.Bind(_annotationPass!, pixelsPerDip);
        _annotationScale = pixelsPerDip;
    }

    private void UpdateAnnotations()
    {
        Vector3 p1 = Vector3.Transform(new Vector3(0.42f, 0, 0), _roll.WorldMatrix);
        Vector3 reference = _probe.WorldMatrix.Translation;
        var update = (p1, reference, _p1OffsetDip);
        if (_lastAnnotation == update)
            return;
        _annotations!.SetCommandsWithText(new VisualAnnotationCommand3D[]
        {
            VisualAnnotation3D.Ring(p1, 0xFF00FFFF, radiusDip: 5, widthDip: 2),
            VisualAnnotation3D.Text(p1, "P1", 0x00FF00FF, LabelSizeDip, _p1OffsetDip),
            VisualAnnotation3D.Text(reference, "REF", 0xFF0000FF, LabelSizeDip, LabelOffsetDip),
            VisualAnnotation3D.Text(SourceAnchor, "Источник", 0xFFFFFFFF, LabelSizeDip, LabelOffsetDip),
        });
        _lastAnnotation = update;
    }

    public void Render(IntPtr address, int rowBytes, nuint bufferBytes)
    {
        _scene!.Entities.UpdateTransforms();
        UpdateAnnotations();
        _renderer!.render_display(_displayRef);
        _display!.ReadBgra(address, rowBytes, bufferBytes);
    }

    internal unsafe void VerifyLineRenderer(int width, int height)
    {
        int rowBytes = checked(width * 4);
        var before = new byte[checked(rowBytes * height)];
        var after = new byte[before.Length];
        fixed (byte* pixels = before)
            Render((IntPtr)pixels, rowBytes, (nuint)before.Length);

        var line = _scene!.Entities.CreateEntity("Default line smoke").AddComponentByName("LineRenderer");
        if (!line.IsValid)
            throw new InvalidOperationException("Termin could not create the default LineRenderer.");
        if (!line.IsDrawable || line.IsInputHandler)
            throw new InvalidOperationException("Unexpected capabilities for the default LineRenderer.");
        line.SetField("width", 0.07f);
        var points = TerminCore.ValueListNew();
        try
        {
            AppendPoint(ref points, -0.6, 0.0, 2.5);
            AppendPoint(ref points, 0.6, 0.0, 2.5);
            TerminCore.ComponentInspectSet(line.Ptr, "points", points, IntPtr.Zero);
        }
        finally
        {
            TerminCore.ValueFree(ref points);
        }

        fixed (byte* pixels = after)
            Render((IntPtr)pixels, rowBytes, (nuint)after.Length);

        int linePixels = 0;
        for (int i = 0; i < after.Length; i += 4)
        {
            if (after[i] > 150 && after[i + 1] > 150 && after[i + 2] > 150 &&
                after[i] - before[i] > 32 && after[i + 1] - before[i + 1] > 32 && after[i + 2] - before[i + 2] > 32)
                linePixels++;
        }
        if (linePixels < 10)
            throw new InvalidOperationException($"Expected visible LineRenderer pixels, found {linePixels}.");
        Console.WriteLine($"AVALONIA_POSITIONER_LINE_PIXELS {linePixels}");
    }

    private static void AppendPoint(ref TcValue points, double x, double y, double z)
    {
        var point = TerminCore.ValueListNew();
        TerminCore.ValueListPush(ref point, TerminCore.ValueDouble(x));
        TerminCore.ValueListPush(ref point, TerminCore.ValueDouble(y));
        TerminCore.ValueListPush(ref point, TerminCore.ValueDouble(z));
        TerminCore.ValueListPush(ref points, point);
    }

    private void BuildPositioner(EntityPool entities)
    {
        var shader = TerminCore.Tgfx2RegisterBuiltinShader("termin-runtime-default-color");
        if (shader.Index == uint.MaxValue)
            throw new InvalidOperationException("Termin could not register the positioner shader.");

        var owners = new System.Collections.Generic.List<TcMeshHandle>(3);
        TcMeshHandle CreateOwned(string name, Vector3 color)
        {
            var handle = CreateBoxMesh(name, color);
            owners.Add(handle);
            return handle;
        }
        var material = TerminCore.MaterialCreate(null, "Positioner vertex colors");
        if (material.Index == uint.MaxValue)
            throw new InvalidOperationException("Termin could not create the positioner material.");
        try
        {
            using (var edit = new MaterialEdit(material))
            {
                if (!edit.AddPhase(shader) || !edit.Commit())
                    throw new InvalidOperationException("Termin could not publish the positioner material.");
            }
            var steel = CreateOwned("Steel", new Vector3(0.17f, 0.20f, 0.22f));
            var amber = CreateOwned("Amber", new Vector3(0.92f, 0.33f, 0.025f));
            var blue = CreateOwned("Blue", new Vector3(0.025f, 0.44f, 0.85f));

            _base = entities.CreateEntity("Base placement");
            AddBox("Base", _base, new Vector3(0, 0, 0.08f), new Vector3(2.75f, 2.15f, 0.16f), steel);
            _turntable = entities.CreateEntity("Azimuth");
            _turntable.SetParent(_base);
            AddBox("Platform", _turntable, new Vector3(0, 0, 0.12f), new Vector3(2.25f, 1.25f, 0.24f), amber);
            AddBox("Left rail", _turntable, new Vector3(0.58f, -0.38f, 1.27f), new Vector3(0.14f, 0.14f, 2.1f), steel);
            AddBox("Right rail", _turntable, new Vector3(0.58f, 0.38f, 1.27f), new Vector3(0.14f, 0.14f, 2.1f), steel);
            AddBox("Rail brace", _turntable, new Vector3(0.58f, 0, 2.32f), new Vector3(0.19f, 0.9f, 0.14f), steel);

            _carriage = entities.CreateEntity("Z lift");
            _carriage.SetParent(_turntable);
            AddBox("Carriage", _carriage, Vector3.Zero, new Vector3(0.52f, 0.89f, 0.33f), blue);
            _roll = entities.CreateEntity("Roll");
            _roll.SetParent(_carriage);
            _roll.Rotation = Quaternion.CreateFromAxisAngle(Vector3.UnitX, Radians(20));
            AddBox("Mount and probe", _roll, new Vector3(0.3f, 0, 0), new Vector3(0.3f, 0.47f, 0.15f), blue);

            _probe = entities.CreateEntity("Reference probe");
            _probe.Position = _probePose.Position;
            AddBox("Probe body", _probe, Vector3.Zero, new Vector3(0.32f, 0.32f, 0.32f), steel);
        }
        finally
        {
            TerminCore.MaterialRelease(material);
            foreach (var owner in owners)
                TerminCore.MeshRelease(owner);
        }

        void AddBox(string name, Entity parent, Vector3 position, Vector3 scale, TcMeshHandle mesh)
        {
            var box = entities.CreateEntity(name);
            if (parent.IsValid)
                box.SetParent(parent);
            box.Position = position;
            box.Scale = scale;
            var geometry = box.AddComponentByName("MeshComponent");
            var renderer = box.AddComponentByName("MeshRenderer");
            if (!geometry.IsValid || !renderer.IsValid)
                throw new InvalidOperationException($"Termin could not create mesh components for {name}.");
            geometry.SetField("mesh", mesh);
            renderer.SetField("material", material);
        }
    }

    private static unsafe TcMeshHandle CreateBoxMesh(string name, Vector3 color)
    {
        const int floatsPerVertex = 16;
        float[] vertices = new float[24 * floatsPerVertex];
        uint[] indices = new uint[36];
        // The two in-plane vectors of each face have a cross product along its outward normal.
        (Vector3 Normal, Vector3 U, Vector3 V, float Light)[] faces =
        {
            (Vector3.UnitX, Vector3.UnitY, Vector3.UnitZ, 0.85f),
            (-Vector3.UnitX, -Vector3.UnitY, Vector3.UnitZ, 0.66f),
            (Vector3.UnitY, -Vector3.UnitX, Vector3.UnitZ, 0.73f),
            (-Vector3.UnitY, Vector3.UnitX, Vector3.UnitZ, 0.75f),
            (Vector3.UnitZ, Vector3.UnitX, Vector3.UnitY, 1.0f),
            (-Vector3.UnitZ, -Vector3.UnitX, Vector3.UnitY, 0.60f),
        };
        (float U, float V)[] corners = { (0, 0), (1, 0), (1, 1), (0, 1) };
        for (int face = 0; face < faces.Length; face++)
        {
            var (normal, u, v, light) = faces[face];
            var shaded = color * light;
            for (int corner = 0; corner < corners.Length; corner++)
            {
                var (x, y) = corners[corner];
                var position = 0.5f * normal + (x - 0.5f) * u + (y - 0.5f) * v;
                int offset = (face * 4 + corner) * floatsPerVertex;
                Span<float> vertex = vertices.AsSpan(offset, floatsPerVertex);
                vertex[0] = position.X;
                vertex[1] = position.Y;
                vertex[2] = position.Z;
                vertex[3] = normal.X;
                vertex[4] = normal.Y;
                vertex[5] = normal.Z;
                vertex[6] = x;
                vertex[7] = y;
                vertex[8] = u.X;
                vertex[9] = u.Y;
                vertex[10] = u.Z;
                vertex[11] = 1;
                vertex[12] = shaded.X;
                vertex[13] = shaded.Y;
                vertex[14] = shaded.Z;
                vertex[15] = 1;
            }

            uint first = (uint)(face * 4);
            int triangle = face * 6;
            indices[triangle] = first;
            indices[triangle + 1] = first + 1;
            indices[triangle + 2] = first + 2;
            indices[triangle + 3] = first;
            indices[triangle + 4] = first + 2;
            indices[triangle + 5] = first + 3;
        }

        var handle = TerminCore.MeshCreate(null);
        TcVertexLayout layout = default;
        TerminCore.VertexLayoutInit(ref layout);
        TerminCore.VertexLayoutAdd(ref layout, "position", 3, TcAttribType.Float32, 0);
        // The built-in vertex-color shader uses POSITION at 0 and COLOR0 at 1.
        TerminCore.VertexLayoutAdd(ref layout, "normal", 3, TcAttribType.Float32, 4);
        TerminCore.VertexLayoutAdd(ref layout, "uv", 2, TcAttribType.Float32, 2);
        TerminCore.VertexLayoutAdd(ref layout, "tangent", 4, TcAttribType.Float32, 3);
        TerminCore.VertexLayoutAdd(ref layout, "color", 4, TcAttribType.Float32, 1);
        fixed (float* data = vertices)
        fixed (uint* triangles = indices)
        {
            if (handle.Index == uint.MaxValue || !TerminCore.MeshSetData(handle, (IntPtr)data, 24, ref layout,
                (IntPtr)triangles, (nuint)indices.Length, name))
            {
                if (handle.Index != uint.MaxValue)
                    TerminCore.MeshRelease(handle);
                throw new InvalidOperationException($"Termin could not create mesh {name}.");
            }
        }
        return handle;
    }

    public void Dispose()
    {
        if (_disposed)
            return;
        _disposed = true;

        if (_displayRef is not null)
        {
            _renderer?.remove_display(_displayRef);
            _displayRef.Dispose();
        }
        if (_display is not null && _viewport.IsValid)
            TerminCore.DisplayRemoveViewport(_display.Handle, _viewport);
        if (_viewport.IsValid)
            TerminCore.ViewportFree(_viewport);
        if (_target.IsValid)
            TerminCore.RenderTargetFree(_target);
        _display?.Dispose();
        _gizmo?.Dispose();
        _pipeline?.destroy();
        _pipeline?.Dispose();
        // destroy() released the pipeline's holds. Dispose the owning proxies
        // even if construction stopped before a pass was attached.
        _colorPass?.Dispose();
        _annotationPass?.Dispose();
        _annotations?.Dispose();
        _scene?.Dispose();
        _cameraComponent?.Dispose();
        _renderer?.set_render_engine(null);
        _renderer?.Dispose();
        _renderEngine?.Dispose();
        _engine?.Dispose();
        if (_runtimeInitialized)
            TerminCore.Shutdown();
        if (_hostAcquired)
            Tgfx2Host.Release();
    }

    private static float Radians(double degrees) => (float)(degrees * Math.PI / 180);
}
