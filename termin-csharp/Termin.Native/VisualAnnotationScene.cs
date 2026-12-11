using System;
using System.Buffers;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Text;

namespace Termin.Native;

/// <summary>A drawing command with local 3D anchors, dimensions in DIPs, and straight sRGB color packed as 0xRRGGBBAA.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly struct VisualAnnotation3D
{
    private readonly uint _kind;
    internal readonly uint Rgba;
    internal readonly Vector3 Anchor;
    private readonly Vector3 _b, _c, _d;
    internal readonly float WidthDip;
    private readonly float _radiusDip, _headDip;

    private VisualAnnotation3D(uint kind, uint rgba, Vector3 anchor, Vector3 b = default,
        Vector3 c = default, Vector3 d = default, float width = 0, float radius = 0, float head = 0)
    {
        _kind = kind;
        Rgba = rgba;
        Anchor = anchor;
        _b = b;
        _c = c;
        _d = d;
        WidthDip = width;
        _radiusDip = radius;
        _headDip = head;
    }

    public static VisualAnnotation3D Line(Vector3 a, Vector3 b, uint rgba, float widthDip) =>
        new(0, rgba, a, b, width: widthDip);

    public static VisualAnnotation3D Arrow(Vector3 a, Vector3 b, uint rgba, float widthDip, float headDip) =>
        new(1, rgba, a, b, width: widthDip, head: headDip);

    public static VisualAnnotation3D Disc(Vector3 center, uint rgba, float radiusDip) =>
        new(2, rgba, center, radius: radiusDip);

    public static VisualAnnotation3D Ring(Vector3 center, uint rgba, float radiusDip, float widthDip) =>
        new(3, rgba, center, width: widthDip, radius: radiusDip);

    public static VisualAnnotation3D Quad(Vector3 a, Vector3 b, Vector3 c, Vector3 d, uint rgba) =>
        new(4, rgba, a, b, c, d);

    /// <summary>A screen-aligned label. The offset locates its left baseline, with X right and Y down.</summary>
    public static VisualAnnotationCommand3D Text(Vector3 anchor, string text, uint rgba, float fontSizeDip, Vector2 offsetDip)
    {
        if (text == null) throw new ArgumentNullException(nameof(text));
        if (text.Length == 0) throw new ArgumentException("The label must contain text.", nameof(text));
        return new VisualAnnotationCommand3D(new VisualAnnotation3D(0, rgba, anchor, width: fontSizeDip), text, offsetDip);
    }
}

/// <summary>A geometry or text command in an ordered mixed annotation batch.</summary>
public readonly struct VisualAnnotationCommand3D
{
    internal readonly VisualAnnotation3D Geometry;
    internal readonly string? TextContent;
    internal readonly Vector2 TextOffset;

    internal VisualAnnotationCommand3D(VisualAnnotation3D geometry, string? text = null, Vector2 textOffset = default)
    {
        Geometry = geometry;
        TextContent = text;
        TextOffset = textOffset;
    }

    public static implicit operator VisualAnnotationCommand3D(VisualAnnotation3D geometry) => new(geometry);
}

[StructLayout(LayoutKind.Sequential)]
internal readonly struct AnnotationText
{
    private readonly Vector3 _anchor;
    private readonly uint _rgba;
    private readonly float _sizeDip;
    private readonly Vector2 _offsetDip;
    private readonly nuint _beforeShape;
    private readonly nuint _utf8Offset;
    private readonly nuint _utf8Length;

    internal AnnotationText(VisualAnnotationCommand3D command, int beforeShape, int offset, int length)
    {
        _anchor = command.Geometry.Anchor;
        _rgba = command.Geometry.Rgba;
        _sizeDip = command.Geometry.WidthDip;
        _offsetDip = command.TextOffset;
        _beforeShape = (nuint)beforeShape;
        _utf8Offset = (nuint)offset;
        _utf8Length = (nuint)length;
    }
}

[StructLayout(LayoutKind.Sequential)]
internal readonly struct AnnotationItemHandle
{
    internal readonly ulong SceneId;
    internal readonly uint Index;
    internal readonly uint Generation;
}

/// <summary>Ordered VisualScene3D annotations. Create, edit, paint and dispose on the rendering thread.</summary>
public sealed class VisualAnnotationScene : IDisposable
{
    private readonly VisualSceneNativeHandle _scene;
    private readonly VisualAnnotationBatch _first;
    private bool _disposed;

    public VisualAnnotationScene()
    {
        _scene = AnnotationNative.CreateScene();
        if (!_scene.IsValid)
            throw new InvalidOperationException("Could not create the visual annotation scene.");
        try
        {
            _first = CreateBatch();
        }
        catch
        {
            Dispose();
            throw;
        }
    }

    internal VisualSceneNativeHandle Handle => _disposed
        ? throw new ObjectDisposedException(nameof(VisualAnnotationScene)) : _scene;

    /// <summary>Append a retained batch in paint order. Its lifetime is tied to this scene.</summary>
    public VisualAnnotationBatch CreateBatch()
    {
        var item = AnnotationNative.CreateItem(Handle);
        if (item.SceneId == 0)
            throw new InvalidOperationException("Could not create the annotation item.");
        return new VisualAnnotationBatch(this, item);
    }

    /// <summary>Replace the first batch. Additional batches retain their contents and order.</summary>
    public void SetCommands(ReadOnlySpan<VisualAnnotation3D> commands) => _first.SetCommands(commands);

    /// <summary>Replace the first batch with geometry and text in painter order.</summary>
    public void SetCommandsWithText(ReadOnlySpan<VisualAnnotationCommand3D> commands) => _first.SetCommandsWithText(commands);

