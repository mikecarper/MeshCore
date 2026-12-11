"""Keep Windows ESP32 compiler commands below the CreateProcess limit.

The PowerSaving Arduino framework is installed under a long URL-derived
package directory. Its many SDK include paths can make GCC's cc1plus command
exceed the Windows command-line limit, even when PlatformIO uses a response
file for the outer GCC invocation.
"""

Import("env")

import hashlib
import os
from pathlib import Path


def framework_alias(project, package):
    import _winapi

    # A user can alternate between Arduino cores in the same checkout. Each
    # location gets its own alias. Never retarget or delete an existing path.
    framework = Path(package).resolve(strict=True)
    key = hashlib.sha256(os.fsencode(os.path.normcase(framework))).hexdigest()[:8]
    short = Path(project) / ".pio" / ("f" + key)
    if len(str(short)) >= len(package):
        return package
    short.parent.mkdir(parents=True, exist_ok=True)
    if not os.path.lexists(short):
        _winapi.CreateJunction(str(framework), str(short))
    if short.resolve() != framework:
        raise RuntimeError(f"Unexpected ESP32 framework location at {short}")
    return str(short)


def configure_windows_framework(build_env):
    platform = build_env.PioPlatform()
    get_package_dir = platform.get_package_dir
    name = "framework-arduinoespressif32"
    package = get_package_dir(name)
    if not package:
        return
    short = framework_alias(build_env.subst("$PROJECT_DIR"), package)
    if short != package:
        def short_package_dir(name):
            if name == "framework-arduinoespressif32":
                return short
            return get_package_dir(name)

        platform.get_package_dir = short_package_dir


if os.name == "nt":
    configure_windows_framework(env)
