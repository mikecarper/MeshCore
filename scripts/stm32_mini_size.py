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
        # On GCC 14 the Radio2 and FHSS variants both link smaller when
        # interprocedural pointer analysis is disabled at the LTO stage.
        "-fno-ipa-pta",
    ])
