import subprocess
import sys
import textwrap


def _run_python(code: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, "-c", textwrap.dedent(code)],
        check=True,
        capture_output=True,
        text=True,
    )


def test_native_component_factory_attaches_to_python_and_transfers_ownership() -> None:
    _run_python(
        """
        import ctypes
        import gc
        import os
        import weakref
        import termin.bootstrap
        from termin.scene import ComponentRegistry, PythonComponent, TcScene, _scene_native, publish_python_component

        termin.bootstrap.bootstrap_player()
        created = []

        class NativeFactoryProbe(PythonComponent):
            def __init__(self):
                super().__init__()
                created.append(weakref.ref(self))

        publish_python_component(NativeFactoryProbe, owner="native-factory-test")
        scene = TcScene.create("native-factory")
        try:
            # CDLL releases the Python thread state, like a native component's start() method.
            library = ctypes.CDLL("termin_scene.dll" if os.name == "nt" else _scene_native.__file__)
            create = library.tc_component_registry_create
            create.argtypes = (ctypes.c_char_p,)
            create.restype = ctypes.c_void_p
            ptr = create(b"NativeFactoryProbe")
            assert ptr and len(created) == 1
            assert created[0]().c_component_ptr() == ptr
            owner = scene.create_entity("owner")
            owner.add_component(created[0]())
            assert owner.components == [created[0]()]
        finally:
            scene.destroy()
            gc.collect()
            ComponentRegistry.instance().unregister_python("NativeFactoryProbe")
            termin.bootstrap.shutdown_player()
        assert created[0]() is None
        """
    )


def test_python_lifecycle_overrides_and_class_replacement_reindex_scene() -> None:
    _run_python(
        """
        import termin.bootstrap
        from termin.scene import PythonComponent, SceneMode, TcScene

        termin.bootstrap.bootstrap_player()
        calls = {"update": 0, "fixed": 0, "late": 0}

        class EmptyLifecycleProbe(PythonComponent):
            pass

        class FullLifecycleProbe(PythonComponent):
            def update(self, dt):
                calls["update"] += 1

            def fixed_update(self, dt):
                calls["fixed"] += 1

            def late_update(self, dt):
                calls["late"] += 1

        scene = TcScene.create("python-lifecycle-indexes")
        scene.set_mode(SceneMode.PLAY)
        scene.fixed_timestep = 1.0
        empty_entity = scene.create_entity("empty")
        full_entity = scene.create_entity("full")
        empty = EmptyLifecycleProbe()
        full = FullLifecycleProbe()
        empty_entity.add_component(empty)

        assert scene.update_list_count == 0
        assert scene.fixed_update_list_count == 0
        assert scene.late_update_list_count == 0

        full_entity.add_component(full)
        assert scene.update_list_count == 1
        assert scene.fixed_update_list_count == 1
        assert scene.late_update_list_count == 1

        full.update_priority = 40
        full.fixed_update_priority = 30
        full.late_update_priority = 20

        scene.update(1.0)
        assert calls == {"update": 1, "fixed": 1, "late": 1}

        full.has_update = False
        full.has_fixed_update = False
        full.has_late_update = False
        assert scene.update_list_count == 0
        assert scene.fixed_update_list_count == 0
        assert scene.late_update_list_count == 0

        scene.update(1.0)
        assert calls == {"update": 1, "fixed": 1, "late": 1}

        class ReloadedLifecycleProbe(PythonComponent):
            def late_update(self, dt):
                calls["late"] += 1

        full.__class__ = ReloadedLifecycleProbe
        full.refresh_lifecycle_capabilities()
        assert full.update_priority == 40
        assert full.fixed_update_priority == 30
        assert full.late_update_priority == 20
        assert scene.update_list_count == 0
        assert scene.fixed_update_list_count == 0
        assert scene.late_update_list_count == 1

        scene.update(0.25)
        assert calls == {"update": 1, "fixed": 1, "late": 2}

        scene.destroy()
        termin.bootstrap.shutdown_player()
        """
    )


def test_component_profile_names_preserve_utf8_and_instance_suffixes() -> None:
    _run_python(
        """
        import termin.bootstrap
        from termin.base.profiler import Profiler
        from termin.scene import PythonComponent, SceneMode, TcScene

        termin.bootstrap.bootstrap_player()

        # The next letter after the underscore straddles the 24-byte limit.
        class ТестПрофиля_Компонент(PythonComponent):
            def update(self, dt):
                pass

        scene = TcScene.create("component-profile-utf8")
        scene.set_mode(SceneMode.PLAY)

        def attach(name, source_id):
            entity = scene.create_entity(name)
            probe = ТестПрофиля_Компонент()
            entity.add_component(probe)
            # Registration normally assigns a UUID. An empty id selects the
            # address suffix used for directly registered components.
            probe.source_id = source_id
            return probe

        attach("1" + "я" * 11, "fd233b35-extra")
        attach("ю" * 10, "4567890Ж")
        attach("x" * 17 + "🌐", "123456界")
        anonymous = [attach("2" + "ю" * 9, "") for _ in range(2)]

        profiler = Profiler.instance()
        profiler.enabled = True
        profiler.clear_history()
        profiler.begin_frame()
        scene.update(0.01)
        profiler.end_frame()
        names = set(profiler.history[-1].sections["Update"].children)
        assert "ТестПрофиля_ @ 1" + "я" * 9 + " [fd233b35]" in names
        assert "ТестПрофиля_ @ " + "ю" * 10 + " [4567890]" in names
        assert "ТестПрофиля_ @ " + "x" * 17 + " [123456]" in names
        prefix = "ТестПрофиля_ @ 2" + "ю" * 7 + " ["
        addresses = {
            int(name[len(prefix):-1], 16)
            for name in names if name.startswith(prefix) and name.endswith("]")
        }
        assert addresses == {probe._tc.c_ptr_int() for probe in anonymous}

        profiler.clear_history()
        profiler.enabled = False
        scene.destroy()
        termin.bootstrap.shutdown_player()
        """
    )


