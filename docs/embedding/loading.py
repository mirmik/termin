"""Show the shared libraries requested by an installed Termin package."""

from pathlib import Path
import sys
import sysconfig

from termin_nanobind.runtime import find_sdk, preload_sdk_libs


def main():
    requests = []

    def observe(event, args):
        if event in {"ctypes.dlopen", "os.add_dll_directory"} and args[0]:
            requests.append((event, args[0]))

    def report(step):
        print(f"{step} — {len(requests)}")
        for event, path in requests:
            print(f"  {event}  {path}")
        requests.clear()

    print("Python", sys.executable)
    print("SOABI", sysconfig.get_config_var("SOABI"))
    print("SDK", find_sdk())
    sys.addaudithook(observe)

    preload_sdk_libs("termin_base")
    report("Первый вызов")
    preload_sdk_libs("nanobind", "termin_base")
    report("Повторный вызов")

    from termin.geombase import Vec3

    report("Импорт Vec3")
    print(Vec3(1, 2, 3))

    if sys.platform.startswith("linux") and Path("/proc/self/maps").is_file():
        paths = set()
        for row in Path("/proc/self/maps").read_text(encoding="utf-8").splitlines():
            fields = row.split(maxsplit=5)
            if len(fields) == 6 and Path(fields[5]).name.startswith(("libnanobind", "libtermin_base")):
                paths.add(fields[5])
        print("В памяти процесса")
        for path in sorted(paths):
            print(" ", path)


if __name__ == "__main__":
    main()
