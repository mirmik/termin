using Termin.Native;

internal static class ManagedComponentTests
{
    // The native registry and inspect language tables are cleared on shutdown.
    // Re-register the same name after a fresh bootstrap in this process.
    public static void Run()
    {
        for (int cycle = 0; cycle != 2; ++cycle)
        {
            TerminCore.InitFull();
            try
            {
                CSharpComponentRuntime.RegisterType<Beacon>("ManagedBeacon");
                try
                {
                    CSharpComponentRuntime.RegisterType<Beacon>("ManagedBeacon");
                    throw new Exception("Duplicate registration was accepted.");
                }
                catch (InvalidOperationException) { }

                var weak = ExerciseScene();
                ExerciseFailures();
                GC.Collect();
                GC.WaitForPendingFinalizers();
                GC.Collect();
                if (weak.IsAlive)
                    throw new InvalidOperationException("The released component is still rooted.");
            }
            finally
            {
                TerminCore.Shutdown();
            }
        }
        Console.WriteLine("C# factory, component lifetime, inspect and restart passed.");
    }

    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
    private static WeakReference ExerciseScene()
    {
        var scene = new Scene("C# callbacks");
        using (scene)
        {
            var a = scene.Entities.CreateEntity("Pier");
            var b = scene.Entities.CreateEntity("Tower");
            var first = a.AddComponentByName("ManagedBeacon");
            var left = Beacon.Latest;
            var second = b.AddComponentByName("ManagedBeacon");
            var right = Beacon.Latest;
            if (left == null || right == null || left == right || left.AsComponentRef() != first ||
                right.AsComponentRef() != second || first.Kind != ComponentKind.CSharp ||
                first.GetEntity(scene.Entities) != a || !first.IsValid)
                throw new InvalidOperationException("The factory did not create two distinct components.");

            GC.Collect();
            first.SetField("period", 0.8);
            if (left.Period != 0.8 || first.GetFieldDouble("period") != 0.8 ||
                second.GetFieldDouble("period") != 1)
                throw new InvalidOperationException("A temporary retain/release lost the managed instance.");

            scene.Mode = SceneMode.Play;
            scene.Update(0.02);
            scene.Mode = SceneMode.Stop;
            scene.Update(0.02);
            scene.Mode = SceneMode.Inactive;
            if (left.Trace != "EA+SFUL-" || left.Trace != right.Trace)
                throw new InvalidOperationException($"Unexpected component lifecycle: {left.Trace}, {right.Trace}");

            using (var copy = new Scene("C# round trip"))
            {
                if (copy.FromJson(scene.ToJson()) != 2 ||
                    copy.Entities.GetAllEntities().Single(e => e.Name == "Pier")
                        .GetComponent("ManagedBeacon").GetFieldDouble("period") != 0.8)
                    throw new InvalidOperationException("The registered inspect field did not round-trip.");
            }

            a.RemoveComponent(first);
            if (left.AsComponentRef().IsValid || !left.Trace.EndsWith("Re") ||
                right.AsComponentRef() != second || second.GetFieldDouble("period") != 1)
                throw new InvalidOperationException($"Removal did not release just the first component: {left.Trace}.");

            scene.Dispose();
            if (right.AsComponentRef().IsValid || !right.Trace.EndsWith("DRe"))
                throw new InvalidOperationException($"The scene did not release its component: {right.Trace}.");
            Beacon.Latest = null;
            return new WeakReference(left);
        }
    }

    // A component may detach itself before the outer AddComponentByName returns.
    public sealed class DeclinesAttachment : CSharpComponent
    {
        public static EntityPool Pool = null!;
        protected override void OnAddedToEntity() => GetEntity(Pool).RemoveComponent(AsComponentRef());
    }

    public sealed class Broken : CSharpComponent
    {
        public Broken() => throw new InvalidOperationException("intentional factory rejection");
    }

    public sealed class InvalidFields : CSharpComponent
    {
        [InspectField("period")] public double First { get; set; }
        [InspectField("period")] public double Second { get; set; }
    }

    private static void ExerciseFailures()
    {
        using var scene = new Scene("C# error paths");
        var entity = scene.Entities.CreateEntity("Pier");
        try
        {
            CSharpComponentRuntime.RegisterType<InvalidFields>("InvalidFields");
            throw new Exception("Duplicate inspect fields were accepted.");
        }
        catch (InvalidOperationException) { }
        if (TerminCore.ComponentRegistryHas("InvalidFields"))
            throw new InvalidOperationException("Rejected descriptor left a component factory.");

        CSharpComponentRuntime.RegisterType<Broken>("Broken");
        if (entity.AddComponentByName("Broken").IsValid)
            throw new InvalidOperationException("A throwing factory returned a component.");

        CSharpComponentRuntime.RegisterType<DeclinesAttachment>("DeclinesAttachment");
        DeclinesAttachment.Pool = scene.Entities;
        if (entity.AddComponentByName("DeclinesAttachment").IsValid || entity.ComponentCount != 0)
            throw new InvalidOperationException("A reference to a detached component escaped the attachment hook.");
        DeclinesAttachment.Pool = null!;
    }

    public sealed class Beacon : CSharpComponent
    {
        public static Beacon? Latest;
        public Beacon() => Latest = this;
        [InspectField("period", Min = 0.1, Max = 5)]
        public double Period { get; set; } = 1;
        public string Trace { get; private set; } = "";
        protected override void OnAddedToEntity() => Trace += "E";
        protected override void OnAdded() => Trace += "A";
        protected override void OnSceneActive() => Trace += "+";
        protected override void OnStart() => Trace += "S";
        protected override void OnFixedUpdate(float dt) => Trace += "F";
        protected override void OnUpdate(float dt) => Trace += "U";
        protected override void OnLateUpdate(float dt) => Trace += "L";
        protected override void OnSceneInactive() => Trace += "-";
        protected override void OnDestroy() => Trace += "D";
        protected override void OnRemoved() => Trace += "R";
        protected override void OnRemovedFromEntity() => Trace += "e";
    }
}
