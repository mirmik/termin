using System;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.InteropServices;

namespace Termin.Native;

/// <summary>
/// Registers component types in the current native runtime. Register each type
/// after InitFull and before loading scenes that use it, on the scene thread.
/// </summary>
public static class CSharpComponentRuntime
{
    // One root per registration, owned by tc_runtime_owned_factory. Each
    // instance also holds its registration for as long as it needs the fields.
    private sealed class Registration
    {
        internal readonly string Name;
        internal readonly Func<CSharpComponent> Create;
        internal readonly Dictionary<string, PropertyInfo> Fields = new();

        internal Registration(string name, Func<CSharpComponent> create)
        {
            Name = name;
            Create = create;
        }
    }

    private sealed class Instance
    {
        internal readonly Registration Type;
        internal readonly CSharpComponent Component;

        internal Instance(Registration type)
        {
            Type = type;
            Component = type.Create();
        }
    }

    // Only the bridge functions live across runtime shutdown. No type or
    // component instance is rooted here.
    private static readonly List<Delegate> _pinnedDelegates = new();
    private static bool _initialized;
    private static IntPtr _factoryPtr;
    private static IntPtr _destroyFactoryPtr;

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void VoidCb(IntPtr csSelf);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void FloatCb(IntPtr csSelf, float dt);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void ContextCb(IntPtr csSelf, IntPtr context);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.I1)]
    private delegate bool FactoryDelegate(IntPtr context, IntPtr request, out IntPtr component);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate TcValue InspectGetCb(IntPtr obj, IntPtr typeName, IntPtr path);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void InspectSetCb(IntPtr obj, IntPtr typeName, IntPtr path, TcValue value, IntPtr context);

    /// <summary>Install the process-wide callbacks used by native C# components.</summary>
    public static void Initialize()
    {
        if (_initialized) return;
        var callbacks = new TerminCore.CSharpCallbacks
        {
            Start = Bind(c => c.DispatchStart()),
            Update = BindFloat((c, dt) => c.DispatchUpdate(dt)),
            FixedUpdate = BindFloat((c, dt) => c.DispatchFixedUpdate(dt)),
            LateUpdate = BindFloat((c, dt) => c.DispatchLateUpdate(dt)),
            OnDestroy = Bind(c => c.DispatchOnDestroy()),
            OnAddedToEntity = Bind(c => c.DispatchOnAddedToEntity()),
            OnRemovedFromEntity = Bind(c => c.DispatchOnRemovedFromEntity()),
            OnAdded = Bind(c => c.DispatchOnAdded()),
            OnRemoved = Bind(c => c.DispatchOnRemoved()),
            OnSceneInactive = Bind(c => c.DispatchOnSceneInactive()),
            OnSceneActive = Bind(c => c.DispatchOnSceneActive()),
            RefRelease = Pin<VoidCb>(OnRefRelease),
        };
        TerminCore.ComponentSetCSharpCallbacks(ref callbacks);

        var renderCallbacks = new TerminCore.CSharpRenderLifecycleCallbacks
        {
            OnRenderAttach = BindContext((c, ctx) => c.DispatchRenderAttach(ctx)),
            PrepareRender = BindContext((c, ctx) => c.DispatchPrepareRender(ctx)),
            OnRenderDetach = BindContext((c, ctx) => c.DispatchRenderDetach(ctx)),
        };
        TerminCore.ComponentSetCSharpRenderLifecycleCallbacks(ref renderCallbacks);
        TerminCore.InspectSetCSharpCallbacks(
            Pin<InspectGetCb>(InspectGetHandler), Pin<InspectSetCb>(InspectSetHandler));
        _factoryPtr = Pin<FactoryDelegate>(CSharpFactory);
        _destroyFactoryPtr = Pin<VoidCb>(context => GCHandle.FromIntPtr(context).Free());
        _initialized = true;
    }

    /// <summary>Register a native component factory and its inspectable properties together.</summary>
    public static void RegisterType<T>(string typeName) where T : CSharpComponent, new()
    {
        if (string.IsNullOrEmpty(typeName))
            throw new ArgumentException("A component type needs a name.", nameof(typeName));
        Initialize();
        if (TerminCore.ComponentRegistryHas(typeName))
            throw new InvalidOperationException($"Component type '{typeName}' is already registered.");

        var registration = new Registration(typeName, () => new T());
        var descriptor = TerminCore.RuntimeTypeDescriptorCreate(typeName, "termin-csharp", "Component");
        if (descriptor == IntPtr.Zero)
            throw new InvalidOperationException($"Could not create runtime descriptor for '{typeName}'.");

        IntPtr inspect = IntPtr.Zero;
        var factory = new TerminCore.RuntimeOwnedFactory();
        try
        {
            inspect = TerminCore.CSharpInspectDescriptorCreate(typeName);
            if (inspect == IntPtr.Zero)
                throw new InvalidOperationException($"Could not create inspect descriptor for '{typeName}'.");

            foreach (var prop in typeof(T).GetProperties(BindingFlags.Public | BindingFlags.Instance))
            {
                var field = prop.GetCustomAttribute<InspectFieldAttribute>();
                if (field == null) continue;
                if (!TerminCore.CSharpInspectDescriptorAddField(inspect, field.Path, field.Label ?? field.Path,
                        field.Kind, field.Min, field.Max, field.Step))
                    throw new InvalidOperationException($"Could not stage inspect field '{typeName}.{field.Path}'.");
                registration.Fields.Add(field.Path, prop);
            }

            factory.Create = _factoryPtr;
            factory.DestroyContext = _destroyFactoryPtr;
            factory.Context = GCHandle.ToIntPtr(GCHandle.Alloc(registration));
            if (!TerminCore.ComponentTypeDescriptorAddFacet(
                    descriptor, ref factory, (int)ComponentKind.CSharp, false, null, null,
                    IntPtr.Zero, 0, IntPtr.Zero, 0))
                throw new InvalidOperationException($"Could not stage component facet for '{typeName}'.");

            // Both native calls consume their payload even on rejection.
            bool attached = TerminCore.CSharpInspectDescriptorAttach(inspect, descriptor);
            inspect = IntPtr.Zero;
            if (!attached)
                throw new InvalidOperationException($"Could not stage inspect facet for '{typeName}'.");
            bool committed = TerminCore.RuntimeTypeRegistryCommitDescriptor(descriptor);
            descriptor = IntPtr.Zero;
            if (!committed)
                throw new InvalidOperationException($"Could not commit runtime descriptor for '{typeName}'.");
        }
        finally
        {
            if (factory.Context != IntPtr.Zero) GCHandle.FromIntPtr(factory.Context).Free();
            if (inspect != IntPtr.Zero) TerminCore.CSharpInspectDescriptorDestroy(inspect);
            if (descriptor != IntPtr.Zero) TerminCore.RuntimeTypeDescriptorDestroy(descriptor);
        }
    }

    private static bool CSharpFactory(IntPtr context, IntPtr request, out IntPtr result)
    {
        result = IntPtr.Zero;
        GCHandle handle = default;
        IntPtr native = IntPtr.Zero;
        try
        {
            var type = (Registration)GCHandle.FromIntPtr(context).Target!;
            var instance = new Instance(type);
            handle = GCHandle.Alloc(instance);
            native = TerminCore.ComponentNewCSharp(GCHandle.ToIntPtr(handle), type.Name);
            if (native == IntPtr.Zero || (instance.Component is CSharpRenderLifecycleComponent &&
                    !TerminCore.ComponentInstallCSharpRenderLifecycle(native)))
                throw new InvalidOperationException($"Could not create native state for '{type.Name}'.");
            instance.Component.NativePtr = native;
            result = native;
            return true;
        }
        catch (Exception error)
        {
            if (native != IntPtr.Zero) TerminCore.ComponentFreeCSharp(native);
            if (handle.IsAllocated) handle.Free();
            Console.Error.WriteLine($"[Termin.Native] Component factory failed: {error}");
            return false;
        }
    }

    private static Instance Get(IntPtr handle) => (Instance)GCHandle.FromIntPtr(handle).Target!;

    private static void OnRefRelease(IntPtr handle)
    {
        Get(handle).Component.NativePtr = IntPtr.Zero;
        GCHandle.FromIntPtr(handle).Free();
    }

    // A managed exception must never unwind through the native scene loop.
    // Bind once, without allocating a closure on every update.
    private static IntPtr Bind(Action<CSharpComponent> invoke) =>
        Pin<VoidCb>(handle => Dispatch(handle, invoke, (component, call) => call(component)));

    private static IntPtr BindFloat(Action<CSharpComponent, float> invoke) =>
        Pin<FloatCb>((handle, dt) => Dispatch(handle, dt, invoke));

    private static IntPtr BindContext(Action<CSharpComponent, IntPtr> invoke) =>
        Pin<ContextCb>((handle, context) => Dispatch(handle, context, invoke));

    private static void Dispatch<T>(IntPtr handle, T argument, Action<CSharpComponent, T> invoke)
    {
        try { invoke(Get(handle).Component, argument); }
        catch (Exception error) { Console.Error.WriteLine($"[Termin.Native] Component callback failed: {error}"); }
    }

    private static IntPtr Pin<T>(T callback) where T : Delegate
    {
        _pinnedDelegates.Add(callback);
        return Marshal.GetFunctionPointerForDelegate(callback);
    }

    private static TcValue InspectGetHandler(IntPtr obj, IntPtr typeName, IntPtr path)
    {
        try
        {
            var instance = Get(obj);
            if (instance.Type.Fields.TryGetValue(Marshal.PtrToStringAnsi(path)!, out var property))
                return ToTcValue(property.GetValue(instance.Component));
        }
        catch (Exception error) { Console.Error.WriteLine($"[Termin.Native] Inspect getter failed: {error}"); }
        return TerminCore.ValueNil();
    }

    private static void InspectSetHandler(IntPtr obj, IntPtr typeName, IntPtr path, TcValue value, IntPtr context)
    {
        try
        {
            var instance = Get(obj);
            if (!instance.Type.Fields.TryGetValue(Marshal.PtrToStringAnsi(path)!, out var property) ||
                !property.CanWrite) return;
            var converted = FromTcValue(value, property.PropertyType);
            if (converted != null)
                property.SetValue(instance.Component, converted);
        }
        catch (Exception error) { Console.Error.WriteLine($"[Termin.Native] Inspect setter failed: {error}"); }
    }

    private static TcValue ToTcValue(object? value)
    {
        return value switch
        {
            bool b   => TerminCore.ValueBool(b),
            int i    => TerminCore.ValueInt(i),
            long l   => TerminCore.ValueInt(l),
            float f  => TerminCore.ValueFloat(f),
            double d => TerminCore.ValueDouble(d),
            string s => TerminCore.ValueString(s),
            _        => TerminCore.ValueNil(),
        };
    }

    private static object? FromTcValue(TcValue v, Type target)
    {
        if (target == typeof(double))
            return v.Type switch
            {
                TcValueType.Double => v.DoubleValue,
                TcValueType.Float  => (double)v.FloatValue,
                TcValueType.Int    => (double)v.IntValue,
                _ => null,
            };

        if (target == typeof(float))
            return v.Type switch
            {
                TcValueType.Float  => v.FloatValue,
                TcValueType.Double => (float)v.DoubleValue,
                TcValueType.Int    => (float)v.IntValue,
                _ => null,
            };

        if (target == typeof(int))
            return v.Type == TcValueType.Int ? (int)v.IntValue : (object?)null;

        if (target == typeof(long))
            return v.Type == TcValueType.Int ? v.IntValue : (object?)null;

        if (target == typeof(bool))
            return v.Type == TcValueType.Bool ? v.GetBool() : (object?)null;

        if (target == typeof(string))
            return v.Type == TcValueType.String ? v.GetString() : null;

        return null;
    }
}
