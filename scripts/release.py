#!/usr/bin/env python3
"""Cross-platform CircuitAliveEDA release entry point (Python 3.11+)."""
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools/circuitalive/release'))
from release_cli import main

if __name__ == '__main__':
    try:
        main()
    except (KeyboardInterrupt, EOFError):
        raise SystemExit('\nOperação cancelada.') from None
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        raise SystemExit(str(error)) from error
