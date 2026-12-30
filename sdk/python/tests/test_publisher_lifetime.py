"""The publisher must release a removed ring while its thread stays idle."""

import threading
import weakref

from caliper._ring import Publisher


def test_idle_publisher_releases_a_removed_ring():
    polled = threading.Event()

    class Ring:
        def poll(self):
            polled.set()
            return 0

    publisher = Publisher(threading.Lock())
    publisher.set_rings([Ring()])
    ring_ref = weakref.ref(publisher.rings[0])
    publisher.kick()
    try:
        polled.wait()
        # The publisher holds this lock until it finishes the pass.
        with publisher.lock:
            publisher.set_rings([])
            assert not publisher._wake.is_set()
            assert publisher._thread.is_alive()
            assert ring_ref() is None
    finally:
        publisher.stop()
        publisher._thread.join()
