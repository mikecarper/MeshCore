"""Keep display dependencies from shadowing the ESP32 framework's SD library."""
from pathlib import Path


def select_framework_sd(build_env):
    # Adafruit display dependencies can install arduino-libraries/SD into
    # libdeps. Both libraries are named SD, so lib_ignore would exclude both.
    # Filter discovery for this build only. Keep the package cache untouched.
    default_check = build_env.IsCompatibleLibBuilder
    framework = build_env.PioPlatform().get_package_dir("framework-arduinoespressif32")
    if not framework:
        return
    sd = (Path(framework) / "libraries" / "SD").resolve()

    def compatible(env, library, *args, **kwargs):
        if library.name == "SD" and Path(library.path).resolve() != sd:
            return False
        return default_check(library, *args, **kwargs)

    build_env.AddMethod(compatible, "IsCompatibleLibBuilder")


if "Import" in globals():
    Import("env")
    select_framework_sd(env)
