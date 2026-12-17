using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Termin.Native;

internal static class SwigLifetimeChecks
{
    internal static void Run()
    {
        using (var present = new PresentToScreenPass())
        using (var copy = new PresentToScreenPass("source", "preview"))
        {
            if (present.input_res != "color" || present.output_res != "present_color" ||
                copy.input_res != "source" || copy.output_res != "preview")
                throw new InvalidOperationException("PresentToScreenPass resource names changed.");
        }
        CheckCollected(CreateDetached(dispose: true), "cancelled creation");
        CheckCollected(CreateDetached(dispose: false), "unattached finalization");
        CheckCollected(RemoveDuringEvent(), "removal in structure event");

        foreach (bool earlyDispose in new[] { false, true })
        {
            using var scene = new Scene("SWIG lifetime");
            using var pipeline = new RenderPipeline("SWIG lifetime");
            WeakReference[] active = Attach(scene, pipeline, earlyDispose);
            Collect();
            if (active.Any(reference => !reference.IsAlive))
                throw new InvalidOperationException("Native owner lost a SWIG wrapper during GC.");
            pipeline.destroy();
            scene.Dispose();
            CheckCollected(active, earlyDispose ? "deferred disposal" : "native owner teardown");
        }
        Console.WriteLine("SWIG owner lifetime checks passed.");
    }

    private static void Collect()
    {
        for (int i = 0; i < 3; ++i)
        {
            GC.Collect();
            GC.WaitForPendingFinalizers();
        }
    }

    private static void CheckCollected(WeakReference[] references, string operation)
    {
        Collect();
        if (references.Any(reference => reference.IsAlive))
            throw new InvalidOperationException($"SWIG wrapper survived {operation}.");
    }

    // Keep the JIT's last local references out of the collecting stack frame.
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference[] CreateDetached(bool dispose)
    {
        IDisposable[] proxies = {
            new CameraComponent(), new OrbitCameraController(), new MeshRenderer(),
            new ColliderComponent(), new ActuatorComponent(), new RotatorComponent(),
            new ColorPass(), new AnnotationPass(), new DepthPass(),
            new PresentToScreenPass(), new GroundGridPass(),
        };
        return Observe(proxies, dispose);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference[] Attach(Scene scene, RenderPipeline pipeline, bool earlyDispose)
    {
        var entity = scene.Entities.CreateEntity("camera");
        var camera = new CameraComponent();
        var controller = new OrbitCameraController();
        var rotator = new RotatorComponent();
        entity.AddComponent(camera);
        entity.RemoveComponent(camera.tc_component_ptr());
        entity.AddComponent(camera);
        entity.AddComponent(controller);
        entity.AddComponent(rotator);
        scene.Mode = SceneMode.Stop;
        if (entity.ComponentCount != 3)
            throw new InvalidOperationException("Expected three registered components.");

        var color = new ColorPass();
        var depth = new DepthPass();
        pipeline.add_pass(color.tc_pass_ptr());
        pipeline.remove_pass(color.tc_pass_ptr());
        pipeline.add_pass(color.tc_pass_ptr());
        pipeline.insert_pass_before(depth.tc_pass_ptr(), color.tc_pass_ptr());
        if (pipeline.pass_count() != 2)
            throw new InvalidOperationException("Expected two registered passes.");
        return Observe(new IDisposable[] { camera, controller, rotator, color, depth }, earlyDispose);
    }

    private static WeakReference[] Observe(IDisposable[] proxies, bool dispose)
    {
        var references = proxies.Select(proxy => new WeakReference(proxy)).ToArray();
        if (dispose)
        {
            foreach (var proxy in proxies)
            {
                proxy.Dispose();
                proxy.Dispose();
            }
        }
        return references;
    }

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void EventHandler(IntPtr evt, IntPtr userData);

    [DllImport("termin_scene", CallingConvention = CallingConvention.Cdecl)]
    private static extern IntPtr tc_scene_event_bus(TcSceneHandle scene);

    [StructLayout(LayoutKind.Sequential)]
    private struct Subscription { public ulong Id; }

    [DllImport("termin_base", CallingConvention = CallingConvention.Cdecl)]
    private static extern Subscription tc_event_bus_subscribe(
        IntPtr bus, string type, EventHandler handler, IntPtr userData);

    [DllImport("termin_base", CallingConvention = CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.U1)]
    private static extern bool tc_event_bus_unsubscribe(IntPtr bus, Subscription subscription);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference[] RemoveDuringEvent()
    {
        using var scene = new Scene("SWIG reentrant detach");
        var entity = scene.Entities.CreateEntity("event target");
        var camera = new CameraComponent();
        var reference = new WeakReference(camera);
        var bus = tc_scene_event_bus(scene.Handle);
        int notifications = 0;
        EventHandler remove = (_, _) =>
        {
            // The first event is addition, the nested one is removal.
            if (++notifications == 1)
            {
                entity.RemoveComponent(camera.tc_component_ptr());
                camera.Dispose();
            }
        };
        var subscription = tc_event_bus_subscribe(bus, "tc.scene.structure_changed", remove, IntPtr.Zero);
        if (subscription.Id == 0)
            throw new InvalidOperationException("Could not subscribe to scene structure events.");
        try
        {
            entity.AddComponent(camera);
        }
        finally
        {
            tc_event_bus_unsubscribe(bus, subscription);
            GC.KeepAlive(remove);
        }
        if (notifications != 2 || entity.ComponentCount != 0)
            throw new InvalidOperationException("Expected reentrant component removal.");
        return new[] { reference };
    }
}