def test_python_late_update_exception_is_logged() -> None:
    completed = _run_python(
        """
        import termin.bootstrap
        from termin.scene import PythonComponent, SceneMode, TcScene

        termin.bootstrap.bootstrap_player()

        class FailingLateUpdateProbe(PythonComponent):
            def late_update(self, dt):
                raise RuntimeError("late-update-probe-error")

        scene = TcScene.create("python-late-update-error")
        scene.set_mode(SceneMode.PLAY)
        entity = scene.create_entity("entity")
        entity.add_component(FailingLateUpdateProbe())
        scene.update(0.25)
        scene.destroy()
        termin.bootstrap.shutdown_player()
        """
    )

    output = completed.stdout + completed.stderr
    assert "PythonComponent::late_update" in output
    assert "late-update-probe-error" in output


def test_scene_activity_follows_membership_and_survives_callback_mutations() -> None:
    _run_python(
        """
        from termin.bootstrap import bootstrap_player, shutdown_player
        from termin.scene import PythonComponent, SceneMode, TcScene

        bootstrap_player()
        scene = TcScene.create("membership")
        entity = scene.create_entity("owner")
        events = []
        ticks = []
        modes = []
        subscription = scene.subscribe_event("tc.scene.mode_changed",
            lambda event: modes.append((event["previous_mode"], event["mode"])))

        class Probe(PythonComponent):
            def __init__(self, label, action=None):
                super().__init__()
                self.label = label
                self.action = action
            def on_added(self):
                events.append((self.label, 'added'))
            def on_scene_active(self):
                events.append((self.label, 'active'))
                if self.action:
                    action, self.action = self.action, None
                    action()
            def on_scene_inactive(self):
                events.append((self.label, 'inactive'))
            def on_removed(self):
                events.append((self.label, 'removed'))
            def update(self, dt):
                ticks.append(self.label)

        class MutatingProbe(Probe):
            pass

        late = Probe('late')
        discarded = Probe('discarded')
        def mutate():
            entity.remove_component(discarded)
            entity.add_component(late)
        first = MutatingProbe('first', mutate)
        for component in (first, discarded):
            entity.add_component(component)
        assert not scene.is_active and not scene.is_playing
        scene.serialize()
        scene.update(0)
        scene.editor_update(0)
        assert not ticks and events == [('first', 'added'), ('discarded', 'added')]
        events.clear()
        scene.set_mode(SceneMode.STOP)
        assert scene.is_active and not scene.is_playing
        assert events == [('first', 'active'), ('discarded', 'removed'), ('late', 'added'), ('late', 'active')]
        events.clear()
        scene.update(0)
        assert not ticks
        scene.set_mode(SceneMode.PLAY)
        scene.set_mode(SceneMode.PLAY)
        assert scene.is_active and scene.is_playing and not events
        scene.update(0)
        assert ticks == ['first', 'late']
        entity.remove_component(first)
        assert events == [('first', 'inactive'), ('first', 'removed')]
        events.clear()
        scene.set_mode(SceneMode.INACTIVE)
        scene.set_mode(SceneMode.PLAY)
        assert events == [('late', 'inactive'), ('late', 'active')]
        assert modes == [(SceneMode.INACTIVE, SceneMode.STOP), (SceneMode.STOP, SceneMode.PLAY),
                         (SceneMode.PLAY, SceneMode.INACTIVE), (SceneMode.INACTIVE, SceneMode.PLAY)]
        events.clear()
        scene.destroy()
        assert events == [('late', 'inactive'), ('late', 'removed')]
        assert not scene.is_alive()
        subscription.unsubscribe()
        assert not subscription.active
        shutdown_player()
        """
    )


def test_departure_hooks_can_release_their_owner() -> None:
    _run_python(
        """
        from termin.bootstrap import bootstrap_player, shutdown_player
        from termin.scene import PythonComponent, SceneMode, TcScene

        bootstrap_player()
        class Probe(PythonComponent):
            def on_scene_inactive(self):
                events.append("inactive")
                release_owner()
            def on_removed(self):
                events.append("removed")

        for close_scene in (False, True):
            scene = TcScene.create("departure")
            entity = scene.create_entity("owner")
            events = []
            release_owner = scene.destroy if close_scene else lambda: scene.remove_entity(entity)
            probe = Probe()
            entity.add_component(probe)
            scene.set_mode(SceneMode.STOP)
            entity.remove_component(probe)
            assert events == ["inactive", "removed"]
            if close_scene:
                assert not scene.is_alive()
            else:
                assert scene.entity_count() == 0
                scene.destroy()

        scene = TcScene.create("close-on-stop")
        observed = []
        def close_on_stop(event):
            if event["mode"] == SceneMode.STOP:
                scene.destroy()
        closer = scene.subscribe_event("tc.scene.mode_changed", close_on_stop)
        watcher = scene.subscribe_event("tc.scene.mode_changed", lambda event: observed.append(event["mode"]))
        scene.set_mode(SceneMode.STOP)
        assert not scene.is_alive()
        assert observed == [SceneMode.INACTIVE]
        shutdown_player()
        """
    )
