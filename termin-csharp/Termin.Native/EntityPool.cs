using System;
using System.Collections.Generic;
using System.Numerics;
using System.Runtime.InteropServices;

namespace Termin.Native;

/// <summary>
/// High-level wrapper for tc_entity_pool.
/// </summary>
public class EntityPool : IDisposable
{
    private readonly IntPtr _handle;
    private readonly TcEntityPoolHandle _poolHandle;
    private readonly bool _ownsHandle;
    private bool _disposed;

    private bool IsLive => !_disposed && _handle != IntPtr.Zero &&
        (!_poolHandle.IsValid || TerminCore.EntityPoolRegistryGet(_poolHandle) == _handle);

    // Hashes and equality must remain stable after disposal or slot reuse.
    internal (IntPtr Address, uint Index, uint Generation) Identity =>
        (_handle, _poolHandle.Index, _poolHandle.Generation);

    public IntPtr Handle => IsLive ? _handle : throw new ObjectDisposedException(nameof(EntityPool));
    public TcEntityPoolHandle PoolHandle => _poolHandle;

    public EntityPool(IntPtr handle, TcEntityPoolHandle poolHandle, bool ownsHandle = true)
    {
        _handle = handle;
        _poolHandle = poolHandle.IsValid ? poolHandle : TerminCore.EntityPoolRegistryFind(handle);
        _ownsHandle = ownsHandle;
    }

    /// <summary>
    /// Wrap an existing pool. Pools borrowed from a scene retain their slot
    /// and generation so this wrapper can detect when that scene closes.
    /// </summary>
    public EntityPool(IntPtr handle, bool ownsHandle)
        : this(handle, TcEntityPoolHandle.Invalid, ownsHandle) { }

    /// <summary>Create a registered pool owned by this wrapper.</summary>
    public static EntityPool Create(int initialCapacity = 16)
    {
        if (initialCapacity < 0)
            throw new ArgumentOutOfRangeException(nameof(initialCapacity));
        var slot = TerminCore.EntityPoolRegistryCreate((nuint)initialCapacity);
        if (!slot.IsValid)
            throw new InvalidOperationException("Failed to create a registered EntityPool");
        return new EntityPool(TerminCore.EntityPoolRegistryGet(slot), slot);
    }

    public int Count => (int)TerminCore.EntityPoolCount(Handle);

    /// <summary>
    /// Create a new entity with the given name.
    /// </summary>
    public Entity CreateEntity(string name)
    {
        var id = TerminCore.EntityPoolAlloc(Handle, name);
        return new Entity(this, id);
    }

    /// <summary>
    /// Create a new entity with the given name and UUID.
    /// </summary>
    public Entity CreateEntity(string name, string uuid)
    {
        var id = TerminCore.EntityPoolAllocWithUuid(Handle, name, uuid);
        return new Entity(this, id);
    }

    /// <summary>
    /// Get an Entity wrapper for an existing entity ID.
    /// </summary>
    public Entity GetEntity(TcEntityId id)
    {
        return new Entity(this, id);
    }

    public void DestroyEntity(TcEntityId id)
    {
        TerminCore.EntityPoolFree(Handle, id);
    }

    public bool IsAlive(TcEntityId id)
    {
        return IsLive && TerminCore.EntityPoolAlive(_handle, id);
    }

    public string? GetName(TcEntityId id)
    {
        var ptr = TerminCore.EntityPoolName(Handle, id);
        return Marshal.PtrToStringUTF8(ptr);
    }

    public void SetName(TcEntityId id, string name)
    {
        TerminCore.EntityPoolSetName(Handle, id, name);
    }

    // Transform
    public Vector3 GetPosition(TcEntityId id)
    {
        var xyz = new double[3];
        TerminCore.EntityPoolGetLocalPosition(Handle, id, xyz);
        return new Vector3((float)xyz[0], (float)xyz[1], (float)xyz[2]);
    }

    public void SetPosition(TcEntityId id, Vector3 pos)
    {
        var xyz = new double[] { pos.X, pos.Y, pos.Z };
        TerminCore.EntityPoolSetLocalPosition(Handle, id, xyz);
    }

    public Quaternion GetRotation(TcEntityId id)
    {
        var xyzw = new double[4];
        TerminCore.EntityPoolGetLocalRotation(Handle, id, xyzw);
        return new Quaternion((float)xyzw[0], (float)xyzw[1], (float)xyzw[2], (float)xyzw[3]);
    }

