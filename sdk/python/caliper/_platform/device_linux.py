"""Linux device slots and the CUDA allocation owner."""


def cuda_capabilities(device):
    from .._machine_budget import _cuda_device_ordinal

    ordinal = _cuda_device_ordinal(device)
    if ordinal is None:
        return False, False
    try:
        from .._netio import _cuda_device_capabilities as query
        return query(ordinal)
    except (ImportError, OSError, OverflowError, TypeError):
        return False, False


def probe_device(device, active):
    # Only a shared pool keeps the ordinal of its memory decision.
    if active and device.index is None:
        import torch
        from .._machine_budget import _cuda_device_ordinal

        ordinal = _cuda_device_ordinal(device)
        if ordinal is not None:
            return torch.device("cuda", ordinal)
    return device


def source_device(value):
    import torch

    if isinstance(value, torch.Tensor) and value.device.type == "cuda":
        return value.device
    return None


def slot_device(device):
    import torch

    dev = torch.device(device)
    ordinal = dev.index if dev.index is not None else torch.cuda.current_device()
    return f"cuda:{ordinal}"


def supports_slots(device, extension):
    # The live client can query the driver without the network module.
    if getattr(device, "type", None) != "cuda":
        return False
    return bool(extension().cuda_slots_supported(int(slot_device(device).partition(":")[2])))


def needs_model_thread(devices):
    # An unbound derive creates the CUDA runtime on first use.
    return not devices


def startup_copies(device, publications, copy):
    # The model thread owns the CUDA storage that the program imports.
    return copy(publications) if device.type == "cuda" else None
