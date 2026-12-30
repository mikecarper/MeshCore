"""Expose Wire declarations for RTClib on STM32 targets with no I2C hardware in use."""

from pathlib import Path

Import("env")

if "Wire" in env.GetProjectOption("lib_ignore", []):
    # The active framework can be installed in a versioned package directory.
    # These targets use VolatileRTCClock and need no Wire interrupt handlers.
    framework = env.PioPlatform().get_package_dir("framework-arduinoststm32")
    env.AppendUnique(CPPPATH=[str(Path(framework) / "libraries/Wire/src")])
