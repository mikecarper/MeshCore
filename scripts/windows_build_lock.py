"""Hold native file locks for the lifetime of a Git Bash build."""

from contextlib import ExitStack
import msvcrt
from pathlib import Path
import sys


def main(paths):
    with ExitStack() as locks:
        for path in paths:
            handle = locks.enter_context(Path(path).open("a+b"))
            handle.seek(0)
            try:
                msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
            except OSError as error:
                print(f"Cannot acquire build lock {path} ({error})", file=sys.stderr)
                return 1

        # The shell waits for confirmation before it invokes PlatformIO.
        # Closing the pipe, including on an early exit, releases both locks.
        print("locked", flush=True)
        sys.stdin.readline()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
