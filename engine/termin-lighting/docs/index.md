# Свет и его распределение

`termin-lighting` позволяет вычислить направление на источник и
количество света, пришедшего в точку. Для вызова `Light::sample`
достаточно позиции и описания источника. Сцена и устройство
отрисовки в этом вычислении не участвуют.

* [Свет в сцене и в точке](../../../docs/render/lighting.md) описывает
  выборку, закон затухания, `LightComponent`, фоновый свет и окружение.
* [Карты теней и каскады](../../../docs/render/shadows.md) связывают
  настройки отдельного источника `LightShadowParams`, общие
  `ShadowSettings` сцены и проход чтения карт.
* [Заголовки C++](../include/termin/lighting/lighting.hpp),
  [реализация](../cpp/light.cpp), [интерфейс Python](../cpp/bindings/lighting_bindings.cpp)
  и [тесты границ](../tests/test_light.cpp) входят в этот пакет.

В Python `termin.lighting` предоставляет `Light`, `LightType`,
`LightSample`, `AttenuationCoefficients`, `LightShadowParams` и
`ShadowSettings`. Связь со сценой реализует
[компонент](../../termin-components/termin-components-render/src/light_component.cpp)
из `termin.render_components`, а подготовку данных для шейдеров —
[блок освещения](../../termin-render-passes/src/lighting_ubo.cpp)
в `termin-render-passes`.
