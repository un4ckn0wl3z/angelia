import sys


def main():
    if len(sys.argv) < 2:
        from .ui import main as ui
        return ui()
    if sys.argv[1] == "--selftest":
        from .selftest import run
        return run(sys.argv[2])
    from . import config
    from .files import process
    failed = 0
    for source in sys.argv[1:]:
        try:
            print("✓", process(source, config.load()))
        except Exception as e:
            failed = 1
            print(f"⚠ {source}: {e}", file=sys.stderr)
    return failed


if __name__ == "__main__":
    sys.exit(main())
