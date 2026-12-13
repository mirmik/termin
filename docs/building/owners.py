"""Look up an import name in installed file lists without importing the module."""

from collections import defaultdict
from importlib.machinery import EXTENSION_SUFFIXES
from importlib.metadata import distributions
from pathlib import PurePosixPath
import sys


def module_name(file):
    path = PurePosixPath(file)
    if path.is_absolute() or ".." in path.parts:
        return None
    for suffix in (*EXTENSION_SUFFIXES, ".py"):
        if path.name.endswith(suffix):
            parts = (*path.parts[:-1], path.name.removesuffix(suffix))
            if parts[-1] == "__init__":
                parts = parts[:-1]
            if parts and all(part.isidentifier() for part in parts):
                return ".".join(parts)
    return None


def owners(requests):
    result = defaultdict(list)
    for dist in distributions():
        for file in dist.files or ():
            module = module_name(file)
            if module in requests:
                result[module].append((dist.name, file.as_posix(), dist.locate_file(file).is_file()))
    return result


if __name__ == "__main__":
    names = sys.argv[1:]
    if not names:
        raise SystemExit("Укажите одно или несколько полных имён модулей.")
    index = owners(set(names))
    for name in names:
        print(name)
        if name not in index:
            print("  В описях дистрибутивов нет файла с таким именем модуля.")
        for dist, path, present in sorted(index[name]):
            mark = "" if present else " (файл отсутствует)"
            print(f"  {dist}  {path}{mark}")
