"""Validate the programmable models shipped inside an installed application."""
import json
import hashlib
from pathlib import Path


def validate_programmable_assets(stage):
    stage = Path(stage).resolve()
    models = stage / 'share/circuitalive/models'
    required = ('mcu_arduino_uno_r3', 'mcu_atmega48p_p', 'mcu_atmega88p_p',
                'mcu_atmega168p_p', 'mcu_atmega328p_p', 'mcu_pic16f84a_p',
                'mcu_stm32f103c8tx', 'mcu_stm32f103cbtx', 'mcu_stm32f103r8tx', 'mcu_stm32f103rbtx',
                'mcu_stm32f427vgtx', 'mcu_stm32f427vitx', 'mcu_stm32f427zgtx', 'mcu_stm32f427zitx',
                'mcu_esp8266ex', 'module_esp01', 'module_esp12e', 'module_esp12f', 'module_wemos_d1_mini', 'module_esp32_wroom32',
                'host_uart', 'host_ethernet', 'host_network_uart', 'host_usb', 'host_wifi',
                'connector_usb_b', 'connector_usb_micro_b', 'ethernet_lan8742a',
                'module_uart_host', 'converter_ft232rl_host', 'module_wifi_at_host', 'module_esp32_at_host')
    for name in required:
        if not (models / (name + '.casim')).is_file():
            raise FileNotFoundError(f'Missing installed programmable model: {name}')
    count = 0
    for file in models.glob('*.casim'):
        model = json.loads(file.read_text(encoding='utf-8'))
        if 'runtime' not in model:
            continue
        count += 1
        runtime = model['runtime']
        engine = runtime.get('engine')
        if engine not in ('javascript', 'native'):
            raise ValueError(f'Unknown runtime engine for {file.name}: {engine}')
        # Native peripherals live in the worker and do not ship script modules.
        # JavaScript models still require a nonempty list of bundled modules.
        modules = runtime.get('modules', [])
        if (not isinstance(modules, list)
                or (engine == 'javascript' and not modules)
                or (engine == 'native' and modules)):
            raise ValueError(f'Invalid runtime modules for {file.name}: {engine}')
        for module in modules:
            if not isinstance(module, str) or not module:
                raise ValueError(f'Invalid runtime module path for {file.name}: {module}')
            path = (file.parent / module).resolve()
            if not path.is_relative_to(stage) or not path.is_file() or not path.stat().st_size:
                raise FileNotFoundError(f'Missing bundled runtime for {file.name}: {module}')
    for name in ('quickjs-ng', 'avr8js', 'stm32-pin-data', 'esp8266-emulator'):
        if not (stage / 'share/circuitalive/licenses' / name / 'LICENSE').is_file():
            raise FileNotFoundError(f'Missing bundled interpreter license: {name}')
    if not (stage / 'share/circuitalive/licenses/libslirp/COPYRIGHT').is_file():
        raise FileNotFoundError('Missing bundled libslirp ABI license')
    for name in ('boards.txt', 'platform.txt'):
        if not (stage / 'share/circuitalive/arduino/avr' / name).is_file():
            raise FileNotFoundError(f'Missing Arduino IDE platform asset: {name}')
    if not any((stage / 'bin' / name).is_file() and (stage / 'bin' / name).stat().st_size
               for name in ('circuitalive-arduino-discovery', 'circuitalive-arduino-discovery.exe')):
        raise FileNotFoundError('Missing Arduino IDE discovery/upload/monitor helper')
    if not any((stage / 'bin' / name).is_file() and (stage / 'bin' / name).stat().st_size
               for name in ('circuitalive-esp-worker', 'circuitalive-esp-worker.exe')):
        raise FileNotFoundError('Missing isolated ESP CPU helper')
    backend = stage / 'lib/circuitalive/esp32'
    library = next((backend / name for name in ('libqemu-xtensa.so', 'libqemu-xtensa.dll')
                    if (backend / name).is_file()), None)
    if library is None:
        raise FileNotFoundError('Missing ESP32 backend; run tools/circuitalive/build_esp32_backend.py before configuring CMake')
    assets = stage / 'share/circuitalive/esp32'
    for name in ('esp32-v3-rom.bin', 'esp32-v3-rom-app.bin', 'manifest.json'):
        if not (assets / name).is_file():
            raise FileNotFoundError(f'Missing ESP32 backend asset: {name}')
    manifest = json.loads((assets / 'manifest.json').read_text(encoding='utf-8'))
    if manifest.get('abi') != 2:
        raise ValueError('ESP32 backend must provide the bounded clock-grant ABI 2')
    if manifest.get('library_sha256') != hashlib.sha256(library.read_bytes()).hexdigest():
        raise ValueError('ESP32 library does not match the installed manifest')
    name = manifest.get('source_archive', '')
    if not name or Path(name).name != name:
        raise ValueError('Invalid ESP32 corresponding source archive name')
    source = stage / 'share/circuitalive/sources/esp32-qemu' / name
    if not source.is_file():
        raise FileNotFoundError('Missing ESP32 corresponding source archive')
    if manifest.get('source_sha256') != hashlib.sha256(source.read_bytes()).hexdigest():
        raise ValueError('ESP32 corresponding sources do not match the installed manifest')
    if not (stage / 'share/circuitalive/licenses/esp32-qemu/COPYING').is_file():
        raise FileNotFoundError('Missing ESP32 QEMU license')
    if not (stage / 'share/circuitalive/licenses/esp8266-sdk-signatures/NOTICE.md').is_file():
        raise FileNotFoundError('Missing ESP8266 SDK identification data notice')
    return count
