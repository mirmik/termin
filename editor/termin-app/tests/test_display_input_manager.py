from contextlib import closing

from termin.display import BasicDisplayInputManager, _viewport_get_input_manager


def test_only_the_owner_can_release_viewport_input(viewport_display):
    display = viewport_display
    viewport, = display.viewports
    handle = viewport._viewport_handle()
    with closing(BasicDisplayInputManager(display.handle)) as owner:
        assert owner.tc_input_manager_ptr == display.tc_input_manager_ptr
        assert owner.add_viewport(*handle)
        original = _viewport_get_input_manager(*handle)
        assert original
        assert owner.add_viewport(*handle)
        with closing(BasicDisplayInputManager(display.handle)) as other:
            assert other.add_viewport(*handle)
            assert not other.remove_viewport(*handle)
        assert _viewport_get_input_manager(*handle) == original

        assert owner.remove_viewport(*handle)
        assert not owner.remove_viewport(*handle)
        assert not _viewport_get_input_manager(*handle)
        assert owner.add_viewport(*handle)
    assert not _viewport_get_input_manager(*handle)
