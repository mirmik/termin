"""Readiness relay tests use a real socket, without a device or spacenavd."""

import queue
import socket
import threading

import pytest

from termin.editor_core import spacemouse_controller as module


class SocketSpnav:
    def __init__(self):
        self.reader, self.writer = socket.socketpair()
        self.reader.setblocking(False)
        self.poll_threads = []
        self.poll_error = False

    def spnav_open(self):
        return 0

    def spnav_fd(self):
        return self.reader.fileno()

    def spnav_close(self):
        self.reader.close()

    def spnav_poll_event(self, _pointer):
        self.poll_threads.append(threading.current_thread())
        if self.poll_error:
            return -1
        try:
            # One byte per event. EOF leaves the descriptor open, as in some libspnav versions.
            return len(self.reader.recv(1))
        except BlockingIOError:
            return 0


@pytest.fixture
def controller(monkeypatch):
    lib = SocketSpnav()
    monkeypatch.setattr(module, "_get_libspnav", lambda: lib)
    mouse = module.SpaceMouseController()
    try:
        yield mouse, lib
    finally:
        mouse.close()
        lib.reader.close()
        lib.writer.close()


@pytest.fixture
def connected(controller):
    mouse, lib = controller
    assert mouse.open(None, lambda: None)
    wakes = queue.Queue()
    mouse.set_wakeup(lambda: wakes.put((threading.current_thread(), len(lib.poll_threads))))
    return mouse, lib, wakes


def test_relay_wakes_once_per_batch_and_closes_with_pending_input(connected):
    mouse, lib, wakes = connected
    relay = mouse._wake_thread
    lib.writer.sendall(b"abc")
    assert wakes.get(timeout=2) == (relay, 0)
    assert not lib.poll_threads
    mouse.poll()
    assert set(lib.poll_threads) == {threading.current_thread()}
    with pytest.raises(BlockingIOError):
        lib.reader.recv(1)

    # A duplicate wake from the first batch would carry the old poll count.
    lib.writer.sendall(b"d")
    assert wakes.get(timeout=2) == (relay, len(lib.poll_threads))
    mouse.close()
    assert not relay.is_alive() and wakes.empty()
    assert not mouse.is_open and lib.spnav_fd() == -1


def test_idle_relay_detaches_without_closing_device(connected):
    mouse, lib, wakes = connected
    relay = mouse._wake_thread
    mouse.set_wakeup(None)
    assert not relay.is_alive() and wakes.empty()
    assert mouse.is_open and lib.spnav_fd() >= 0


def test_daemon_eof_wakes_owner_and_closes_without_readiness_spin(connected):
    mouse, lib, wakes = connected
    relay = mouse._wake_thread
    lib.writer.close()
    assert wakes.get(timeout=2) == (relay, 0)
    relay.join(timeout=2)
    assert not relay.is_alive() and wakes.empty()
    mouse.poll()
    assert not lib.poll_threads
    assert not mouse.is_open and lib.spnav_fd() == -1


def test_negative_poll_result_closes_connection(controller):
    mouse, lib = controller
    assert mouse.open(None, lambda: None)
    lib.poll_error = True
    mouse.poll()
    assert lib.poll_threads == [threading.current_thread()]
    assert not mouse.is_open and lib.spnav_fd() == -1


def test_relay_setup_failure_rolls_back_open_connection(controller, monkeypatch):
    mouse, lib = controller
    mouse.set_wakeup(lambda: None)

    def fail_socketpair():
        raise OSError("test socket allocation failure")

    monkeypatch.setattr(module.socket, "socketpair", fail_socketpair)
    with pytest.raises(OSError, match="allocation failure"):
        mouse.open(None, lambda: None)
    assert not mouse.is_open and lib.spnav_fd() == -1
    assert mouse._device_socket is None
    assert mouse._wake_thread is None
