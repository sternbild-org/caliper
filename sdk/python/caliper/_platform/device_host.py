"""Local slots on hosts without the Linux stream adapter."""


def cuda_capabilities(device):
    return False, False


def probe_device(device, active):
    return device


def source_device(value):
    return None


def slot_device(device):
    raise ValueError(f"unsupported live slot device {device!r}")


def supports_slots(device, extension):
    return False


def needs_model_thread(devices):
    return False


def startup_copies(device, publications, copy):
    return None
