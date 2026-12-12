using System;
using System.Numerics;
using System.Windows;
using System.Windows.Threading;
using Termin.Native;

namespace SceneApp;

public partial class MainWindow : Window
{
    private Scene? _scene;
    private TcEntityId _selectedEntityId;

    // Renderers own the material. The last deletion or a new scene can retire it.
    private TcMaterialHandle _defaultMaterial = new() { Index = uint.MaxValue };
    private readonly bool _smokeMode =
        Array.Exists(Environment.GetCommandLineArgs(), arg => arg == "--smoke");
    private DispatcherTimer? _smokeTimeout;
    private int _smokeFrames;

    public MainWindow()
    {
        InitializeComponent();
        SceneViewer.NativeReady += OnNativeReady;
        Closed += OnClosed;
    }

    private void OnNativeReady(object? sender, EventArgs e)
    {
        CreateNewScene();
        if (_smokeMode)
        {
            Left = -20000;
            Top = -20000;
            ShowInTaskbar = false;
            SceneViewer.RenderFrame += OnSmokeRenderFrame;
            AddCube(Vector3.Zero);
            _smokeTimeout = new DispatcherTimer
            {
                Interval = TimeSpan.FromSeconds(15),
            };
            _smokeTimeout.Tick += OnSmokeTimeout;
            _smokeTimeout.Start();
        }
    }

    private void OnClosed(object? sender, EventArgs e)
    {
        SceneViewer.NativeReady -= OnNativeReady;
        SceneViewer.RenderFrame -= OnSmokeRenderFrame;
        _smokeTimeout?.Stop();
        SceneViewer.Scene = null;
        _scene?.Dispose();
        _scene = null;
        SceneViewer.Dispose();
    }

    private void OnSmokeRenderFrame(object? sender, EventArgs e)
    {
        if (++_smokeFrames % 10 != 0)
            return;

        try
        {
            // Presentation alone also succeeds for an unregistered viewport.
            // Replace the scene to check that the new attachment is actually drawn.
            int pixels = CountCubePixels(SceneViewer.DisplayHandle);
            Console.WriteLine($"SCENEAPP_D3D11_SAMPLE frame={_smokeFrames} cube_pixels={pixels}");
            if (_smokeFrames == 20 ? pixels != 0 : pixels < 30)
                throw new InvalidOperationException(
                    $"Unexpected cube coverage at frame {_smokeFrames}: {pixels} pixels.");

            if (_smokeFrames == 10)
            {
                CreateNewScene();
                return;
            }
            if (_smokeFrames == 20)
            {
                AddCube(Vector3.Zero);
                return;
            }
            Console.WriteLine(
                $"SCENEAPP_D3D11_SMOKE_OK frames={_smokeFrames} " +
                $"control_dips={SceneViewer.ActualWidth}x{SceneViewer.ActualHeight}");
        }
        catch (Exception error)
        {
            Console.Error.WriteLine($"SCENEAPP_D3D11_SMOKE_FAILED {error}");
            Environment.ExitCode = 1;
        }
        Close();
    }

    private static unsafe int CountCubePixels(TcDisplayHandle display)
    {
        TerminCore.DisplayGetSize(display, out int width, out int height);
        int stride = checked(width * 4);
        var bgra = new byte[checked(stride * height)];
        fixed (byte* address = bgra)
        {
            if (!TerminCore.DisplayReadOffscreenBgraCurrent(display, width, height,
                    (IntPtr)address, (nuint)stride, (nuint)bgra.Length))
                throw new InvalidOperationException("Failed to read the offscreen display. See the native log.");
        }

        // The cube has a warm solid color. Both the scene and display clears are neutral.
        int count = 0;
        for (int i = 0; i < bgra.Length; i += 4)
        {
            int b = bgra[i], g = bgra[i + 1], r = bgra[i + 2];
            if (r > 120 && r > g + 8 && g > b + 8)
                ++count;
        }
        return count;
    }

    private void OnSmokeTimeout(object? sender, EventArgs e)
    {
        Console.Error.WriteLine(
            $"SCENEAPP_D3D11_SMOKE_FAILED timeout frames={_smokeFrames}");
        Environment.ExitCode = 1;
        Close();
    }

    private void CreateNewScene()
    {
        SceneViewer.Scene = null;
        InspectorPanel.SetEntity(null, default);
        _selectedEntityId = TcEntityId.Invalid;
        _scene?.Dispose();

        _scene = new Scene();
        SceneViewer.Scene = _scene;
        HierarchyPanel.Scene = _scene;

        // Add default entity
        var root = _scene.Entities.CreateEntity("Root");
        root.Position = Vector3.Zero;

        RefreshUI();
        StatusText.Text = "New scene created";
    }

