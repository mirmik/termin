"""Read committed ground contacts from the Linux spider_contact_observer probe."""

import ctypes

import numpy as np


class Contact(ctypes.Structure):
    _fields_ = [
        (name, ctypes.c_double)
        for name in ("x", "y", "z", "gap", "normal_impulse", "tangent_speed", "tangent_travel", "work")
    ] + [("sliding", ctypes.c_int)]


class ContactProbe:
    def __init__(self):
        self.library = ctypes.CDLL(None)
        self.library.spider_begin_observation.restype = None
        self.library.spider_begin_observation.argtypes = []
        self.library.spider_contacts.restype = ctypes.POINTER(Contact)
        self.library.spider_contacts.argtypes = [ctypes.POINTER(ctypes.c_int)] * 3

    def begin(self):
        self.library.spider_begin_observation()

    def read(self, centers):
        count, evaluations, accepted = [ctypes.c_int() for _ in range(3)]
        rows = self.library.spider_contacts(ctypes.byref(count), ctypes.byref(evaluations), ctypes.byref(accepted))
        if accepted.value != 1:
            raise RuntimeError(f"Expected one committed contact set, got {accepted.value}")
        centers = np.asarray(centers)
        contacts = []
        for index in range(count.value):
            row = Contact.from_buffer_copy(rows[index])
            # The material point on a foot sphere is 25 mm from its center.
            # A tumbling robot can also strike the ground with its body.
            distance = np.linalg.norm(centers - (row.x, row.y, row.z), axis=1)
            leg = int(distance.argmin())
            contacts.append((leg if distance[leg] <= 0.030 else None, row))
        return evaluations.value, contacts
