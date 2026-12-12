using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Windows;
using Termin.Native;

namespace SceneApp;

public partial class App : Application
{
    private const uint LoadLibrarySearchDefaultDirs = 0x00001000;

    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetDefaultDllDirectories(uint directoryFlags);

    protected override void OnStartup(StartupEventArgs e)
    {
        // ProjectReference copies the native libraries next to SceneApp.dll.
        // Termin.Native configures its own search path for this layout.
        if (!SetDefaultDllDirectories(LoadLibrarySearchDefaultDirs))
            throw new Win32Exception(Marshal.GetLastWin32Error(),
                "Failed to enable safe Windows DLL search directories.");
        TerminCore.InitFull();
        base.OnStartup(e);
    }

    protected override void OnExit(ExitEventArgs e)
    {
        TerminCore.Shutdown();
        base.OnExit(e);
    }
}
