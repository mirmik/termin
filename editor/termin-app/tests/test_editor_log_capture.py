from contextlib import closing
import logging
import threading

from termin.base import log
from termin.editor_core.editor_log_capture import EditorLogCapture
from termin.editor_core.editor_log_model import EditorLogModel
from termin.editor_native.editor_log import build_native_editor_log
from termin.gui_native import Rect


def test_worker_wakes_once_and_owner_presents_each_batch(text_document, click_label):
    model = EditorLogModel()
    logger = logging.Logger("game")
    renders, wakes = [], []
    panel = build_native_editor_log(text_document, model, lambda: renders.append(threading.get_ident()))
    message = "long editor log message " * 12

    def produce():
        log.info(message)
        logger.warning("python record")

    with closing(panel), closing(EditorLogCapture(model, drain_batch_size=1, python_logger=logger)) as capture:
        assert text_document.add_root(panel.root.handle)
        capture.set_wakeup(lambda: wakes.append(threading.get_ident()))
        worker = threading.Thread(target=produce)
        worker.start()
        worker.join(timeout=2)
        assert not worker.is_alive() and wakes == [worker.ident]
        assert not renders and not model.text

        assert capture.drain() and capture.has_pending
        assert panel.output_model.text == f"[INFO] {message}"
        text_document.layout_roots(Rect(0, 0, 180, 180))
        assert panel.output.visual_line_count > len(panel.output_model.lines)
        assert capture.drain() and not capture.has_pending
        assert not capture.drain()
        assert panel.output_model.text.splitlines() == [f"[INFO] {message}", "[WARN] game: python record"]
        assert renders == [threading.get_ident()] * 2
        click_label("Clear")
        assert not model.text and not panel.output_model.text
        log.info("next burst")
        assert wakes == [worker.ident, threading.get_ident()]
        capture.set_wakeup(None)
        assert capture.drain()
        log.info("detached")
    log.info("after close")
    assert len(wakes) == 2 and model.text.splitlines() == ["[INFO] next burst", "[INFO] detached"]
    assert not capture.has_pending


def test_close_flushes_backlog_after_overflow_and_restores_python_logger():
    model = EditorLogModel()
    logger = logging.Logger("watchdog.observers.inotify_buffer", logging.ERROR)
    with closing(EditorLogCapture(model, capacity=2, drain_batch_size=1, python_logger=logger)) as capture:
        log.info("old")
        log.info("keep")
        logger.debug("in-event noise")
        logger.warning("observer warning")

    assert model.text.splitlines() == [
        "[WARN] Editor log capture dropped 1 oldest record(s)",
        "[INFO] keep",
        "[WARN] watchdog.observers.inotify_buffer: observer warning",
    ]
    assert logger.level == logging.ERROR and not logger.handlers
    assert not capture.drain()
