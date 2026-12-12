using System;
using System.Runtime.InteropServices;
using System.Text;

namespace Termin.Native;

/// <summary>
/// Component kind - distinguishes native vs external (scripted) components.
/// </summary>
public enum ComponentKind
{
    Cxx = 0,
    Python = 1,
    CSharp = 2
}

/// <summary>
/// Non-owning reference to a tc_component.
/// Allows working with components without requiring bindings for their specific type.
/// Similar to TcComponentRef in Python bindings.
/// </summary>
public readonly struct ComponentRef
{
    private readonly IntPtr _ptr;

    /// <summary>
    /// The underlying tc_component pointer.
    /// </summary>
    public IntPtr Ptr => _ptr;

    /// <summary>
    /// Create component reference from pointer.
    /// </summary>
    public ComponentRef(IntPtr ptr)
    {
        _ptr = ptr;
    }

    /// <summary>
    /// True for a non-null pointer. This borrowed reference cannot detect
    /// removal of its component or destruction of the owning scene.
    /// </summary>
    public bool IsValid => _ptr != IntPtr.Zero;

    /// <summary>
    /// Get the component type name.
    /// </summary>
    public string? TypeName
    {
        get
        {
            if (_ptr == IntPtr.Zero) return null;
            var namePtr = TerminCore.ComponentGetTypeName(_ptr);
            return Marshal.PtrToStringUTF8(namePtr);
        }
    }

    /// <summary>
    /// Get or set whether the component is enabled.
    /// </summary>
    public bool Enabled
    {
        get => _ptr != IntPtr.Zero && TerminCore.ComponentGetEnabled(_ptr);
        set
        {
            if (_ptr != IntPtr.Zero)
                TerminCore.ComponentSetEnabled(_ptr, value);
        }
    }

    /// <summary>
    /// Get or set whether the component is active in editor.
    /// </summary>
    public bool ActiveInEditor
    {
        get => _ptr != IntPtr.Zero && TerminCore.ComponentGetActiveInEditor(_ptr);
        set
        {
            if (_ptr != IntPtr.Zero)
                TerminCore.ComponentSetActiveInEditor(_ptr, value);
        }
    }

    /// <summary>
    /// True if the native drawable capability is attached, even while disabled.
    /// </summary>
    public bool IsDrawable => _ptr != IntPtr.Zero && TerminCore.ComponentGetIsDrawable(_ptr);

    /// <summary>
    /// True if the native input capability is attached, even while disabled.
    /// </summary>
    public bool IsInputHandler => _ptr != IntPtr.Zero && TerminCore.ComponentGetIsInputHandler(_ptr);

    /// <summary>
    /// Get the component kind (Native or External).
    /// </summary>
    public ComponentKind Kind
    {
        get
        {
            if (_ptr == IntPtr.Zero) return ComponentKind.Cxx;
            return (ComponentKind)TerminCore.ComponentGetKind(_ptr);
        }
    }

    /// <summary>
    /// Get the owner entity as Entity struct.
    /// Returns default Entity if component has no owner.
    /// </summary>
    public Entity GetEntity(EntityPool pool)
    {
        if (_ptr == IntPtr.Zero) return default;
        var owner = TerminCore.ComponentGetOwner(_ptr);
        return new Entity(pool, owner.Id);
    }

    /// <summary>
    /// Get the owner entity ID.
    /// </summary>
    public TcEntityId OwnerEntityId
    {
        get
        {
            if (_ptr == IntPtr.Zero)
                return TcEntityId.Invalid;
            return TerminCore.ComponentGetOwner(_ptr).Id;
        }
    }

    // ========================================================================
    // Field Access (Inspect System)
    // ========================================================================

    /// <summary>
    /// Set a field by path. Supports int, long, float, double, bool, string.
    /// For mesh/material handles, use SetFieldMesh/SetFieldMaterial.
    /// Note: scene parameter is currently unused, pass null.
    /// </summary>
    public void SetField(string path, object value, Scene? scene = null)
    {
        if (_ptr == IntPtr.Zero || path == null) return;
        var scenePtr = IntPtr.Zero;

        switch (value)
        {
            case bool b:
                TerminCore.ComponentSetFieldBool(_ptr, path, b, scenePtr);
                break;
            case int i:
                TerminCore.ComponentSetFieldInt(_ptr, path, i, scenePtr);
                break;
            case long l:
                TerminCore.ComponentSetFieldInt(_ptr, path, l, scenePtr);
                break;
            case float f:
                TerminCore.ComponentSetFieldFloat(_ptr, path, f, scenePtr);
                break;
            case double d:
                TerminCore.ComponentSetFieldDouble(_ptr, path, d, scenePtr);
                break;
            case string s:
                TerminCore.ComponentSetFieldString(_ptr, path, s, scenePtr);
                break;
            case TcMeshHandle mh:
                SetFieldMesh(path, mh, scene);
                break;
            case TcMaterialHandle matH:
                SetFieldMaterial(path, matH, scene);
                break;
            case TcVec3 v3:
                TerminCore.ComponentSetFieldVec3(_ptr, path, v3, scenePtr);
                break;
            case TcQuat q:
                TerminCore.ComponentSetFieldQuat(_ptr, path, q, scenePtr);
                break;
            default:
                throw new ArgumentException($"Unsupported field type: {value.GetType().Name}");
        }
    }

    /// <summary>
    /// Set a mesh field by handle.
    /// </summary>
    public void SetFieldMesh(string path, TcMeshHandle handle, Scene? scene = null)
    {
        if (_ptr == IntPtr.Zero) return;
        var uuid = PtrToString(TerminCore.MeshGetUuidStr(handle));
        if (string.IsNullOrEmpty(uuid)) return;

        var name = PtrToString(TerminCore.MeshGetNameStr(handle));
        SetFieldAssetRef(path, uuid, name);
    }

    /// <summary>
    /// Set a material field by handle.
    /// </summary>
    public void SetFieldMaterial(string path, TcMaterialHandle handle, Scene? scene = null)
    {
        if (_ptr == IntPtr.Zero) return;
        var uuid = PtrToString(TerminCore.MaterialGetUuidStr(handle));
        if (string.IsNullOrEmpty(uuid)) return;

        var name = PtrToString(TerminCore.MaterialGetNameStr(handle));
        SetFieldAssetRef(path, uuid, name);
    }

    private void SetFieldAssetRef(string path, string uuid, string? name)
    {
        var value = TerminCore.ValueDictNew();
        try
        {
            TerminCore.ValueDictSet(ref value, "uuid", TerminCore.ValueString(uuid));
            if (!string.IsNullOrEmpty(name))
                TerminCore.ValueDictSet(ref value, "name", TerminCore.ValueString(name));
            TerminCore.ComponentInspectSet(_ptr, path, value, IntPtr.Zero);
        }
        finally
        {
            TerminCore.ValueFree(ref value);
        }
    }

    private static string? PtrToString(IntPtr ptr)
    {
        return ptr == IntPtr.Zero ? null : Marshal.PtrToStringUTF8(ptr);
    }

    /// <summary>
    /// Get a vec3 field value.
    /// </summary>
    public TcVec3 GetFieldVec3(string path)
    {
        if (_ptr == IntPtr.Zero) return new TcVec3(0, 0, 0);
        TerminCore.ComponentGetFieldVec3(_ptr, path, out var value);
        return value;
    }

    /// <summary>
    /// Set a vec3 field value.
    /// </summary>
    public void SetFieldVec3(string path, TcVec3 value, Scene? scene = null)
    {
        if (_ptr == IntPtr.Zero) return;
        TerminCore.ComponentSetFieldVec3(_ptr, path, value, IntPtr.Zero);
    }

    /// <summary>
    /// Get a quaternion field value.
    /// </summary>
    public TcQuat GetFieldQuat(string path)
    {
        if (_ptr == IntPtr.Zero) return new TcQuat(0, 0, 0, 1);
        TerminCore.ComponentGetFieldQuat(_ptr, path, out var value);
        return value;
    }

    /// <summary>
    /// Set a quaternion field value.
    /// </summary>
    public void SetFieldQuat(string path, TcQuat value, Scene? scene = null)
    {
        if (_ptr == IntPtr.Zero) return;
        TerminCore.ComponentSetFieldQuat(_ptr, path, value, IntPtr.Zero);
    }

    /// <summary>
    /// Get an integer field value.
    /// </summary>
    public long GetFieldInt(string path)
    {
        if (_ptr == IntPtr.Zero) return 0;
        return TerminCore.ComponentGetFieldInt(_ptr, path);
    }

    /// <summary>
    /// Get a float field value.
    /// </summary>
    public float GetFieldFloat(string path)
    {
        if (_ptr == IntPtr.Zero) return 0f;
        return TerminCore.ComponentGetFieldFloat(_ptr, path);
    }

    /// <summary>
    /// Get a double field value.
    /// </summary>
    public double GetFieldDouble(string path)
    {
        if (_ptr == IntPtr.Zero) return 0.0;
        return TerminCore.ComponentGetFieldDouble(_ptr, path);
    }

    /// <summary>
    /// Get a boolean field value.
    /// </summary>
    public bool GetFieldBool(string path)
    {
        if (_ptr == IntPtr.Zero) return false;
        return TerminCore.ComponentGetFieldBool(_ptr, path);
    }

    /// <summary>
    /// Get a string field value.
    /// </summary>
    public string? GetFieldString(string path)
    {
        if (_ptr == IntPtr.Zero) return null;
        nuint byteCount = TerminCore.ComponentGetFieldStringBuffer(_ptr, path, Array.Empty<byte>(), 0);
        if (byteCount == 0) return string.Empty;

        int length = checked((int)byteCount);
        var buffer = new byte[length + 1];
        TerminCore.ComponentGetFieldStringBuffer(_ptr, path, buffer, (nuint)buffer.Length);
        return Encoding.UTF8.GetString(buffer, 0, length);
    }

    // ========================================================================
    // Field Copy (via inspect round-trip)
    // ========================================================================

    /// <summary>
    /// Copy a field value from another component via the inspect system.
    /// Works for all field types including mesh and material handles.
    /// </summary>
    public void CopyFieldFrom(ComponentRef source, string path)
    {
        if (_ptr == IntPtr.Zero || source._ptr == IntPtr.Zero) return;
        var value = TerminCore.ComponentInspectGet(source._ptr, path);
        TerminCore.ComponentInspectSet(_ptr, path, value, IntPtr.Zero);
        TerminCore.ValueFree(ref value);
    }

    // ========================================================================
    // Equality
    // ========================================================================

    public override bool Equals(object? obj)
    {
        return obj is ComponentRef other && _ptr == other._ptr;
    }

    public override int GetHashCode() => _ptr.GetHashCode();

    public static bool operator ==(ComponentRef left, ComponentRef right) => left._ptr == right._ptr;
    public static bool operator !=(ComponentRef left, ComponentRef right) => left._ptr != right._ptr;

    public override string ToString()
    {
        if (!IsValid) return "ComponentRef(invalid)";
        return $"ComponentRef({TypeName})";
    }

    // ========================================================================
    // Implicit conversions
    // ========================================================================

    public static implicit operator IntPtr(ComponentRef r) => r._ptr;
    public static implicit operator ComponentRef(IntPtr ptr) => new(ptr);
}
