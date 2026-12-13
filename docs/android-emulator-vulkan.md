# Сто двадцатый кадр на эмуляторе {#android-emulator-vulkan-smoke}

У Android Render Showcase в журнале встречаются две строки с номером
кадра. Они похожи даже периодом вывода. Обе появляются раз в шестьдесят
кадров, и всё же первая может обогнать вторую.

```text
TerminActivity  renderFrame result=true frame=120
TerminAndroid   player: rendered topology frame=120 recreate=0
```

Это образцы двух сообщений. [`TerminActivity`](https://github.com/mirmik/termin/blob/master/platform/termin-android/platform/app/src/main/java/org/termin/android/TerminActivity.java#L41)
считает возвраты из `nativeRenderFrame`. В ответ на `true` она
назначает следующий вызов. Например, после поворота экрана
[поверхность](platform/android.md) уже изменила размер, а Vulkan
пока сообщает старый. Приложение может пропустить рисование и
попробовать снова. С точки зрения Java такой вызов прошёл успешно.

[Нативный счётчик](https://github.com/mirmik/termin/blob/master/platform/termin-android/src/bootstrap.cpp#L623)
увеличивается, когда движок нарисовал кадр, проверил текстуру
дисплея `Main` и вернулся из `compose_and_present`. Поле `recreate`
показывает, запросило ли устройство пересоздание цепочки обмена
изображениями. Если проверка требует 120 отрисованных кадров,
нужно дождаться второй строки. Видны ли при этом сцена и кнопка `UI`, ответит
снимок экрана.

## Какая сборка нужна

[Профиль](https://github.com/mirmik/termin/blob/master/test-projects/android-render-showcase/project_settings/build_profiles.json)
`android-emulator-debug` рассчитан на образ Android с ABI `x86_64`.
Для ARM64 у того же проекта есть `android-debug`. Название APK у них
совпадает, отличаются каталог и [нативные библиотеки внутри](platform/apk.md).

Следующие команды выполняются в корне репозитория после подготовки
[настольного SDK и инструментов Android](platform/android-build.md).
В примере используется NDK 27.2.12479018 и цель Android 26.

```bash
task build:android -- --abi x86_64 --platform android-26 \
  --ndk "$ANDROID_HOME/ndk/27.2.12479018"
sdk/bin/termin_builder build android-emulator-debug \
  --project test-projects/android-render-showcase
apk=test-projects/android-render-showcase/dist/android-emulator/apk/AndroidRenderShowcase-debug.apk
python3 docs/platform/inspect_apk.py "$apk"
```

В проверенной сборке программа нашла 60 библиотек `x86_64`,
восемь сущностей в `Scenes/Main.scene` и 39 модулей SPIR-V.
Все 140 файлов экспортированного пакета совпали с содержимым APK.

## Эмулятор и журнал

В [исходной проверке](https://github.com/mirmik/termin/blob/master/test-projects/android-render-showcase/README.md)
используется приложение с именем `org.termin.testprojects.androidshowcase`.
Следующий пример запуска виртуального устройства относится к версии
эмулятора 37.1.11 с программным Vulkan через SwiftShader.
Имя `Pixel_7_API_36` обозначает уже созданное устройство. Доступные
имена выводит `emulator -list-avds`. В другой установке сначала
стоит проверить доступные режимы командой `emulator -help-gpu`.

```bash
"$ANDROID_HOME/emulator/emulator" -avd Pixel_7_API_36 \
  -no-window -no-snapshot -no-boot-anim -no-audio -gpu swiftshader_indirect
```

После загрузки в другом терминале нужен серийный номер из
`adb devices -l`. Здесь это `emulator-5554`. Установка с `-r`
обновляет приложение на выбранном устройстве с сохранением его данных.

```bash
serial=emulator-5554
app=org.termin.testprojects.androidshowcase
apk=test-projects/android-render-showcase/dist/android-emulator/apk/AndroidRenderShowcase-debug.apk
adb -s "$serial" shell getprop ro.product.cpu.abilist
adb -s "$serial" install -r "$apk"
adb -s "$serial" shell am start -W -n "$app/org.termin.android.TerminActivity"
adb -s "$serial" logcat -v threadtime TerminActivity:I TerminAndroid:I TerminTcLog:I '*:S'
```

В журнале могут остаться предыдущие запуски. К текущему сеансу
относятся сообщения с его временем запуска и идентификатором процесса.
После нативного кадра 120 можно остановить чтение журнала и сохранить
изображение в новый файл.

```bash
adb -s "$serial" exec-out screencap -p > android-frame.png
```

Здесь ожидаются объекты в мире и поверх них заголовок, подсказка
и синяя кнопка. Проверку поведения при повороте и нажатии продолжает
[матрица интерфейса](adaptive-ui-regression-matrix.md).
Профилировщик для чтения этих двух счётчиков не требуется.

## Что могло помешать первому кадру {#shader-artifact-compatibility}

У SwiftShader из упомянутой версии эмулятора возникала ошибка
ещё при разборе SPIR-V. Отладочная инструкция `OpSource` сообщала,
на каком языке написана программа. Код языка Slang оказался новее
словаря, с которым был собран этот разборщик.

Для цели `vulkan` [`termin_shaderc`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/tools/termin_shaderc/backend_patchers.cpp#L1039)
удаляет `OpSource` из результата Slang. Далее он оставляет ресурсы,
которые действительно есть в этой стадии, и согласует их места
с [описанием привязок](gpu-pipeline-layout.md). По этой причине
проверять полезно сам APK. В упомянутых 15 вершинных и 24 фрагментных
модулях `OpSource` отсутствует.

[При чтении модуля](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/tools/termin_shaderc/file_io.cpp)
проверяются размер заголовка, целое число слов и сигнатура SPIR-V.
При обходе инструкций нулевая длина или выход за конец модуля
прерывают сборку стадии. [Тесты](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/tests/python/test_termin_shaderc_resource_layout.py)
различают такой обрыв и корректное удаление служебных данных.
Для проверки поведения конкретного драйвера требуется запуск
на самом устройстве.
