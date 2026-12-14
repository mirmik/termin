using System;
using System.Numerics;
using System.Runtime.InteropServices;

namespace Termin.Native;

/// <summary>
/// Entity ID with generational index (matches tc_entity_id in C).
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct TcEntityId
{
    public uint Index;
    public uint Generation;

    public static readonly TcEntityId Invalid = new() { Index = 0xFFFFFFFF, Generation = 0 };

    public bool IsValid => Index != 0xFFFFFFFF;

    public override string ToString() => $"Entity({Index}:{Generation})";
}

/// <summary>
/// Mesh handle matching tc_mesh_handle in C.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct TcMeshHandle
{
    public uint Index;
    public uint Generation;
}

/// <summary>
/// Shader handle matching tc_shader_handle in C. Copying these bits never acquires an owner.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct TcShaderHandle
{
    public uint Index;
    public uint Generation;

    public static readonly TcShaderHandle Invalid = new() { Index = uint.MaxValue };
}

/// <summary>
/// Material handle matching tc_material_handle in C. Copying these bits never acquires an owner.
/// Uniform writes affect the current material in place. The caller coordinates writes
/// with rendering and edits. Omit the phase index to update all phases.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct TcMaterialHandle
{
    public uint Index;
    public uint Generation;

    public static readonly TcMaterialHandle Invalid = new() { Index = uint.MaxValue };

    public readonly bool AddPhase(TcShaderHandle shader, string mark = "opaque", int priority = 0, bool transparent = false)
        => TerminCore.MaterialAddPhase(this, shader, mark, priority, transparent);

    public readonly bool SetLinearColor(string name, TcLinearColor value, nuint? phase = null)
        => Write(name, UniformType.LinearColor, value, phase);

    public readonly bool SetSrgbColor(string name, VisualSrgbColor value, nuint? phase = null)
        => Write(name, UniformType.SrgbColor, value, phase);

    public readonly bool SetUniform(string name, bool value, nuint? phase = null)
        => Write(name, UniformType.Bool, value ? 1 : 0, phase);

    public readonly bool SetUniform(string name, int value, nuint? phase = null)
        => Write(name, UniformType.Int, value, phase);

    public readonly bool SetUniform(string name, float value, nuint? phase = null)
        => Write(name, UniformType.Float, value, phase);

    public readonly bool SetUniform(string name, Vector2 value, nuint? phase = null)
        => Write(name, UniformType.Vec2, value, phase);

    public readonly bool SetUniform(string name, Vector3 value, nuint? phase = null)
        => Write(name, UniformType.Vec3, value, phase);

    public readonly bool SetUniform(string name, Vector4 value, nuint? phase = null)
        => Write(name, UniformType.Vec4, value, phase);

    public readonly bool SetUniform(string name, Matrix4x4 value, nuint? phase = null)
        => Write(name, UniformType.Mat4, value, phase);

    // tc_uniform_type in tc_material.h. Bool is passed as a native int.
    private enum UniformType
    {
        Bool = 1, Int = 2, Float = 3, Vec2 = 4, Vec3 = 5, Vec4 = 6, Mat4 = 7,
        SrgbColor = 9, LinearColor = 10
    }

    private readonly unsafe bool Write<T>(string name, UniformType type, T value, nuint? phase) where T : unmanaged
        => SetUniformNative(this, phase ?? ~(nuint)0, name, type, &value);

    [DllImport(NativeLibraryNames.Graphics, EntryPoint = "tc_material_set_uniform_in_place", CallingConvention = CallingConvention.Cdecl)]
    [return: MarshalAs(UnmanagedType.U1)]
    private static extern unsafe bool SetUniformNative(TcMaterialHandle material, nuint phase,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string name, UniformType type, void* value);
}

/// <summary>
/// Viewport handle matching tc_viewport_handle in C.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct TcViewportHandle
{
    public uint Index;
    public uint Generation;

    public static readonly TcViewportHandle Invalid = new() { Index = 0xFFFFFFFF, Generation = 0 };

    public bool IsValid => Index != 0xFFFFFFFF;

    public override string ToString() => $"Viewport({Index}:{Generation})";
}

/// <summary>
/// Display handle matching tc_display_handle in C.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct TcDisplayHandle
{
    public uint Index;
    public uint Generation;

    public static readonly TcDisplayHandle Invalid = new() { Index = 0xFFFFFFFF, Generation = 0 };

    public bool IsValid => Index != 0xFFFFFFFF;

    public override string ToString() => $"Display({Index}:{Generation})";
}

/// <summary>
/// Scene handle matching tc_scene_handle in C.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct TcSceneHandle
{
    public uint Index;
    public uint Generation;

    public static readonly TcSceneHandle Invalid = new() { Index = 0xFFFFFFFF, Generation = 0 };

    public bool IsValid => Index != 0xFFFFFFFF;

    public override string ToString() => $"Scene({Index}:{Generation})";
}

