import gc
import weakref

from termin.display import Display


def test_python_wrapper_loss_does_not_destroy_display_owned_surface(player_runtime, surface_factory):
    surface = surface_factory(320, 200)
    surface_ref = weakref.ref(surface)
    display = Display.from_surface(surface, name="external")
    handle = display.handle
    del surface
    del display
    gc.collect()

    # Native storage retains the surface until explicit destruction through any facade.
    assert surface_ref() is not None
    copied = Display.from_handle(*handle)
    assert copied.is_valid()
    assert copied.framebuffer_size() == (320, 200)
    assert copied.resize(640, 360)
    assert copied.framebuffer_size() == (640, 360)
    assert copied.destroy()
    gc.collect()
    assert surface_ref() is None
