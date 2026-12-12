using Termin.Native;

internal static class EntityPoolTests
{
    public static void Run()
    {
        using var owned = EntityPool.Create();
        var pool = owned.PoolHandle;
        var entity = owned.CreateEntity("Standalone");
        using var alias = new EntityPool(owned.Handle, ownsHandle: false);
        var other = alias.GetEntity(entity.Id);
        int hash = entity.GetHashCode();
        if (!other.IsValid || other != entity || hash != other.GetHashCode())
            throw new InvalidOperationException("Two wrappers of the same pool disagree on entity identity.");
        owned.Dispose();
        owned.Dispose();
        if (TerminCore.EntityPoolRegistryGet(pool) != IntPtr.Zero)
            throw new InvalidOperationException("Dispose left a dead pool in the registry.");
        if (entity.IsValid || other.IsValid || hash != entity.GetHashCode() || entity != other)
            throw new InvalidOperationException("Pool disposal changed entity identity or left a live handle.");

        using var replacement = EntityPool.Create();
        var fresh = replacement.CreateEntity("Replacement");
        if (pool.Index != replacement.PoolHandle.Index || pool.Generation == replacement.PoolHandle.Generation ||
            !fresh.IsValid || other.IsValid || entity == fresh)
            throw new InvalidOperationException("Reusing the pool slot revived a stale entity.");

        var scene = new Scene("Borrowed pool");
        var old = scene.Entities.CreateEntity("Scene entity");
        var scenePool = scene.Entities.PoolHandle;
        if (!scenePool.IsValid || TerminCore.EntityPoolRegistryGet(scenePool) != scene.Entities.Handle)
            throw new InvalidOperationException("A scene wrapper lost its pool generation.");
        scene.Dispose();
        if (old.IsValid || TerminCore.EntityPoolRegistryGet(scenePool) != IntPtr.Zero)
            throw new InvalidOperationException("Released scene left a live pool.");
        try
        {
            _ = old.Position;
            throw new InvalidOperationException("A disposed pool allowed access to native data.");
        }
        catch (ObjectDisposedException) { }
    }
}
