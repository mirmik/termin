using System;
using System.Numerics;

namespace Termin.Native;

public enum TransformGizmoMode
{
    /// <summary>Translate in world XY and rotate around world Z.</summary>
    Floor,
    /// <summary>Translate and rotate around all world axes.</summary>
    Free,
}

public readonly struct TransformGizmoPose
{
    public TransformGizmoPose(Vector3 position, Quaternion rotation)
    {
        Position = position;
        Rotation = rotation;
    }

    public Vector3 Position { get; }
    public Quaternion Rotation { get; }
}

public readonly struct TransformGizmoEdit
{
    internal TransformGizmoEdit(TransformGizmoPose before, TransformGizmoPose after)
    {
        Before = before;
        After = after;
    }

    public TransformGizmoPose Before { get; }
    public TransformGizmoPose After { get; }
    public bool HasChanged => Before.Position != After.Position || Before.Rotation != After.Rotation;
}

/// <summary>A native transform overlay for one render pipeline and viewport.</summary>
/// <remarks>Use and dispose the gizmo on the thread that renders the viewport.</remarks>
public sealed class TransformGizmo : IDisposable
{
    private readonly TransformGizmoBinding _native;
    private TransformGizmoPose _pose;
    private Vector3 _pivot;
    private Quaternion _pivotRotation;
    private TransformGizmoMode _mode;
    private bool _disposed;

    /// <summary>Append a gizmo pass to the pipeline. Present or export <paramref name="output"/>.</summary>
    /// <param name="pipeline">The viewport's pipeline, with its scene passes already attached.</param>
    /// <param name="input">A rendered color resource with a depth attachment. The gizmo pass clears depth.</param>
    /// <param name="output">The resource name after the gizmo pass, distinct from <paramref name="input"/>.</param>
    public TransformGizmo(RenderPipeline pipeline, string input = "color", string output = "gizmo_color")
    {
        if (pipeline == null) throw new ArgumentNullException(nameof(pipeline));
        if (input == null) throw new ArgumentNullException(nameof(input));
        if (output == null) throw new ArgumentNullException(nameof(output));
        _native = new TransformGizmoBinding();
        if (!_native.attach(pipeline, input, output))
        {
            _native.Dispose();
            throw new InvalidOperationException("Could not attach the transform gizmo. See the native log.");
        }
    }

    public TransformGizmoPose? PreviewPose { get; private set; }
    public bool IsDragging { get; private set; }

    /// <summary>Set or update the selected object's world pose and optional world-space pivot.</summary>
    /// <remarks>Call after ending or cancelling any drag. The handles are pickable after the next render.</remarks>
    public void SetTarget(TransformGizmoPose pose, TransformGizmoMode mode, Vector3? worldPivot = null)
    {
        CheckTargetChange();
        if (mode != TransformGizmoMode.Floor && mode != TransformGizmoMode.Free)
            throw new ArgumentOutOfRangeException(nameof(mode));
        Vector3 pivot = worldPivot ?? pose.Position;
        if (!IsFinite(pose.Position) || !IsFinite(pivot))
            throw new ArgumentException("The pose position and pivot must be finite.");
        float lengthSquared = pose.Rotation.LengthSquared();
        if (!(lengthSquared > 0) || !float.IsFinite(lengthSquared))
            throw new ArgumentException("The pose rotation must be a finite nonzero quaternion.", nameof(pose));

        Quaternion rotation = Quaternion.Normalize(pose.Rotation);
        using var nativePivot = new Vec3(pivot.X, pivot.Y, pivot.Z);
        using var nativeRotation = new Quat(rotation.X, rotation.Y, rotation.Z, rotation.W);
        _native.set_target(nativePivot, nativeRotation, mode == TransformGizmoMode.Floor);
        _pose = pose;
        _pivot = pivot;
        _pivotRotation = rotation;
        _mode = mode;
        PreviewPose = _pose;
    }

    public void ClearTarget()
    {
        CheckTargetChange();
        _native.clear_target();
        PreviewPose = null;
    }

    /// <summary>Start a primary-button drag if a handle is hit. Capture the pointer on success.</summary>
    /// <param name="pointer">Viewport coordinates from the top left, with (1, 1) at the bottom right.</param>
    public bool BeginDrag(Vector2 pointer)
    {
        CheckDisposed();
        if (IsDragging)
            return false;
        IsDragging = _native.pointer_down(pointer.X, pointer.Y);
        return IsDragging;
    }

    /// <summary>Update hover or the captured drag. A captured drag accepts coordinates outside the viewport.</summary>
    public bool MovePointer(Vector2 pointer)
    {
        CheckDisposed();
        bool handled = _native.pointer_move(pointer.X, pointer.Y);
        if (IsDragging)
            PreviewPose = ReadPose(out _, out _);
        return handled;
    }

    /// <summary>Clear hover when the pointer leaves the viewport, keeping any captured drag.</summary>
    public void LeaveViewport()
    {
        CheckDisposed();
        _native.pointer_leave();
    }

    /// <summary>Finish the gesture and return both poses for one document edit.</summary>
    public TransformGizmoEdit? EndDrag(Vector2 pointer)
    {
        CheckDisposed();
        if (!IsDragging)
            return null;
        _native.pointer_move(pointer.X, pointer.Y);
        var after = ReadPose(out Vector3 pivot, out Quaternion pivotRotation);
        _native.release();
        var edit = new TransformGizmoEdit(_pose, after);
        _pose = after;
        _pivot = pivot;
        _pivotRotation = pivotRotation;
        PreviewPose = after;
        IsDragging = false;
        return edit;
    }

    /// <summary>Cancel the gesture and return the pose to restore in the application preview.</summary>
    public TransformGizmoPose? CancelDrag()
    {
        CheckDisposed();
        if (!IsDragging)
            return null;
        _native.cancel();
        IsDragging = false;
        PreviewPose = _pose;
        return _pose;
    }

    private TransformGizmoPose ReadPose(out Vector3 pivot, out Quaternion pivotRotation)
    {
        using var currentPivot = _native.pivot();
        using var currentRotation = _native.rotation();
        pivot = new Vector3((float)currentPivot.x, (float)currentPivot.y, (float)currentPivot.z);
        pivotRotation = new Quaternion(
            (float)currentRotation.x, (float)currentRotation.y, (float)currentRotation.z, (float)currentRotation.w);
        Quaternion rotation = _pose.Rotation;
        Vector3 position = _pose.Position + (pivot - _pivot);
        if (pivotRotation != _pivotRotation)
        {
            rotation = pivotRotation;
            Vector3 offset = _pose.Position - _pivot;
            Quaternion delta = rotation * Quaternion.Conjugate(_pivotRotation);
            position += Vector3.Transform(offset, delta) - offset;
        }
        if (_mode == TransformGizmoMode.Floor)
            position.Z = _pose.Position.Z;
        return new TransformGizmoPose(position, rotation);
    }

    private static bool IsFinite(Vector3 point) =>
        float.IsFinite(point.X) && float.IsFinite(point.Y) && float.IsFinite(point.Z);

    private void CheckTargetChange()
    {
        CheckDisposed();
        if (IsDragging)
            throw new InvalidOperationException("End or cancel the current drag before changing targets.");
    }

    private void CheckDisposed()
    {
        if (_disposed) throw new ObjectDisposedException(nameof(TransformGizmo));
    }

    public void Dispose()
    {
        if (_disposed) return;
        _native.detach();
        _native.Dispose();
        PreviewPose = null;
        IsDragging = false;
        _disposed = true;
    }
}
