from unittest.mock import Mock, call

import pytest

from termin.editor_core.rendering_factories import PipelineAssetResolver, RenderingFactoryRegistration
from termin.render_framework import RenderPipeline


def test_pipeline_resolver_accepts_names_uuids_and_editor_factory(player_runtime, resource_manager, caplog, request):
    resource_manager.register_pipeline("Named", RenderPipeline("Named"), uuid="pipeline-uuid")
    resolver = PipelineAssetResolver(resource_manager, make_editor_pipeline=lambda: RenderPipeline("Editor"))
    for source, name in (("pipeline-uuid", "Named"), ("Named", "Named"), ("(Editor)", "Editor")):
        pipeline = resolver.resolve(source)
        assert pipeline is not None, source
        request.addfinalizer(pipeline.destroy)
        assert pipeline.name == name
    assert resolver.resolve("Default") is None
    assert "Cannot resolve" not in caplog.text
    assert resolver.resolve("missing-pipeline") is None
    assert "Cannot resolve rendering pipeline asset 'missing-pipeline'" in caplog.text


def test_factory_callbacks_install_once_and_close_in_reverse_order():
    manager, display, pipeline = Mock(), Mock(), Mock()
    registration = RenderingFactoryRegistration(manager, display_factory=display, pipeline_factory=pipeline)
    registration.install()
    registration.install()
    assert registration.installed
    registration.close()
    registration.close()
    assert not registration.installed
    assert manager.method_calls == [
        call.set_display_factory(display), call.set_pipeline_factory(pipeline),
        call.set_pipeline_factory(None), call.set_display_factory(None),
    ]


def test_pipeline_registration_failure_rolls_back_display_factory():
    manager = Mock()
    manager.set_pipeline_factory.side_effect = RuntimeError("pipeline registration failed")
    registration = RenderingFactoryRegistration(manager, display_factory=Mock(), pipeline_factory=Mock())
    with pytest.raises(RuntimeError, match="pipeline registration failed"):
        registration.install()
    assert not registration.installed
    manager.set_display_factory.assert_called_with(None)
