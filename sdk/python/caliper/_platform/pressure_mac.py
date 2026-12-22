"""Pressure levels from XNU."""

from .pressure import PressureLevel

# XNU <sys/kern_memorystatus.h> VM pressure levels.
_XNU_VM_PRESSURE_NORMAL = 1
_XNU_VM_PRESSURE_WARNING = 2
_XNU_VM_PRESSURE_CRITICAL = 4


def parse_macos_vm_pressure_level(raw: int) -> PressureLevel:
    """Map an XNU ``kern.memorystatus_vm_pressure_level`` integer to ``PressureLevel``."""
    if raw >= _XNU_VM_PRESSURE_CRITICAL:
        return PressureLevel.CRITICAL
    if raw >= _XNU_VM_PRESSURE_WARNING:
        return PressureLevel.WARNING
    return PressureLevel.NORMAL