    public void SetRotation(TcEntityId id, Quaternion rot)
    {
        var xyzw = new double[] { rot.X, rot.Y, rot.Z, rot.W };
        TerminCore.EntityPoolSetLocalRotation(Handle, id, xyzw);
    }

    public Vector3 GetScale(TcEntityId id)
    {
        var xyz = new double[3];
        TerminCore.EntityPoolGetLocalScale(Handle, id, xyz);
        return new Vector3((float)xyz[0], (float)xyz[1], (float)xyz[2]);
    }

    public void SetScale(TcEntityId id, Vector3 scale)
    {
        var xyz = new double[] { scale.X, scale.Y, scale.Z };
        TerminCore.EntityPoolSetLocalScale(Handle, id, xyz);
    }

    public Matrix4x4 GetWorldMatrix(TcEntityId id)
    {
        var m = new double[16];
        TerminCore.EntityPoolGetWorldMatrix(Handle, id, m);
        return new Matrix4x4(
            (float)m[0], (float)m[1], (float)m[2], (float)m[3],
            (float)m[4], (float)m[5], (float)m[6], (float)m[7],
            (float)m[8], (float)m[9], (float)m[10], (float)m[11],
            (float)m[12], (float)m[13], (float)m[14], (float)m[15]
        );
    }

    public void UpdateTransforms()
    {
        TerminCore.EntityPoolUpdateTransforms(Handle);
    }

    /// <summary>
    /// Get all entities as Entity wrappers.
    /// Uses native iteration to correctly handle any generation value.
    /// </summary>
    public IEnumerable<Entity> GetAllEntities()
    {
        var capacity = (uint)TerminCore.EntityPoolCapacity(Handle);
        for (uint i = 0; i < capacity; i++)
        {
            var id = TerminCore.EntityPoolIdAt(Handle, i);
            if (id.IsValid)
            {
                yield return new Entity(this, id);
            }
        }
    }

    /// <summary>
    /// Delete an entity.
    /// </summary>
    public void DeleteEntity(TcEntityId id)
    {
        TerminCore.EntityPoolFree(Handle, id);
    }

    // Layer
    public ulong GetLayer(TcEntityId id) => TerminCore.EntityPoolLayer(Handle, id);
    public void SetLayer(TcEntityId id, ulong layer) => TerminCore.EntityPoolSetLayer(Handle, id, layer);

    // Children
    public int GetChildrenCount(TcEntityId id) => (int)TerminCore.EntityPoolChildrenCount(Handle, id);
    public TcEntityId GetChildAt(TcEntityId id, int index) => TerminCore.EntityPoolChildAt(Handle, id, (nuint)index);

    public List<Entity> GetDirectChildren(TcEntityId parentId)
    {
        var children = new List<Entity>();
        int count = GetChildrenCount(parentId);
        for (int i = 0; i < count; i++)
        {
            var childId = GetChildAt(parentId, i);
            if (IsAlive(childId))
                children.Add(new Entity(this, childId));
        }
        return children;
    }

    // Flags
    public bool IsVisible(TcEntityId id) => TerminCore.EntityPoolVisible(Handle, id);
    public void SetVisible(TcEntityId id, bool v) => TerminCore.EntityPoolSetVisible(Handle, id, v);

    public bool IsEnabled(TcEntityId id) => TerminCore.EntityPoolEnabled(Handle, id);
    public void SetEnabled(TcEntityId id, bool v) => TerminCore.EntityPoolSetEnabled(Handle, id, v);

    // Hierarchy
    public TcEntityId GetParent(TcEntityId id) => TerminCore.EntityPoolParent(Handle, id);
    public void SetParent(TcEntityId id, TcEntityId parent) => TerminCore.EntityPoolSetParent(Handle, id, parent);

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        if (_ownsHandle && _handle != IntPtr.Zero)
        {
            if (!_poolHandle.IsValid)
                TerminCore.EntityPoolDestroy(_handle);
            else if (TerminCore.EntityPoolRegistryGet(_poolHandle) == _handle)
                TerminCore.EntityPoolRegistryDestroy(_poolHandle);
        }
        GC.SuppressFinalize(this);
    }

    ~EntityPool() => Dispose();
}
