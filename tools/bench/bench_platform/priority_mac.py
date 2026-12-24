"""Match the foreground user-interactive scheduling class on Mac."""
import ctypes


def foreground():
    # The Darwin QoS API uses 0x21 for QOS_CLASS_USER_INTERACTIVE and 0 for no relative adjustment.
    ctypes.CDLL("/usr/lib/libSystem.dylib").pthread_set_qos_class_self_np(0x21, 0)
