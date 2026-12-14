using System;
using System.Runtime.InteropServices;

namespace Termin.Native;

/// <summary>
/// Private draft of a material. Keep an owner of the target alive until Commit.
/// Use from one caller at a time and dispose to discard an unpublished draft.
/// </summary>
public sealed class MaterialEdit : IDisposable
{
    private IntPtr _draft;

    public MaterialEdit(TcMaterialHandle material)
    {
        _draft = BeginNative(material);
        if (_draft == IntPtr.Zero)
            throw new InvalidOperationException("Could not begin a material edit.");
    }

    private IntPtr Draft => _draft != IntPtr.Zero
        ? _draft
        : throw new ObjectDisposedException(nameof(MaterialEdit));

    public bool AddPhase(TcShaderHandle shader, string mark = "opaque", int priority = 0, bool transparent = false)
    {
        var phase = AddPhaseNative(Draft, shader, mark, priority);
        if (phase == IntPtr.Zero)
            return false;
        if (transparent)
            MakeTransparentNative(phase);
        return true;
    }

    public bool SetLinearColor(string name, TcLinearColor value) => SetLinearColorNative(Draft, name, value);

    /// <summary>Only a successful publication consumes the draft. A stale edit returns false.</summary>
    public bool Commit()
    {
        if (!CommitNative(Draft))
            return false;
        _draft = IntPtr.Zero;
        return true;
    }

    public void Dispose()
    {
        if (_draft != IntPtr.Zero)
        {
            DiscardNative(_draft);
            _draft = IntPtr.Zero;
        }
    }

    private const string Graphics = NativeLibraryNames.Graphics;

    [DllImport(Graphics, EntryPoint = "tc_material_edit_begin", CallingConvention = CallingConvention.Cdecl)]
    private static extern IntPtr BeginNative(TcMaterialHandle material);

    [DllImport(Graphics, EntryPoint = "tc_material_edit_commit", CallingConvention = CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.U1)]
    private static extern bool CommitNative(IntPtr draft);

    [DllImport(Graphics, EntryPoint = "tc_material_edit_discard", CallingConvention = CallingConvention.Cdecl)]
    private static extern void DiscardNative(IntPtr draft);

    [DllImport(Graphics, EntryPoint = "tc_material_add_phase", CallingConvention = CallingConvention.Cdecl)]
    private static extern IntPtr AddPhaseNative(
        IntPtr draft, TcShaderHandle shader, [MarshalAs(UnmanagedType.LPUTF8Str)] string mark, int priority);

    [DllImport(Graphics, EntryPoint = "tc_material_phase_make_transparent", CallingConvention = CallingConvention.Cdecl)]
    private static extern void MakeTransparentNative(IntPtr phase);

    [DllImport(Graphics, EntryPoint = "tc_material_set_linear_color", CallingConvention = CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.U1)]
    private static extern bool SetLinearColorNative(
        IntPtr draft, [MarshalAs(UnmanagedType.LPUTF8Str)] string name, TcLinearColor value);
}
