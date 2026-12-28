"""ESP projects with embedded physical symbols and precompiled firmware.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import json
from pathlib import Path
import shutil
from schematic import Schematic


def firmware(root, directory, environments):
    destination = directory / 'firmware'
    destination.mkdir(exist_ok=True)
    source = root / 'qa/data/simulation/esp/network'
    (destination / 'src').mkdir(exist_ok=True)
    shutil.copy2(source / 'src/main.cpp', destination / 'src/main.cpp')
    configs, images = [], {}
    for environment in environments:
        small = environment.startswith('esp8266')
        chip = 'esp8266' if small else 'esp32'
        mode = ('blink' if environment.endswith('blink') else 'io' if environment.endswith('io')
                else 'peer' if environment.endswith('peer') else 'http')
        flags = (['-DCA_ESP8266'] if small else []) + (['-DCA_ESP_' + mode.upper()] if mode != 'http' else [])
        configs.append(f'[env:{environment}]\nplatform = ' + ('espressif8266@4.2.1' if small else 'espressif32@6.12.0')
                       + '\nboard = ' + ('d1_mini' if mode == 'blink' else 'esp12e' if small else 'esp32dev')
                       + '\nframework = arduino\nbuild_flags = ' + ' '.join(flags) + '\n')
        output = chip + '.caesp'
        if not (destination / output).is_file():
            raise FileNotFoundError(f'{destination / output}: rebuild with firmware/build.py first')
        images[environment] = dict(chip=chip, output=output, wifi=small and mode in ('http','peer'))
    (destination / 'platformio.ini').write_text('\n'.join(configs), encoding='utf-8')
    (destination / 'images.json').write_text(json.dumps(images, indent=2) + '\n', encoding='utf-8')
    for source_file, name in [
        (Path(__file__).with_name('esp_firmware.py'), 'build.py'),
        (root / 'tools/circuitalive/prepare_esp_firmware.py', 'prepare_esp_firmware.py'),
        (root / 'thirdparty/esp8266-emulator/scripts/network_profile.py', 'network_profile.py')]:
        shutil.copy2(source_file, destination / name)
    (destination / '.gitignore').write_text('.pio/\n__pycache__/\n', encoding='utf-8')
    shutil.copytree(Path(__file__).with_name('esp-licenses'), destination / 'licenses', dirs_exist_ok=True)
    (destination / 'README.md').write_text(
        '# Firmware ESP / ESP firmware\n\n'
        'Os CAESPs já estão prontos. Não compile para abrir ou simular o exemplo.\n'
        'Precompiled CAESPs are included. Opening or simulating never builds firmware.\n\n'
        'Para editar e gravar sem conversor, habilite a conexão IDE no modelo e use o Arduino IDE/PlatformIO com a porta CircuitAlive. Veja os exemplos esp8266_ide_upload e esp32_ide_upload.\n\nRegeneração opcional do pacote legado CAESP / Optional legacy CAESP rebuild (requires Python and PlatformIO):\n\n'
        '```sh\npython3 build.py\n# python3 build.py --env ' + environments[0] + '\n```\n\n'
        '`--pio /caminho/para/pio` seleciona o executável. No Windows use `python` e o caminho para `pio.exe`. '
        'O primeiro build pode baixar pacotes. `src/main.cpp` é o programa completo; '
        '`platformio.ini` fixa as versões das plataformas. O build substitui somente os CAESPs deste exemplo.\n\n'
        'Toolchains: ESP8266 Arduino 3.1.2 (espressif8266 4.2.1); '
        'ESP32 Arduino 2.0.17 / ESP-IDF 4.4.7 (espressif32 6.12.0). Flash: 4 MiB. '
        'O preparador mantém os bytes do firmware e confere SHA-256; o ESP8266 de rede também exige o ELF correspondente. '
        'Veja `licenses/NOTICE.md` para licenças e origem das dependências.\n', encoding='utf-8')


def module(root, s, chip, ref, nets, x, y, board=False, ide=False):
    model = json.loads((root / 'simulation/models' /
                        ('module_wemos_d1_mini.casim' if board else 'module_esp12f.casim' if chip == 'esp8266' else 'module_esp32_wroom32.casim')).read_text())
    mapping = {pin['port']: pin['id'] for pin in model['runtime']['pins']}
    wiring = {}
    for pin in model['pins']:
        logical = mapping.get(pin['id'])
        if pin['role'] == 'reference':
            wiring[pin['default_pin']] = 'GND'
        if logical == 'VCC':
            wiring[pin['default_pin']] = 'VCC'
        if logical in ('EN', 'RESET'):
            wiring[pin['default_pin']] = 'VCC'
        if logical in nets:
            wiring[pin['default_pin']] = nets[logical]
    fields = {'CA.Model': 'builtin:' + model['id'],
              'CA.Parameters': json.dumps({'sample_period': '1u', 'network_group': '' if board else 'ESP-demo', 'esp_ide': '1' if ide else '0'})}
    if not ide:
        fields['CA.Resources'] = json.dumps({'firmware': dict(path=f'firmware/{chip}.caesp', format='caesp', address=0)})
    s.symbol(model['matches']['library_ids'][0], ref, 'WEMOS_D1_mini' if board else 'ESP-12F' if chip == 'esp8266' else 'ESP32-WROOM-32',
             x, y, wiring, fields)


def make_examples(root, entry, supply, led):
    name = 'esp8266_blink'
    directory = entry('esp', name, name, 'WEMOS D1 mini: simple blink',
        'WEMOS D1 mini: blink simples',
        'ESP8266 firmware blinks D4 / GPIO2 every 250 ms without Wi-Fi or Host Bridge.',
        'Firmware ESP8266 pisca D4 / GPIO2 a cada 250 ms, sem Wi-Fi ou Host Bridge.', duration=.002,
        notes='D1 acende por 250 ms e apaga por 250 ms. LED ativo em LOW, ligado ao 3V3 por R1. '
            'U1 usa o mesmo núcleo ESP8266 do ESP-12F, com a pinagem WEMOS D1 mini. '
            'Alimente 3V3 (pino 8) e GND (pino 10). O regulador de 5 V e a ponte USB da placa não estão modelados; '
            'o pino 5V não alimenta o MCU neste perfil. Aguarde o boot; Stop/Play reinicia o firmware. '
            'O fonte está em firmware/src/main.cpp (CA_ESP_BLINK).\n\n'
            'D1 is active LOW, 250 ms on / 250 ms off. Supply 3.3 V at pin 8 and ground at pin 10. '
            'The 5 V regulator and onboard USB bridge are not modeled. Wait for boot, then inspect D1 or GPIO2 on the scope.')
    firmware(root, directory, ['esp8266blink'])
    s = Schematic(root, directory, name)
    supply(s, x=40, y=90)
    module(root, s, 'esp8266', 'U1', {'GPIO2':'BLINK'}, 145, 115, board=True)
    s.symbol('Device:R', 'R1', '1k', 240, 90, {'1':'VCC','2':'LED_A'})
    s.symbol('Device:LED', 'D1', 'LED', 275, 120, {'2':'LED_A','1':'BLINK'})
    s.probe('D4 / GPIO2', 'BLINK', 235, 175)
    s.text('WEMOS D1 mini / ESP8266: blink simples / simple blink')
    s.text('D4 = GPIO2 | LED ativo LOW / active LOW | 250 ms ON + 250 ms OFF. Sem Host / no Host.', y=27)
    s.save()

    for chip in ('esp8266', 'esp32'):
        name = chip + '_ide_upload'
        directory = entry('esp', name, name, chip.upper() + ': upload from Arduino / PlatformIO',
            chip.upper() + ': upload pelo Arduino / PlatformIO',
            'Blank virtual board accepts normal esptool uploads and Serial Monitor; no custom image converter.',
            'Placa virtual vazia recebe upload padrão e Monitor Serial; não exige conversor de firmware.', host=True,
            notes='Abra firmware/esp_upload/esp_upload.ino no Arduino IDE. Instale o pacote oficial '
                + ('ESP8266 3.1.2 e selecione LOLIN(WEMOS) D1 mini.' if chip == 'esp8266' else 'ESP32 2.0.17 e selecione ESP32 Dev Module.')
                + ' No CA, use Simulation model → Set up Arduino IDE, depois Play e autorize a porta serial virtual. '
                'Reinicie a IDE após a configuração e selecione a porta CircuitAlive correspondente a U1. '
                'Clique Upload normalmente; D1 pisca e o Monitor Serial (115200) mostra CA_ESP_IDE_READY. '
                'O firmware fica salvo em firmware/circuitalive por componente. Não há firmware inicial. '
                'PlatformIO: abra firmware e configure upload_port/monitor_port com a URL rfc2217 exibida no painel Host. '
                'A simulação deve continuar rodando durante upload/monitor. Host em 1× por padrão.\n\n'
                'Start simulation, authorize its virtual serial port, select your official board and CircuitAlive port, '
                'then Upload. No custom build script or firmware container is required. See firmware/README.md.')
        readme = directory / 'README.md'
        readme.write_text(readme.read_text(encoding='utf-8').replace(
            'Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada.',
            'Esta placa começa vazia: compile e grave pela IDE como em uma placa física; o fonte está em firmware/.').replace(
            'All required firmware and memory images are included and use relative paths. No compiler or download is needed.',
            'This virtual board starts blank. Compile and upload its firmware using your normal IDE.').replace(
            'Pause mantém conexões', 'Pause desconecta o cliente serial e mantém a porta').replace(
            'Pause retains connections', 'Pause disconnects the serial client and retains the port'), encoding='utf-8')
        destination = directory / 'firmware'
        (destination / 'esp_upload').mkdir(parents=True, exist_ok=True)
        (destination / 'src').mkdir(exist_ok=True)
        (destination / 'esp_upload/esp_upload.ino').write_text(
            '// SPDX-License-Identifier: MIT\n#include <Arduino.h>\n'
            'void setup() { pinMode(2, OUTPUT); Serial.begin(115200); }\n'
            'void loop() {\n  digitalWrite(2, HIGH); Serial.println("CA_ESP_IDE_READY"); delay(250);\n'
            '  digitalWrite(2, LOW); delay(250);\n  while (Serial.available()) Serial.write(Serial.read());\n}\n', encoding='utf-8')
        (destination / 'src/main.cpp').write_text('#include "../esp_upload/esp_upload.ino"\n', encoding='utf-8')
        (destination / 'platformio.ini').write_text(
            '[env:' + chip + ']\nplatform = ' + ('espressif8266@4.2.1' if chip == 'esp8266' else 'espressif32@6.12.0')
            + '\nboard = ' + ('d1_mini' if chip == 'esp8266' else 'esp32dev')
            + '\nframework = arduino\nupload_protocol = esptool\nmonitor_speed = 115200\n'
            '; Copy the active RFC2217 URL from the CA Host panel:\n'
            '; upload_port = rfc2217://127.0.0.1:PORT\n; monitor_port = rfc2217://127.0.0.1:PORT\n', encoding='utf-8')
        (destination / '.gitignore').write_text('.pio/\n', encoding='utf-8')
        (destination / 'README.md').write_text(
            '# Upload padrão ESP / Standard ESP upload\n\n'
            'Arduino IDE: abra `esp_upload/esp_upload.ino`, escolha a placa oficial '
            + ('LOLIN(WEMOS) D1 mini (ESP8266 core 3.1.2)' if chip == 'esp8266' else 'ESP32 Dev Module (ESP32 core 2.0.17)')
            + ', a porta CircuitAlive de U1 e clique Upload. Configure a integração no diálogo do modelo '
            'e reinicie a IDE após instalar o pacote oficial. Mantenha Play durante upload e Monitor Serial (115200).\n\n'
            'PlatformIO / VS Code: abra esta pasta como projeto. Copie a URL `rfc2217://127.0.0.1:PORT` '
            'do painel Host para `upload_port` e `monitor_port` no `platformio.ini`. Use Upload e Monitor normalmente.\n\n'
            'D1 pisca em GPIO2. O monitor mostra `CA_ESP_IDE_READY` e ecoa caracteres recebidos. '
            'O `.bin` padrão é gravado e persistido pelo CA, sem executar scripts específicos. '
            'A porta RFC2217 é virtual; não cria um dispositivo USB ou COM físico. '
            'Windows contemplado no código, sem teste nesta sessão.\n', encoding='utf-8')
        s = Schematic(root, directory, name)
        supply(s, x=40, y=90)
        module(root, s, chip, 'U1', {'GPIO2': 'BLINK'}, 145, 115, board=chip == 'esp8266', ide=True)
        led(s, 'BLINK', 1, 260, 120)
        s.probe('GPIO2', 'BLINK', 235, 180)
        s.text(chip.upper() + ': Arduino IDE / PlatformIO / esptool - upload normal')
        s.text('Play + autorizar porta / authorize port; Upload -> D1 blink. Serial 115200: CA_ESP_IDE_READY.', y=27)
        s.save()

    for chip in ('esp8266', 'esp32'):
        small = chip == 'esp8266'
        name = chip + '_io'
        pins = 'SCK=14, MOSI=13, MISO=12, CS=15; SDA=4, SCL=5' if small else 'SCK=18, MOSI=23, MISO=19, CS=5; SDA=21, SCL=22'
        directory = entry('esp', name, name, chip.upper() + ': SPI, I2C and UART',
            chip.upper() + ': SPI, I²C e UART',
            'Original Arduino firmware checks electrical SPI loopback, I2C NACK and UART output.',
            'Firmware Arduino verifica loopback SPI elétrico, NACK I²C e saída UART.', duration=.002,
            notes='D1 acende quando SPI recebe 0xA5 e o endereço I²C 0x48 responde NACK. '
                'Não há escravo I²C neste circuito: o NACK é esperado. MOSI e MISO estão interligados. '
                f'{pins}. UART TX=GPIO1 em 115200/8N1 envia `CA_IO_OK`; use o probe TX no osciloscópio. '
                'RX=GPIO3 possui pull-up. Aguarde o boot; Stop/Play reinicia o teste.\n\n'
                'D1 lights after SPI receives 0xA5 and absent I2C address 0x48 returns NACK. '
                'MOSI and MISO are wired together. TX=GPIO1, 115200/8N1, sends `CA_IO_OK`. '
                'Wait for boot; Stop/Play repeats the test. Cobertura ESP experimental / experimental ESP coverage.')
        firmware(root, directory, [chip + 'io'])
        s = Schematic(root, directory, name)
        supply(s, x=35, y=95)
        nets = {'GPIO2': 'RESULT', 'GPIO1': 'TX', 'GPIO3': 'RX',
                'GPIO13' if small else 'GPIO23': 'LOOPBACK',
                'GPIO12' if small else 'GPIO19': 'LOOPBACK',
                'GPIO14' if small else 'GPIO18': 'SCK',
                'GPIO15' if small else 'GPIO5': 'CS',
                'GPIO4' if small else 'GPIO21': 'SDA',
                'GPIO5' if small else 'GPIO22': 'SCL'}
        module(root, s, chip, 'U1', nets, 135, 125)
        for i, net in enumerate(('SDA', 'SCL', 'RX'), 10):
            s.symbol('Device:R', 'R' + str(i), '4.7k', 235 + (i - 10) * 40, 80,
                     {'1': 'VCC', '2': net})
        led(s, 'RESULT', 1, 250, 145)
        for i, net in enumerate(('TX', 'SCK', 'LOOPBACK', 'SDA', 'SCL')):
            s.probe(net, net, 45 + i * 65, 225)
        s.text(chip.upper() + ': loopback SPI / NACK I2C / UART 115200 8N1')
        s.text('D1 = sucesso / success; aguarde o boot / wait for boot. TX: CA_IO_OK.', y=27)
        s.text(pins, y=34)
        s.save()

    name = 'esp_wifi_udp'
    directory = entry('esp', name, name, 'ESP8266 + ESP32: local Wi-Fi UDP',
        'ESP8266 + ESP32: Wi-Fi UDP local',
        'Two original firmwares exchange UDP packets on the local virtual network without host sockets.',
        'Dois firmwares trocam pacotes UDP na rede virtual local, sem conexões externas.', duration=.002,
        notes='U1 (ESP-12F) recebe DHCP 10.0.2.15 e responde `CA_ACK` a `CA_PEER` na porta UDP 4200. '
            'U2 (ESP32) recebe 10.0.2.16 e envia a mensagem a cada 100 ms simulados. '
            'Para repetir a carga de 100 pacotes/s, compile com -DCA_ESP_PEER_INTERVAL_MS=10. '
            'D1/D3 (GPIO4) indicam associação/DHCP; D2/D4 (GPIO2) acendem após a troca. '
            'Aguarde alguns segundos simulados para concluir o boot. Ambos usam network_group=ESP-demo e SSID aberto PICSimLabWifi. '
            'Não exige Wi-Fi físico, Internet, libslirp ou autorização Host. Pode selecionar velocidade acima de 1×; '
            'a velocidade efetiva depende do boot, firmware e computador.\n\n'
            'U1 at 10.0.2.15 replies CA_ACK to U2 CA_PEER packets on UDP 4200. '
            'GPIO4 LEDs show DHCP readiness; GPIO2 LEDs show successful exchange. Wait for boot on both chips. '
            'No host sockets or external connection permissions are used. '
            'Cobertura ESP experimental / experimental ESP coverage.')
    firmware(root, directory, ['esp8266peer', 'esp32peer'])
    s = Schematic(root, directory, name)
    supply(s, x=30, y=90)
    for i, chip in enumerate(('esp8266', 'esp32')):
        module(root, s, chip, 'U' + str(i + 1), {'GPIO4': f'READY_{i}', 'GPIO2': f'UDP_{i}'},
               110 + i * 180, 135)
        led(s, f'READY_{i}', i * 2 + 1, 175 + i * 180, 90)
        led(s, f'UDP_{i}', i * 2 + 2, 175 + i * 180, 155)
    s.text('ESP8266 U1 <-> ESP32 U2: UDP 4200 / rede Wi-Fi local / local virtual Wi-Fi')
    s.text('D1/D3 = DHCP pronto / ready; D2/D4 = UDP OK. Sem acesso externo / no host access.', y=27)
    s.save()

    name = 'esp32_wifi_http'
    directory = entry('esp', name, name, 'ESP32: Wi-Fi HTTP through Host Bridge',
        'ESP32: Wi-Fi HTTP pela Host Bridge',
        'ESP32 firmware serves HTTP using its TCP/IP stack and virtual Wi-Fi; localhost is forwarded by NAT.',
        'Firmware ESP32 atende HTTP com sua pilha TCP/IP e Wi-Fi virtual; NAT encaminha localhost.', host=True,
        notes='Play → autorize TCP 127.0.0.1:8081 → 10.0.2.15:80. Aguarde D1 (GPIO4, DHCP pronto), '
            'então abra `http://127.0.0.1:8081/`. A resposta é `CircuitAlive ESP OK`; D2 (GPIO2) acende após a requisição. '
            'A Host Bridge fica em 1× por padrão, mas o boot pode executar abaixo de tempo real. '
            'Em clientes use timeout longo, por exemplo `curl --max-time 120 http://127.0.0.1:8081/`. '
            'HST1 aponta para U1 e requer libslirp >=4.9 e <5 (Linux: libslirp.so.0; Windows: libslirp-0.dll). '
            'Não requer driver, TAP ou controle do Wi-Fi físico. Saída para Internet está bloqueada. '
            'Windows foi considerado no código, mas não testado. Stop fecha a porta.\n\n'
            'Authorize localhost TCP 8081 to guest 10.0.2.15:80, wait for D1, then open the URL. '
            'D2 lights after a successful request. Requires libslirp >=4.9 and <5; Windows has not been tested. '
            'Cobertura ESP experimental / experimental ESP coverage.')
    firmware(root, directory, ['esp32'])
    s = Schematic(root, directory, name)
    supply(s, x=35, y=100)
    module(root, s, 'esp32', 'U1', {'GPIO4': 'READY', 'GPIO2': 'HTTP'}, 135, 130)
    identity = s.model_symbol('host_wifi')
    s.symbol(identity, 'HST1', 'Host virtual Wi-Fi', 280, 80, {'1': 'VCC', '2': 'GND'},
             {'CA.Model': 'builtin:host_wifi', 'CA.Parameters': json.dumps(
                 {'target': 'U1', 'transport': 'nat', 'address': '127.0.0.1', 'port': '8081',
                  'guest_ip': '10.0.2.15', 'guest_port': '80', 'outbound': '0'})}, True)
    led(s, 'READY', 1, 260, 140)
    led(s, 'HTTP', 2, 325, 140)
    s.text('ESP32 Wi-Fi + TCP/IP no firmware / in firmware: http://127.0.0.1:8081/')
    s.text('Play + autorizar / authorize; D1 = DHCP, D2 = HTTP OK. Host real: 1x.', y=27)
    s.save()
