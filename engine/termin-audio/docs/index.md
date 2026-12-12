# termin-audio

`termin_audio` хранит декодированные записи, создаёт голоса и сводит их
в общий выходной сигнал. Микшер работает со звуковым устройством или
выдаёт запрошенное число кадров в память вызывающего приложения.

* [Клип и голос](../../../docs/audio/clip.md) — регистрация, отложенная загрузка, частота и владение.
* [Источник и слушатель](../../../docs/audio/source.md) — положение, громкость и смена режима сцены.
* [Три звонка](../../../docs/audio/bells.md) — два стереофрагмента из одного клипа и программа для их записи.

## Интерфейсы

| Граница | За что отвечает |
| --- | --- |
| [Реестр клипов](../include/termin/audio/tc_audio_clip_registry.h) | Поиск и объявление по UUID, получение записи по индексу и поколению |
| [Данные клипа](../include/termin/audio/tc_audio_clip.h) | Ссылки, замена PCM, чтение из файла и выгрузка |
| [Микшер](../include/termin/audio/tc_audio_engine.h) | Устройство, сведение, слушатель и отдельные голоса |
| [Клип C++](../include/termin/audio/tc_audio_clip.hpp) и [голос C++](../include/termin/audio/tc_audio_voice.hpp) | Удержание ресурса и освобождение голоса при выходе из области видимости |
| [Пакет Python](../python/termin/audio/__init__.py) | `TcAudioClip`, `TcAudioVoice`, `AudioEngine`, `AudioSource` и `AudioListener` |
| [Обработчик файлов](../../termin-default-assets/python/termin/default_assets/audio/asset_plugin.py) | Подключение WAV, MP3, FLAC и Ogg Vorbis к проекту |

В CMake пакет экспортирует цель `termin_audio::termin_audio`. Декодер,
пересчёт частоты и обработка сигнала используют miniaudio с отдельным
декодером Vorbis на libogg и libvorbis. Эти зависимости остаются внутри
библиотеки. В файле сцены у `AudioSource` хранится ссылка на ресурс
по UUID. Данные PCM и текущее состояние голосов принадлежат процессу.

[Проверки C++](../tests/test_audio_runtime.cpp) ·
[Проверки компонентов](../tests/test_audio_source_inspector.py) ·
[Проверки загрузки](../../termin-default-assets/tests/test_default_audio_asset_plugin.py)
