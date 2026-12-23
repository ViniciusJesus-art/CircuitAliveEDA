"""Fail before compiling code models if the pinned Linux runtime is unpatched."""
import ctypes
from pathlib import Path
import sys


def verify(library):
    runtime = ctypes.CDLL(str(Path(library).resolve()))
    for feature in ('CallbacksV1', 'CIDER', 'PREDICTOR'):
        symbol = 'CircuitAliveNgspice' + feature
        try:
            marker = getattr(runtime, symbol)
        except AttributeError as error:
            raise RuntimeError(f'ngspice runtime is missing {symbol}; rebuild with the required source patch') from error
        marker.argtypes = []
        marker.restype = ctypes.c_int
        if marker() != 1:
            raise RuntimeError(f'Unexpected ngspice runtime marker: {symbol}')
    print(f'ngspice callback patch and CIDER/PREDICTOR ABI verified: {library}')


if __name__ == '__main__':
    verify(sys.argv[1])