    /// <summary>Borrow the scene for a framegraph pass. Keep it alive while rendering with the pass.</summary>
    public void Bind(AnnotationPass pass, float pixelsPerDip)
    {
        if (pass == null)
            throw new ArgumentNullException(nameof(pass));
        if (!(pixelsPerDip > 0) || float.IsInfinity(pixelsPerDip))
            throw new ArgumentOutOfRangeException(nameof(pixelsPerDip));
        var scene = Handle;
        if (!pass.set_scene(scene.Index, scene.Generation, pixelsPerDip))
            throw new InvalidOperationException("Could not bind the annotation scene to the render pass.");
    }

    /// <summary>Bind the scene and borrow the host's font atlas for text. Keep the host alive while rendering.</summary>
    public void Bind(AnnotationPass pass, float pixelsPerDip, GpuHost fontHost)
    {
        if (fontHost == null) throw new ArgumentNullException(nameof(fontHost));
        Bind(pass, pixelsPerDip);
        pass.set_font_host(fontHost);
    }

    public void Dispose()
    {
        if (_disposed)
            return;
        AnnotationNative.DestroyScene(_scene);
        _disposed = true;
    }
}

public sealed class VisualAnnotationBatch
{
    private readonly VisualAnnotationScene _scene;
    private readonly AnnotationItemHandle _item;

    internal VisualAnnotationBatch(VisualAnnotationScene scene, AnnotationItemHandle item)
    {
        _scene = scene;
        _item = item;
    }

    /// <summary>Replace this batch atomically. The native scene copies the commands.</summary>
    public unsafe void SetCommands(ReadOnlySpan<VisualAnnotation3D> commands)
    {
        fixed (VisualAnnotation3D* first = commands)
        {
            if (!AnnotationNative.SetCommands(_scene.Handle, _item, first, (nuint)commands.Length))
                throw new InvalidOperationException("Could not update the annotation batch. See the native log.");
        }
    }

    /// <summary>Replace the batch atomically. The native scene copies the commands and UTF-8 bytes.</summary>
    public unsafe void SetCommandsWithText(ReadOnlySpan<VisualAnnotationCommand3D> commands)
    {
        var scene = _scene.Handle;
        int labelCount = 0, utf8Size = 0;
        foreach (ref readonly var command in commands)
        {
            if (command.TextContent is { } text)
            {
                ++labelCount;
                utf8Size = checked(utf8Size + Encoding.UTF8.GetByteCount(text));
            }
        }

        int shapeCount = commands.Length - labelCount;
        VisualAnnotation3D[]? geometry = null;
        AnnotationText[]? labels = null;
        byte[]? utf8 = null;
        try
        {
            geometry = shapeCount == 0 ? Array.Empty<VisualAnnotation3D>() : ArrayPool<VisualAnnotation3D>.Shared.Rent(shapeCount);
            labels = labelCount == 0 ? Array.Empty<AnnotationText>() : ArrayPool<AnnotationText>.Shared.Rent(labelCount);
            utf8 = utf8Size == 0 ? Array.Empty<byte>() : ArrayPool<byte>.Shared.Rent(utf8Size);
            int shapeIndex = 0, labelIndex = 0, offset = 0;
            foreach (ref readonly var command in commands)
            {
                if (command.TextContent is { } text)
                {
                    int length = Encoding.UTF8.GetBytes(text.AsSpan(), utf8.AsSpan(offset));
                    labels[labelIndex++] = new AnnotationText(command, shapeIndex, offset, length);
                    offset += length;
                }
                else
                {
                    geometry[shapeIndex++] = command.Geometry;
                }
            }
            fixed (VisualAnnotation3D* shapes = geometry)
            fixed (AnnotationText* text = labels)
            fixed (byte* bytes = utf8)
            {
                if (!AnnotationNative.SetCommandsWithText(scene, _item, shapes, (nuint)shapeCount,
                        text, (nuint)labelCount, bytes, (nuint)utf8Size))
                    throw new InvalidOperationException("Could not update the annotation batch. See the native log.");
            }
        }
        finally
        {
            if (geometry is { Length: > 0 }) ArrayPool<VisualAnnotation3D>.Shared.Return(geometry);
            if (labels is { Length: > 0 }) ArrayPool<AnnotationText>.Shared.Return(labels);
            if (utf8 is { Length: > 0 }) ArrayPool<byte>.Shared.Return(utf8);
        }
    }
}

internal static class AnnotationNative
{
    private const string Dll = "termin_visual_scene";

    [DllImport(Dll, EntryPoint = "tc_visual_scene3d_create")]
    internal static extern VisualSceneNativeHandle CreateScene();

    [DllImport(Dll, EntryPoint = "tc_visual_scene3d_destroy")]
    internal static extern void DestroyScene(VisualSceneNativeHandle scene);

    [DllImport(Dll, EntryPoint = "tc_visual_annotation_item3d_create")]
    internal static extern AnnotationItemHandle CreateItem(VisualSceneNativeHandle scene);

    [DllImport(Dll, EntryPoint = "tc_visual_annotation_item3d_set")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern unsafe bool SetCommands(VisualSceneNativeHandle scene, AnnotationItemHandle item,
        VisualAnnotation3D* commands, nuint count);

    [DllImport(Dll, EntryPoint = "tc_visual_annotation_item3d_set_with_text")]
    [return: MarshalAs(UnmanagedType.I1)]
    internal static extern unsafe bool SetCommandsWithText(VisualSceneNativeHandle scene, AnnotationItemHandle item,
        VisualAnnotation3D* commands, nuint count, AnnotationText* labels, nuint labelCount, byte* utf8, nuint utf8Size);
}