    private void CreateResources()
    {
        if (TerminCore.MaterialIsValid(_defaultMaterial)) return;

        // This position-only shader reads u_color from the material for both primitives.
        var shader = TerminCore.Tgfx2RegisterBuiltinShader("termin-engine-line-default");
        if (shader.Index == uint.MaxValue)
            throw new InvalidOperationException("SceneApp could not register its solid-color shader.");

        var material = TerminCore.MaterialCreate(null, "DefaultMaterial");
        var matPtr = TerminCore.MaterialGet(material);
        if (matPtr == IntPtr.Zero || TerminCore.MaterialAddPhase(matPtr, shader, "opaque", 0) == IntPtr.Zero)
            throw new InvalidOperationException("SceneApp could not create the opaque material.");
        if (!TerminCore.MaterialSetLinearColor(matPtr, "u_color", new TcLinearColor(0.7f, 0.5f, 0.3f, 1.0f)))
            throw new InvalidOperationException("SceneApp could not set the material color.");

        _defaultMaterial = material;
    }

    private void NewScene_Click(object sender, RoutedEventArgs e)
    {
        CreateNewScene();
    }

    private void AddCube_Click(object sender, RoutedEventArgs e) => AddCube(GetRandomPosition());

    private void AddCube(Vector3 position)
    {
        if (_scene == null) return;

        CreateResources();

        var entity = _scene.Entities.CreateEntity($"Cube_{_scene.Entities.Count}");
        entity.Position = position;

        // Add MeshComponent with cube and MeshRenderer with material
        var meshComponent = entity.AddComponentByName("MeshComponent");
        var meshRenderer = entity.AddComponentByName("MeshRenderer");
        if (meshComponent.IsValid && meshRenderer.IsValid)
        {
            var cubeMesh = TerminCore.PrimitiveUnitCube();
            Console.WriteLine($"[SceneApp] PrimitiveUnitCube: {cubeMesh.Index}:{cubeMesh.Generation}");

            // Debug mesh
            var meshPtr = TerminCore.MeshGet(cubeMesh);
            Console.WriteLine($"[SceneApp] Mesh ptr: 0x{meshPtr:X}");

            meshComponent.SetField("mesh", cubeMesh);
            meshRenderer.SetField("material", _defaultMaterial);
            Console.WriteLine($"[SceneApp] MeshRenderer: mesh={cubeMesh.Index}:{cubeMesh.Generation}, mat={_defaultMaterial.Index}:{_defaultMaterial.Generation}");
        }
        else
        {
            Console.WriteLine("[SceneApp] ERROR: MeshRenderer component not valid");
        }

        RefreshUI();
        StatusText.Text = $"Added {entity.Name}";
    }

    private void AddSphere_Click(object sender, RoutedEventArgs e)
    {
        if (_scene == null) return;

        CreateResources();

        var entity = _scene.Entities.CreateEntity($"Sphere_{_scene.Entities.Count}");
        entity.Position = GetRandomPosition();

        // Add MeshComponent with sphere and MeshRenderer with material
        var meshComponent = entity.AddComponentByName("MeshComponent");
        var meshRenderer = entity.AddComponentByName("MeshRenderer");
        if (meshComponent.IsValid && meshRenderer.IsValid)
        {
            var sphereMesh = TerminCore.PrimitiveUnitSphere();
            Console.WriteLine($"[SceneApp] PrimitiveUnitSphere: {sphereMesh.Index}:{sphereMesh.Generation}");
            meshComponent.SetField("mesh", sphereMesh);
            meshRenderer.SetField("material", _defaultMaterial);
            Console.WriteLine($"[SceneApp] MeshRenderer created for {entity.Name}");
        }
        else
        {
            Console.WriteLine("[SceneApp] ERROR: MeshRenderer component not valid");
        }

        RefreshUI();
        StatusText.Text = $"Added {entity.Name}";
    }

    private void AddEmpty_Click(object sender, RoutedEventArgs e)
    {
        if (_scene == null) return;

        var entity = _scene.Entities.CreateEntity($"Entity_{_scene.Entities.Count}");
        entity.Position = GetRandomPosition();

        RefreshUI();
        StatusText.Text = $"Added {entity.Name}";
    }

    private void Delete_Click(object sender, RoutedEventArgs e)
    {
        if (_scene == null || !_selectedEntityId.IsValid) return;

        var entity = _scene.Entities.GetEntity(_selectedEntityId);
        if (entity.IsValid)
        {
            var name = entity.Name;
            _scene.Entities.DeleteEntity(_selectedEntityId);
            _selectedEntityId = TcEntityId.Invalid;
            RefreshUI();
            StatusText.Text = $"Deleted {name}";
        }
    }

    private void ResetCamera_Click(object sender, RoutedEventArgs e)
    {
        SceneViewer.ResetCamera();
    }

    private void Hierarchy_SelectionChanged(object? sender, TcEntityId entityId)
    {
        _selectedEntityId = entityId;

        if (_scene != null && entityId.IsValid)
        {
            var entity = _scene.Entities.GetEntity(entityId);
            if (entity.IsValid)
            {
                InspectorPanel.SetEntity(_scene, entity);
                return;
            }
        }
        InspectorPanel.SetEntity(null, default);
    }

    private void RefreshUI()
    {
        HierarchyPanel.Refresh();
        EntityCountText.Text = $"Entities: {_scene?.Entities.Count ?? 0}";
    }

    private static Vector3 GetRandomPosition()
    {
        var rng = new Random();
        return new Vector3(
            (float)(rng.NextDouble() * 4 - 2),
            (float)(rng.NextDouble() * 4 - 2),
            (float)(rng.NextDouble() * 2)
        );
    }
}
