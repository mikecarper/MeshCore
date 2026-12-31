"""Retain the measured Mini Repeater size policy in the final LTO link."""

Import("env")

# PlatformIO's build_flags apply these to compilation, but do not pass them
# to the LTO driver automatically. Keep this list matched by the profile test.
# No compiler/ABI, flash boundary or capacity check is overridden here.
if env["PIOENV"] == "wio-e5-mini_repeater":
    env.Append(LINKFLAGS=[
        "-fno-caller-saves",
        "-fno-tree-dominator-opts",
        "-fno-reorder-blocks",
        "-fno-reorder-functions",
        "-fno-tree-switch-conversion",
        "-fno-tree-loop-im",
        "-fno-tree-pre",
        "-fno-tree-slsr",
        "-fno-code-hoisting",
        "-flto-partition=one",
    ])
    # The FHSS plan parser links smaller without interprocedural pointer
    # analysis in GCC 14. Keep the ordinary Radio2 image unchanged.
    if any(item in ("MESH_FHSS_ONLY", "MESH_FHSS_ONLY=1") or
           (isinstance(item, (tuple, list)) and len(item) == 2 and
            item[0] == "MESH_FHSS_ONLY" and str(item[1]) == "1")
           for item in env.get("CPPDEFINES", ())):
        env.Append(LINKFLAGS=["-fno-ipa-pta"])
