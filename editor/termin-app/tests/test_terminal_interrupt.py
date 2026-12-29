from contextlib import closing
from queue import Queue
import signal
import socket
import threading

import pytest

from termin.editor_core.terminal_interrupt import TerminalInterruptController


@pytest.fixture
def previous_handler():
    handler = signal.getsignal(signal.SIGINT)
    wakeup_fd = signal.set_wakeup_fd(-1)
    yield handler
    signal.signal(signal.SIGINT, handler)
    signal.set_wakeup_fd(wakeup_fd)


def test_sigint_is_consumed_once_and_handler_restored(previous_handler):
    with closing(TerminalInterruptController()) as controller:
        controller.install()
        assert not controller.consume()
        signal.raise_signal(signal.SIGINT)
        assert controller.consume()
        assert not controller.consume()
    assert signal.getsignal(signal.SIGINT) is previous_handler


def test_relay_wakes_even_when_another_handler_owns_sigint(previous_handler):
    def replacement(signum, frame):
        pass

    wakes = Queue()
    with closing(TerminalInterruptController(lambda: wakes.put(threading.current_thread()))) as controller:
        controller.install()
        signal.raise_signal(signal.SIGINT)
        relay = wakes.get(timeout=2)
        assert relay is not threading.current_thread()
        assert controller.consume()

        # Only the low-level wakeup fd can notify the relay now.
        signal.signal(signal.SIGINT, replacement)
        signal.raise_signal(signal.SIGINT)
        assert wakes.get(timeout=2) is relay
        assert not controller.consume()
    controller.close()
    assert not relay.is_alive()
    assert signal.getsignal(signal.SIGINT) is replacement


@pytest.mark.parametrize("replace_fd", [False, True], ids=["restore-previous", "keep-replacement"])
def test_wakeup_fd_ownership_is_independent_of_sigint_handler(previous_handler, replace_fd):
    reader, writer = socket.socketpair()
    with reader, writer:
        writer.setblocking(False)
        previous_fd = signal.set_wakeup_fd(-1 if replace_fd else writer.fileno())
        try:
            with closing(TerminalInterruptController(lambda: None)) as controller:
                controller.install()
                if replace_fd:
                    signal.set_wakeup_fd(writer.fileno())
        finally:
            restored_fd = signal.set_wakeup_fd(previous_fd)
        assert restored_fd == writer.fileno()
        assert signal.getsignal(signal.SIGINT) is previous_handler