/// <summary>
/// Pipeline handle matching tc_pipeline_handle in C.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct TcPipelineHandle
{
    public uint Index;
    public uint Generation;

    public static readonly TcPipelineHandle Invalid = new() { Index = 0xFFFFFFFF, Generation = 0 };

    public bool IsValid => Index != 0xFFFFFFFF;

    public override string ToString() => $"Pipeline({Index}:{Generation})";

    /// <summary>
    /// Convert from SWIG-generated tc_pipeline_handle class.
    /// </summary>
    public static TcPipelineHandle FromSwig(tc_pipeline_handle swigHandle)
    {
        if (swigHandle == null) return Invalid;
        return new TcPipelineHandle { Index = swigHandle.index, Generation = swigHandle.generation };
    }

    /// <summary>
    /// Implicit conversion from SWIG type.
    /// </summary>
    public static implicit operator TcPipelineHandle(tc_pipeline_handle swigHandle) => FromSwig(swigHandle);
}

/// <summary>
/// Render target handle matching tc_render_target_handle in C.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct TcRenderTargetHandle
{
    public uint Index;
    public uint Generation;

    public static readonly TcRenderTargetHandle Invalid = new() { Index = 0xFFFFFFFF, Generation = 0 };

    public bool IsValid => Index != 0xFFFFFFFF;

    public override string ToString() => $"RenderTarget({Index}:{Generation})";
}

/// <summary>
/// Entity pool handle matching tc_entity_pool_handle in C.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct TcEntityPoolHandle
{
    public uint Index;
    public uint Generation;

    public static readonly TcEntityPoolHandle Invalid = new() { Index = 0xFFFFFFFF, Generation = 0 };

    public bool IsValid => Index != 0xFFFFFFFF;

    public override string ToString() => $"EntityPool({Index}:{Generation})";
}

/// <summary>
/// Entity handle matching tc_entity_handle in C (pool + entity id).
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct TcEntityHandle
{
    public TcEntityPoolHandle Pool;
    public TcEntityId Id;

    public static readonly TcEntityHandle Invalid = new()
    {
        Pool = TcEntityPoolHandle.Invalid,
        Id = TcEntityId.Invalid
    };

    public bool IsValid => Pool.IsValid && Id.IsValid;

    public override string ToString() => $"EntityHandle({Pool}, {Id})";
}

/// <summary>
/// Attribute type matching tc_attrib_type in C.
/// </summary>
public enum TcAttribType : byte
{
    Float32 = 0,
    Int32 = 1,
    Uint32 = 2,
    Int16 = 3,
    Uint16 = 4,
    Int8 = 5,
    Uint8 = 6,
}

/// <summary>
/// Mesh metadata matching tc_mesh_info in C. The name is interned until
/// process string cleanup. Copy it with GetName before shutting down.
/// </summary>
[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Ansi)]
public unsafe struct TcMeshInfo
{
    public TcMeshHandle Handle;
    public fixed byte Uuid[64]; // TC_UUID_SIZE
    private IntPtr Name;
    public uint RefCount;
    public uint Version;
    public nuint VertexCount;
    public nuint IndexCount;
    public nuint Stride;
    public nuint MemoryBytes;
    public byte IsLoaded;
    public fixed byte Pad[7];

    public string GetUuid()
    {
        fixed (byte* p = Uuid)
            return Marshal.PtrToStringUTF8((IntPtr)p) ?? string.Empty;
    }

    public string GetName()
    {
        return Name != IntPtr.Zero ? Marshal.PtrToStringUTF8(Name) ?? string.Empty : string.Empty;
    }
}

/// <summary>
/// Material metadata matching tc_material_info in C. Copy the interned name before runtime shutdown.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct TcMaterialInfo
{
    public TcMaterialHandle Handle;
    public fixed byte Uuid[64]; // TC_UUID_SIZE
    private IntPtr Name;
    public uint RefCount;
    public uint Version;
    public nuint PhaseCount;
    public nuint TextureCount;
    public byte IsLoaded;
    public fixed byte Pad[7];

    public string GetUuid()
    {
        fixed (byte* p = Uuid)
            return Marshal.PtrToStringUTF8((IntPtr)p) ?? string.Empty;
    }

    public string GetName()
    {
        return Name != IntPtr.Zero ? Marshal.PtrToStringUTF8(Name) ?? string.Empty : string.Empty;
    }
}

/// <summary>
/// Vertex attribute matching tc_vertex_attrib in C.
/// </summary>
[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Ansi)]
public unsafe struct TcVertexAttrib
{
    public fixed byte Name[32];
    public byte Size;
    public byte Type;
    public byte Location;
    public byte Pad;
    public ushort Offset;
}

/// <summary>
/// Vertex layout matching tc_vertex_layout in C.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct TcVertexLayout
{
    public ushort Stride;
    public byte AttribCount;
    public byte Pad;
    public fixed byte Attribs[8 * 38]; // 8 attributes * sizeof(TcVertexAttrib)
}
