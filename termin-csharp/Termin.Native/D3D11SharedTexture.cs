using System;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace Termin.Native;

/// <summary>DXGI storage format of a shared presentation texture.</summary>
public enum D3D11SharedTextureFormat : uint
{
    Bgra8Unorm = 87,
}

/// <summary>
/// Publishes frames from the active Termin D3D11 device to a compositor.
/// Create and publish on the Termin render thread. For a size change, create
/// and import a new target, then dispose the old one after the consumer is done.
/// </summary>
public sealed class D3D11SharedTexture : IDisposable
{
    private readonly SharedTextureHandle _target;
    private readonly SharedTextureInfo _info;

    public D3D11SharedTexture(int width, int height)
    {
        if (width <= 0)
            throw new ArgumentOutOfRangeException(nameof(width));
        if (height <= 0)
            throw new ArgumentOutOfRangeException(nameof(height));

        Result result = Create((uint)width, (uint)height, out _target, out _info);
        if (result != Result.Ok)
        {
            _target.Dispose();
            throw result == Result.InvalidArgument
                ? new ArgumentException($"Invalid D3D11 texture size {width}x{height}.")
                : CreateException(result);
        }
    }

    /// <summary>
    /// Borrowed DXGI NT handle. Keep this object alive and undisposed during
    /// import. Duplicate the handle if the importer takes ownership.
    /// </summary>
    public IntPtr NtHandle
    {
        get
        {
            ThrowIfDisposed();
            return _info.NtHandle;
        }
    }

    public ulong AdapterLuid => _info.AdapterLuid;
    public int Width => (int)_info.Width;
    public int Height => (int)_info.Height;

    /// <summary>The storage format. RGB bytes are display-encoded sRGB.</summary>
    public D3D11SharedTextureFormat Format => _info.Format;

    /// <summary>
    /// Publishes a same-size color texture from the active Termin device.
    /// After publication the consumer must acquire key 1 and release key 0.
    /// Returns false if key 0 is unavailable by the deadline. Zero polls
    /// without waiting. Other failures throw.
    /// </summary>
    public bool TryPublish(uint sourceTextureId, uint timeoutMilliseconds = 0)
    {
        ThrowIfDisposed();
        if (timeoutMilliseconds == uint.MaxValue)
            throw new ArgumentOutOfRangeException(nameof(timeoutMilliseconds));

        return Publish(_target, sourceTextureId, timeoutMilliseconds) switch
        {
            Result.Ok => true,
            Result.Timeout => false,
            Result.InvalidArgument => throw new ArgumentException(
                "A compatible color texture of the same size is required.", nameof(sourceTextureId)),
            var result => throw CreateException(result),
        };
    }

    public void Dispose() => _target.Dispose();

    private void ThrowIfDisposed()
    {
        if (_target.IsClosed)
            throw new ObjectDisposedException(nameof(D3D11SharedTexture));
    }

    private static InvalidOperationException CreateException(Result result) => new(
        result == Result.DeviceUnavailable
            ? "The Termin D3D11 device required by the shared texture is unavailable."
            : $"D3D11 shared texture operation failed ({result}). See the native log.");

    private enum Result
    {
        Ok = 0,
        InvalidArgument = 1,
        DeviceUnavailable = 2,
        Timeout = 3,
        GpuError = 4,
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct SharedTextureInfo
    {
        public IntPtr NtHandle;
        public ulong AdapterLuid;
        public uint Width;
        public uint Height;
        public D3D11SharedTextureFormat Format;
    }

    private sealed class SharedTextureHandle : SafeHandleZeroOrMinusOneIsInvalid
    {
        public SharedTextureHandle() : base(ownsHandle: true) { }

        protected override bool ReleaseHandle()
        {
            Destroy(handle);
            return true;
        }
    }

    private const string Dll = NativeLibraryNames.Graphics2;

    [DllImport(Dll, EntryPoint = "tgfx2_interop_create_d3d11_shared_texture", CallingConvention = CallingConvention.Cdecl)]
    private static extern Result Create(uint width, uint height, out SharedTextureHandle texture, out SharedTextureInfo info);

    [DllImport(Dll, EntryPoint = "tgfx2_interop_publish_d3d11_shared_texture", CallingConvention = CallingConvention.Cdecl)]
    private static extern Result Publish(SharedTextureHandle texture, uint sourceTextureId, uint timeoutMilliseconds);

    [DllImport(Dll, EntryPoint = "tgfx2_interop_destroy_d3d11_shared_texture", CallingConvention = CallingConvention.Cdecl)]
    private static extern void Destroy(IntPtr texture);
}
