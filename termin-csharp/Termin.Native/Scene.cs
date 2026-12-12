using System;
namespace Termin.Native;

/// <summary>Scene lifecycle modes defined by tc_scene_mode.</summary>
public enum SceneMode
{
    Inactive = 0,
    Stop = 1,
    Play = 2,
}

/// <summary>
/// High-level wrapper for tc_scene (handle-based).
/// </summary>
public class Scene : IDisposable
{
    private TcSceneHandle _handle;
    private bool _disposed;

    public TcSceneHandle Handle => _handle;
    public EntityPool Entities { get; }

    public Scene()
    {
        _handle = TerminCore.SceneNew();
        var poolHandle = TerminCore.SceneEntityPool(_handle);
        Entities = new EntityPool(poolHandle, ownsHandle: false);
    }

    public Scene(string name)
    {
        _handle = TerminCore.SceneNewNamed(name);
        var poolHandle = TerminCore.SceneEntityPool(_handle);
        Entities = new EntityPool(poolHandle, ownsHandle: false);
    }

    public bool IsAlive => TerminCore.SceneAlive(_handle);

    public SceneMode Mode
    {
        get => TerminCore.SceneGetMode(_handle);
        set => TerminCore.SceneSetMode(_handle, value);
    }

    public bool IsActive => TerminCore.SceneIsActive(_handle);
    public bool IsPlaying => TerminCore.SceneIsPlaying(_handle);

    public void Update(double dt)
    {
        TerminCore.SceneUpdate(_handle, dt);
    }

    public void EditorUpdate(double dt)
    {
        TerminCore.SceneEditorUpdate(_handle, dt);
    }

    public int EntityCount => (int)TerminCore.SceneEntityCount(_handle);

    /// <summary>
    /// Serializes scene to JSON string (entities, components, settings).
    /// Uses the native engine's inspect-based serialization.
    /// </summary>
    public string ToJson()
    {
        var swigHandle = SwigHelpers.ToSwigSceneHandle(_handle);
        return termin.scene_to_json(swigHandle);
    }

    /// <summary>
    /// Loads entities and settings from JSON into this scene.
    /// Takes the scene object with its entities array. Returns the total
    /// entity count after the call, or -1 for an invalid scene handle.
    /// </summary>
    public int FromJson(string json)
    {
        var swigHandle = SwigHelpers.ToSwigSceneHandle(_handle);
        return termin.scene_from_json(swigHandle, json);
    }

    /// <summary>
    /// Serializes a single entity and its entire subtree to JSON string.
    /// </summary>
    public string SubtreeToJson(Entity entity)
    {
        var swigHandle = SwigHelpers.ToSwigSceneHandle(_handle);
        return termin.entity_subtree_to_json(swigHandle, entity.Id.Index, entity.Id.Generation);
    }

    /// <summary>
    /// Gets the scene-owned collision world, creating it on first access.
    /// </summary>
    public IntPtr CollisionWorldPtr => _handle.IsValid ? TerminCore.CollisionWorldEnsureScene(_handle) : IntPtr.Zero;

    /// <summary>
    /// Gets the number of colliders in the collision world.
    /// </summary>
    public int CollisionWorldSize => TerminCore.CollisionWorldSize(CollisionWorldPtr);

    public void Dispose()
    {
        if (!_disposed && _handle.IsValid)
        {
            TerminCore.SceneFree(_handle);
            Entities.Dispose();
            _handle = TcSceneHandle.Invalid;
            _disposed = true;
        }
        GC.SuppressFinalize(this);
    }

    ~Scene() => Dispose();
}
