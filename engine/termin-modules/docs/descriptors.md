# Дескрипторы

Сейчас `termin-modules` поддерживает два типа дескрипторов.

## C++ модуль

```json
{
  "name": "cpp_demo",
  "type": "cpp",
  "build": {
    "command": "cmake -S . -B build && cmake --build build",
    "output": "build/libcpp_demo.so",
    "runtime_files": ["libsolver.so.1"],
    "inputs": ["schema/component.idl"]
  }
}
```

- `name`: идентификатор модуля в runtime
- `type`: должен быть `cpp`
- `dependencies`: необязательный список зависимостей на другие проектные модули
- `build.command`: необязательная команда сборки, выполняется в директории дескриптора
- `build.command` и `build.output` могут быть либо строкой, либо объектом с ключами `linux` / `windows`
- внутри `build.command` и `build.output` поддерживается подстановка `${name}`
- `build.output`: обязательный путь к артефакту; если путь относительный, он считается от директории дескриптора
- `build.inputs`: необязательный список дополнительных файлов или директорий,
  влияющих на rebuild; относительные пути считаются от директории дескриптора
- `build.runtime_files` перечисляет имена файлов, поставляемых рядом с `build.output`.
  При загрузке модуль проверяет наличие каждого файла. Экспорт desktop bundle
  копирует их под теми же именами рядом с модулем. При непустом списке
  Linux-загрузчик переносит в shadow-каталог именно перечисленные файлы.
  Для поиска соседних библиотек модуль следует слинковать с RUNPATH `$ORIGIN`.
- `ignore`: необязательный флаг, позволяющий пропустить модуль

Без `build.inputs` stale-проверка учитывает сам дескриптор, C/C++/CUDA/Objective-C
исходники и заголовки, а также стандартные CMake/Make/Meson/Bazel build-файлы.
Обычные runtime/deployed файлы внутри директории модуля, включая собранные
Python native extensions, входами не считаются. Нестандартные генераторы,
схемы и другие build-зависимости следует перечислять в `build.inputs`.

При load/reload сборка выполняется только если artifact отсутствует или inputs
новее него, включая наблюдаемые watcher изменения и удаления. Для принудительной
сборки доступны явные Build/Rebuild. Перед Play
runtime отдельно сравнивает `build.output` с загруженной shadow-копией: результат
внешней сборки подхватывается без повторной компиляции, даже без события watcher.

Пример с разными артефактами для Linux и Windows:

```json
{
  "name": "chrono_core",
  "type": "cpp",
  "build": {
    "command": {
      "linux": "cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --config Release",
      "windows": "cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --config Release"
    },
    "output": {
      "linux": "build/lib${name}.so",
      "windows": "build/Release/${name}.dll"
    }
  }
}
```

## Python модуль

```json
{
  "name": "python_demo",
  "type": "python",
  "dependencies": ["cpp_demo"],
  "root": ".",
  "packages": ["python_demo"]
}
```

- `name`: идентификатор модуля в runtime
- `type`: должен быть `python`
- `dependencies`: необязательный список зависимостей на другие проектные модули
- `root`: import root; если путь относительный, он считается от директории дескриптора
- `packages`: список Python-пакетов для импорта
- `requirements`: необязательный список внешних Python-зависимостей
- `ignore`: необязательный флаг, позволяющий пропустить модуль

Поле `components` в дескрипторах запрещено. Владение component type names
берётся из фактических runtime-type descriptors, опубликованных модулем.

Нативный lifecycle получает единственный канонический owner через host API и
передаёт его каждому builder явно:

```cpp
int32_t module_init(
    const termin_native_module_host_v1* host,
    termin_native_module_error*
) {
    if (!host || !host->module_id || !host->module_id[0]) return -1;
    auto component = termin::ComponentTypeDescriptorBuilder::native<MyComponent>(
        "MyComponent", host->module_id, "CxxComponent");
    return component.commit() ? 0 : -1;
}
```

Для Python backend до импорта регистрирует явные claims
`packages namespace -> module id`. `PythonComponent` и `PythonFramePass`
разрешают owner по `cls.__module__` и передают его в native descriptor API.
Здесь нет mutable current-owner scope: вложенный или упавший import не может
изменить владельца чужой регистрации. Scene migration, hot reload и cleanup
читают owner из опубликованной runtime-type записи, а не из ручного списка в
descriptor.
