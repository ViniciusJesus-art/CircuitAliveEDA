#!/usr/bin/env python3
"""Regenerate the self-contained New-Feature demo collection. No firmware is built on open.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import json
from pathlib import Path
import shutil
from schematic import Schematic
from firmware import uart_echo, wifi_http
from esp import make_examples as esp_examples

ROOT = Path(__file__).resolve().parents[3]
DEST = ROOT/'demos/simulation/New-Feature'
DATA = ROOT/'qa/data/simulation/stm32'

CATEGORIES = [
    ('basic','01_basico','Basics','Básico'), ('analog','02_analogico','Analog and power','Analógico e fontes'),
    ('digital','03_digital','Digital logic','Lógica digital'), ('memory','04_memoria','Memory','Memória'),
    ('ir','05_infravermelho','Infrared and audio','Infravermelho e áudio'),
    ('avr','06_atmega','ATmega and Arduino','ATmega e Arduino'),
    ('stm32','07_stm32','STM32','STM32'), ('host','08_host_interfaces','Host Interfaces','Interfaces com o computador'),
    ('systems','09_sistemas','Integrated systems','Sistemas integrados'),
    ('esp','10_esp','ESP8266 and ESP32','ESP8266 e ESP32')]
EXAMPLES = []


def entry(area, identity, stem, en, pt, description, descricao, host=False, diagnostic=False, notes='', duration=.002):
    folder = next(c[1] for c in CATEGORIES if c[0] == area)
    directory = DEST/folder/identity
    directory.mkdir(parents=True, exist_ok=True)
    prefix = directory.relative_to(DEST).as_posix()+'/'
    advanced = area == 'host' and identity in ('terminal_tcp','terminal_pty','stm32_http','wifi_at_http')
    if advanced:
        en = 'Advanced test: ' + en
        pt = 'Teste avançado: ' + pt
        description = 'Explicit protocol abstraction. ' + description
        descricao = 'Abstração explícita de protocolo. ' + descricao
        notes = ('Este exemplo é um adaptador de teste. Para comportamento de hardware, use os exemplos com conector USB ou PHY físico. '
                 'Não implementa um controlador Ethernet, um chip USB–UART ou CPU/rádio ESP.\n\n' + notes)
    item = dict(id=identity, category=area, title=dict(en=en,pt_BR=pt),
                description=dict(en=description,pt_BR=descricao), project=prefix+stem+'.kicad_pro',
                schematic=prefix+stem+'.kicad_sch', readme=prefix+'README.md', host_access=host,
                status='diagnostic' if diagnostic else 'ready', test_duration=duration,
                connection_kind='test-abstraction' if advanced else 'physical-component' if area == 'host' and identity != 'usb_diagnostico' else 'diagnostic' if diagnostic else 'none')
    EXAMPLES.append(item)
    access_pt = ('Play pede autorização antes de abrir recursos externos. Negar cancela a simulação. '
                 'Os destinos padrão são locais; Pause mantém conexões e Stop fecha e revoga a permissão.' if host else
                 'Este exemplo não usa a Host Bridge e não pede autorização de conexão externa.')
    access_en = ('Play requests authorization before opening external resources. Deny cancels the simulation. '
                 'Defaults use localhost; Pause retains connections, Stop closes them and revokes access.' if host else
                 'This example does not use Host Bridge and requires no external connection authorization.')
    (directory/'README.md').write_text(f'# {pt} / {en}\n\n{descricao}\n\n'
        f'Abra `{stem}.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; '
        'firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. '
        'O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.\n\n'
        f'{access_pt}\n\n{notes}\n\n'
        f'## English\n\n{description}\n\nOpen `{stem}.kicad_pro`, open the schematic and press Play. '
        'All required firmware and memory images are included and use relative paths. No compiler or download is needed. '
        'Examples open directly. Use Save as to keep a separate working version.\n\n'
        f'{access_en}\n\n'
        + ('Cobertura STM32 experimental. / STM32 coverage is experimental.\n' if area in ('stm32','host','systems') else ''), encoding='utf-8')
    return directory


def copied(area, identity, stem, en, pt, description, descricao, extra=(), notes=''):
    directory = entry(area,identity,stem,en,pt,description,descricao,notes=notes)
    # These curated schematics and resources are maintained in the collection.
    # Regeneration must not require the former, separate circuitalive demo tree.
    for extension in ('.kicad_sch','.kicad_pro'):
        if not (directory/(stem+extension)).is_file():
            raise FileNotFoundError(directory/(stem+extension))
    for path in extra:
        if not (directory/Path(path).name).exists():
            raise FileNotFoundError(directory/Path(path).name)


def hal_firmware(directory, name):
    firmware = directory/'firmware'
    firmware.mkdir(exist_ok=True)
    for file in (name+'.elf',name+'.hex','main.c','io.c','dac.c','firmware.ld','build.py',
                 'stm32f1xx_hal_conf.h','stm32f4xx_hal_conf.h','ST-LICENSE.txt','CMSIS-LICENSE.txt','README.md'):
        shutil.copy2(DATA/file,firmware/file)


def supply(s, value='3.3', net='VCC', ref='V1', x=30, y=75):
    s.symbol('Simulation_SPICE:VDC',ref,value,x,y,{'1':net,'2':'GND'})


def mcu(s, f4, firmware, nets=None, x=110, y=130, ref='U1', sample_period='.5u'):
    identity = 'MCU_ST_STM32F4:STM32F427VITx' if f4 else 'MCU_ST_STM32F1:STM32F103C8Tx'
    model = json.loads((ROOT/'simulation/models'/('mcu_stm32f427vitx.casim' if f4 else 'mcu_stm32f103c8tx.casim')).read_text(encoding='utf-8'))
    wiring = {}
    for pin in model['pins']:
        label = pin['label']
        if label in ('VDD','VDDA','VREF+','VBAT'):wiring[pin['default_pin']]='VCC'
        if label in ('VSS','VSSA','VREF-','BOOT0'):wiring[pin['default_pin']]='GND'
        if label in (nets or {}):wiring[pin['default_pin']]=nets[label]
    fields = {'CA.Model':'builtin:'+model['id'], 'CA.Parameters':json.dumps({'sample_period':sample_period}),
              'CA.Resources':json.dumps({'firmware':dict(path='firmware/'+firmware,format='auto',address=0)})}
    s.symbol(identity,ref,identity.split(':')[1],x,y,wiring,fields)


def led(s, net, index, x, y):
    s.symbol('Device:R','R'+str(index),'1k',x,y,{'1':net,'2':'LED_'+str(index)})
    s.symbol('Device:LED','D'+str(index),'LED',x+25,y+15,{'2':'LED_'+str(index),'1':'GND'})


def host_symbol(s, model, ref, nets, params, x=200, y=100):
    identity = s.model_symbol(model)
    metadata = json.loads((ROOT/'simulation/models'/(model+'.casim')).read_text(encoding='utf-8'))
    fields = {'CA.Model':'builtin:'+model,'CA.Parameters':json.dumps(params)}
    if metadata.get('default_footprint'):fields['Footprint']=metadata['default_footprint']
    title={'host_uart':'Host UART','host_network_uart':'Host TCP','host_usb':'Host USB','host_ethernet':'Host Ethernet RMII',
           'module_uart_host':'UART / Host','module_wifi_at_host':'Wi-Fi AT'}[model]
    s.symbol(identity,ref,title,x,y,nets,fields,metadata.get('simulation_only',False))


def usb_examples():
    for f4 in (False, True):
        family='F427' if f4 else 'F103';name='f427-usb' if f4 else 'f103-usb'
        identity='stm32'+family.lower()+'_usb_cdc'
        directory=entry('host',identity,identity,f'STM32{family}: USB CDC with Micro-B connector',f'STM32{family}: USB CDC com conector Micro-B',
            'Physical Micro-B connector automatically routes the firmware USB controller. Firmware owns CDC descriptors and echo. Requires an installed USB/IP client driver.',
            'Conector Micro-B físico associa automaticamente o controlador USB do firmware. O firmware fornece os descritores CDC e o eco. Requer cliente USB/IP instalado.',host=True,
            notes='Play → autorizar a escuta local 127.0.0.1:3240 → aguarde listening. '
                  'Com USB/IP e vhci_hcd já preparados no Linux, liste com `usbip list -r 127.0.0.1` e anexe com '
                  '`usbip attach -r 127.0.0.1 -b 1-1`. A anexação pode exigir privilégios do sistema. '
                  'Abra a porta CDC criada pelo sistema. Stop desconecta o dispositivo. Execute um exemplo por vez na porta padrão. '
                  'A primeira inicialização USB pode ser lenta. Se o cliente atingir timeout, aguarde o firmware e repita a conexão. '
                  'O CircuitAlive não instala drivers nem carrega módulos de kernel. Windows requer cliente/controlador USB/IP compatível; não validado aqui. '
                  'Sem driver, use o cliente de teste Python fornecido. Ele valida descritores e eco USB/IP, sem criar uma porta CDC no sistema.\n\n'
                  'Start Play, authorize localhost:3240, wait for listening, then explicitly attach with an installed USB/IP virtual host controller. '
                  'Alternatively run `python3 usbip_probe.py` for a user-space protocol check. This check does not create an OS serial device.')
        firmware=directory/'firmware';firmware.mkdir(exist_ok=True)
        source=ROOT/'qa/data/simulation/stm32_usb'
        for file in (name+'.elf',name+'.hex',name+'.bin','main.c','build.py','firmware.ld',
                     'stm32f1xx_hal_conf.h','stm32f4xx_hal_conf.h','ST-LICENSE.txt','CMSIS-LICENSE.txt','README.md'):
            shutil.copy2(source/file,firmware/file)
        shutil.copy2(ROOT/'tools/circuitalive/examples/usbip_probe.py',directory/'usbip_probe.py')
        s=Schematic(ROOT,directory,identity);supply(s);mcu(s,f4,name+'.elf',{'PA11':'USB_DM','PA12':'USB_DP'},sample_period='20u')
        s.symbol('Connector:USB_B_Micro','J1','USB_B_Micro',240,100,
            {'1':'VBUS_5V','2':'SOCKET_DM','3':'SOCKET_DP','5':'GND','SH':'GND'})
        s.symbol('Device:R','R1','22',195,85,{'1':'SOCKET_DP','2':'USB_DP'})
        s.symbol('Device:R','R2','22',215,85,{'1':'SOCKET_DM','2':'USB_DM'})
        s.text(f'STM32{family}: USB FS CDC / conector Micro-B + resistores 22 ohm');s.text('USB/IP localhost:3240 — requer driver e attach / requires driver and attach.',y=27);s.save()


def ethernet_examples():
    identity='stm32f427_ethernet_http'
    directory=entry('host',identity,identity,'STM32F427: Ethernet lwIP HTTP / UDP','STM32F427: Ethernet lwIP HTTP / UDP',
        'Physical LAN8742A automatically attaches the firmware RMII MAC. ST HAL ETH and lwIP run TCP/HTTP and UDP; libslirp connects the virtual cable to localhost.',
        'LAN8742A físico associa automaticamente o MAC RMII do firmware. ST HAL ETH e lwIP executam TCP/HTTP e UDP; libslirp conecta o cabo virtual ao computador.',host=True,
        notes='Play → revise e autorize TCP 127.0.0.1:8080 → 10.0.2.15:80. Aguarde o firmware iniciar e abra '
            '`http://127.0.0.1:8080/` em um navegador. A resposta deve conter `CircuitAlive STM32F427 lwIP HTTP`. '
            'É necessário libslirp 4.9 ou superior da série 4; o pacote Linux o inclui quando disponível na compilação. '
            'Não requer root, TAP, driver ou scripts. O firmware possui a pilha TCP/IP; não é o adaptador TCP por UART. '
            'Conexões de saída e encaminhamento DNS ficam bloqueados por padrão. Windows requer libslirp-0.dll compatível e ainda não foi validado. '
            'A execução pode ser lenta e aplicações externas podem atingir seus timeouts; ajuste-os quando possível. '
            'Para eco UDP: pare, altere as opções avançadas de U2 para protocolo udp e porta do firmware 7, Play e autorize novamente; '
            'envie um datagrama UDP para 127.0.0.1:8080. Para TAP, prepare a interface e a rede separadamente; não há configuração automática.\n\n'
            'Start Play and authorize TCP localhost:8080 to 10.0.2.15:80, wait for firmware startup, then open '
            '`http://127.0.0.1:8080/`. Requires libslirp >=4.9 and <5; no driver/root is needed. '
            'Outbound traffic is blocked by default. For UDP binary echo, Stop, select udp / guest port 7, then Play and authorize again. '
            'This model uses real firmware networking, not UART sockets or Wi-Fi peripheral emulation.',duration=.003)
    source=ROOT/'qa/data/simulation/stm32_ethernet';firmware=directory/'firmware';firmware.mkdir(exist_ok=True)
    shutil.copytree(source,firmware,dirs_exist_ok=True,ignore=shutil.ignore_patterns('__pycache__','*.pyc'))
    nets={'PA1':'RMII_REF_CLK','PA2':'RMII_MDIO','PC1':'RMII_MDC','PA7':'RMII_CRS_DV','PC4':'RMII_RXD0',
        'PC5':'RMII_RXD1','PB11':'RMII_TX_EN','PB12':'RMII_TXD0','PB13':'RMII_TXD1'}
    s=Schematic(ROOT,directory,identity);supply(s);mcu(s,True,'f427-ethernet.elf',nets,sample_period='20u')
    names=['REF_CLK','MDIO','MDC','CRS_DV','RXD0','RXD1','TX_EN','TXD0','TXD1']
    wiring={'1':'VCC','2':'GND',**{str(i+3):'RMII_'+n for i,n in enumerate(names)}}
    phy={'1':'VCC','9':'VCC','19':'VCC','25':'GND','15':'VCC','10':'GND',
         '14':'RMII_REF_CLK','12':'RMII_MDIO','13':'RMII_MDC','11':'RMII_CRS_DV',
         '8':'RMII_RXD0','7':'RMII_RXD1','16':'RMII_TX_EN','17':'RMII_TXD0','18':'RMII_TXD1'}
    s.symbol('Interface_Ethernet:LAN8742A','U2','LAN8742A',240,130,phy)
    s.text('STM32F427: HAL ETH + lwIP / servidor HTTP no firmware')
    s.text('Autorizar TCP localhost:8080 → 10.0.2.15:80. Abra http://127.0.0.1:8080/ após Play.',y=27);s.save()


def arduino_ide_example():
    directory=entry('avr','arduino_ide','arduino_ide','Arduino IDE upload and Serial Monitor',
        'Arduino IDE: upload e Monitor Serial',
        'Upload a real sketch from Arduino IDE to the simulated Uno R3.',
        'Grave um sketch real pela Arduino IDE diretamente no Uno R3 simulado.',host=True,
        notes='Linux. Play configura a integração automaticamente na primeira execução; instale Arduino AVR Boards e reinicie a IDE. '
        'Selecione CircuitAlive Uno R3 (simulation) e a porta CircuitAlive. O sketch de teste está em UnoUpload/. '
        'Play inicial carrega initial.hex (LED ligado); uploads ficam salvos em firmware/circuitalive e são retomados. Monitor Serial: 9600 baud. '
        'Pause recusa gravações; retome antes de Upload.\n\n'
        'Linux. Play sets up the integration automatically on the first run; install Arduino AVR Boards and restart the IDE. '
        'Select CircuitAlive Uno R3 (simulation) and its CircuitAlive port. Upload UnoUpload/; Serial Monitor: 9600 baud. '
        'Uploads are saved in firmware/circuitalive and restored on subsequent runs. Resume before uploading.')
    firmware=directory/'firmware';firmware.mkdir(exist_ok=True)
    (firmware/'initial.asm').write_text('; SPDX-License-Identifier: GPL-3.0-or-later\n'
        '; ATmega328P / 16 MHz: D13 output HIGH; wait forever.\n'
        'ldi r16, 0x20\nout 0x04, r16\nout 0x05, r16\nhere: rjmp here\n')
    data=bytes.fromhex('00e204b905b9ffcf');record=bytes([len(data),0,0,0])+data
    (firmware/'initial.hex').write_text(':'+record.hex().upper()+f'{(-sum(record))&255:02X}\n:00000001FF\n')
    sketch=directory/'UnoUpload';sketch.mkdir(exist_ok=True)
    (sketch/'UnoUpload.ino').write_text('// SPDX-License-Identifier: GPL-3.0-or-later\n'
        '// Upload normally to CircuitAlive Uno R3 (simulation). Serial Monitor: 9600 baud.\n'
        'void setup() { pinMode(LED_BUILTIN, OUTPUT); digitalWrite(LED_BUILTIN, LOW); Serial.begin(9600); }\n'
        'void loop() { if (Serial.available()) { const char c = Serial.read(); Serial.write(c);\n'
        "  if (c == '1') digitalWrite(LED_BUILTIN, HIGH); if (c == '0') digitalWrite(LED_BUILTIN, LOW); } }\n")
    s=Schematic(ROOT,directory,'arduino_ide');supply(s,'5',x=30,y=100)
    s.symbol('MCU_Module:Arduino_UNO_R3','A1','Arduino_UNO_R3',110,130,
        {'3':'VCC','5':'VCC','6':'GND','7':'GND','29':'GND','28':'LED','30':'VCC'},
        {'CA.Parameters':json.dumps({'arduino_ide':'1'}),
         'CA.Resources':json.dumps({'firmware':{'path':'firmware/initial.hex','format':'ihex','address':0}})})
    led(s,'LED',1,220,120)
    s.text('Arduino IDE: Uno R3 virtual / virtual Uno R3')
    s.text('Play + autorizar / authorize. Upload pela IDE / from IDE. Monitor Serial 9600: 1 = LED ON, 0 = OFF.',y=27)
    s.save()


def make_collection():
    for license in ('LICENSE.GPLv3','LICENSE.CC-BY-SA-4.0'):
        source = ROOT/license
        if not source.is_file(): source = ROOT/'Licenses'/license
        shutil.copy2(source,DEST/license)
    copied('basic','led_resistor','standard_library_led','LED and resistor','LED e resistor',
           '5 V, a current-limiting resistor and an LED.','Fonte de 5 V, resistor limitador e LED.')
    copied('basic','rc_chave_led','interactive_rc_led','RC, switch and LED','RC, chave e LED',
           'Click SW1 to charge or discharge the capacitor.','Clique em SW1 para carregar ou descarregar o capacitor.')
    copied('basic','medicoes','measurement_probes','Voltage, current and power probes','Medições de tensão, corrente e potência',
           'Inspect V/A/W and oscilloscope measurements.','Inspecione as medições V/A/W e o osciloscópio.')
    copied('analog','osciloscopio_rc','scope_rc','RC oscilloscope','Osciloscópio RC',
           'Observe capacitor charge and discharge.','Observe a carga e descarga do capacitor.')
    copied('analog','retificador','analog_rectifier','Rectifier and capacitor','Retificador e capacitor',
           'Sine source, 1N4007 and a smoothing capacitor.','Fonte senoidal, 1N4007 e capacitor de filtragem.')
    copied('analog','ne555','ne555_astable','NE555 astable','NE555 astável',
           'Inspect the oscillator output and timing capacitor.','Inspecione a saída do oscilador e seu capacitor de temporização.')
    copied('analog','reguladores','linear_regulators','Linear regulators','Reguladores lineares',
           'Compare regulation and electrical loading.','Compare regulação e carga elétrica.')
    copied('digital','portas_nand','digital_74hc00','74HC00 logic gates','Portas lógicas 74HC00',
           'Use SW1/SW2 and the digital pin indicators.','Use SW1/SW2 e os indicadores digitais dos pinos.')
    copied('digital','pipeline','digital_74hc74_pipeline','NE555 and 74HC74 pipeline','Pipeline NE555 e 74HC74',
           'Clocked two-stage register with scope probes.','Registrador de dois estágios com clock e probes de osciloscópio.',
           notes='Use velocidade 0,001× para acompanhar as bordas. / Use 0.001× speed to inspect clock edges.')
    copied('memory','eprom_sram','memory_images','EPROM and SRAM images','Imagens de EPROM e SRAM',
           'Inspect and export memory; SW1 changes the EPROM bank.','Inspecione e exporte a memória; SW1 muda o banco da EPROM.',
           extra=('memory_images',),notes='Botão direito em U1/U2 → Ver memória. / Right-click U1/U2 → View memory.')
    directory = entry('ir','ir_audio','simulation_outputs_ir_audio','IR link, display and audio','Enlace IR, display e áudio',
           'Optical transmitter/receiver link, display and simulated audio.','Enlace óptico entre emissor e receptor, display e áudio simulado.',duration=.0005)
    for file in ('simulation_outputs_ir_audio.kicad_sch','simulation_outputs_ir_audio.kicad_pro','ir_burst_source.casim'):
        if not (directory/file).is_file():raise FileNotFoundError(directory/file)
    directory = entry('avr','uno_adc','uno_adc','ATmega328P ADC and LED','ATmega328P: ADC e LED',
           'Preloaded real AVR firmware reads A0; adjust RV1 to control D13.','Firmware AVR real lê A0; ajuste RV1 para controlar D13.',host=True,duration=.0005)
    for file in ('uno_adc.kicad_sch','uno_adc.kicad_pro','uno_adc.asm','uno_adc.hex','uno_adc.bin'):
        if not (directory/file).is_file():raise FileNotFoundError(directory/file)
    arduino_ide_example()
    entry('avr','Uno_Display_16x2','Uno_Display_16x2','Arduino Uno and 16x2 LCD',
        'Arduino Uno e display 16×2',
        'User-created Uno project with a parallel LCD and preloaded Arduino firmware.',
        'Projeto do usuário com Uno, LCD paralelo e firmware Arduino já gravado.',host=True,duration=.002,
        notes='O firmware fornecido exibe `CircuitAliveEDA!` e uma indicação `Running`. Ajuste RV1 para o contraste. '
              'Este projeto mantém a integração Arduino IDE habilitada: Play pede autorização para a porta da placa. '
              'O binário enviado pelo usuário está em firmware/circuitalive/; não há sketch-fonte incluído neste projeto. '
              'A associação inicial também aponta para esse binário por caminho relativo, permitindo abrir uma cópia.\n\n'
              'The supplied firmware displays CircuitAliveEDA! and a Running indicator. RV1 adjusts contrast. '
              'Arduino IDE integration is enabled; Play requests board port authorization. '
              'The user-uploaded binary is included; the sketch source was not supplied.')
    esp_examples(ROOT, entry, supply, led)
    for f4,identity in ((False,'stm32f103_gpio'),(True,'stm32f427_gpio')):
        family='F427' if f4 else 'F103'
        directory=entry('stm32',identity,identity,f'STM32{family} GPIO and interrupts',f'STM32{family}: GPIO e interrupções',
            'Real ST HAL firmware: PC13, PA0 input, EXTI and TIM2.','Firmware ST HAL real: PC13, entrada PA0, EXTI e TIM2.',duration=.0025,
            notes='SW1 controla PA0. PB5 espelha a entrada; PB6 muda por EXTI; PB7 muda por TIM2.\n\n'
                  'SW1 controls PA0. PB5 mirrors it; PB6 toggles on EXTI; PB7 toggles on TIM2.')
        name='f427-hal' if f4 else 'f103-hal';hal_firmware(directory,name)
        s=Schematic(ROOT,directory,identity);supply(s)
        mcu(s,f4,name+'.elf',{'PA0':'INPUT','PC13':'BLINK','PB5':'MIRROR','PB6':'EXTI','PB7':'TIMER'})
        s.symbol('Device:R','R10','10k',35,140,{'1':'INPUT','2':'GND'})
        s.symbol('Switch:SW_SPST','SW1','Input',35,110,{'1':'VCC','2':'INPUT'})
        for i,net in enumerate(('BLINK','MIRROR','EXTI','TIMER'),1):led(s,net,i,220,65+i*35)
        s.text(f'STM32{family} + ST HAL: GPIO / EXTI / TIM2');s.text('Play; clique em SW1 / click SW1. Firmware local: firmware/',y=27);s.save()
    directory=entry('stm32','stm32f427_dac','stm32f427_dac','STM32F427 DAC output','STM32F427: saída DAC',
        'HAL DAC drives a resistive load and an RC filter.','DAC HAL aciona carga resistiva e filtro RC.',duration=.0025)
    hal_firmware(directory,'f427-dac');s=Schematic(ROOT,directory,'stm32f427_dac');supply(s)
    mcu(s,True,'f427-dac.elf',{'PA4':'DAC'})
    s.symbol('Device:R','R1','10k',210,95,{'1':'DAC','2':'GND'})
    s.symbol('Device:R','R2','1k',255,95,{'1':'DAC','2':'FILTER'})
    s.symbol('Device:C','C1','100n',295,95,{'1':'FILTER','2':'GND'})
    s.probe('DAC','DAC',235,140);s.probe('RC','FILTER',290,140)
    s.text('STM32F427: DAC PA4 ~0.825 / 2.475 V; ST HAL + RC');s.save()
    for pty in (False,True):
        identity='terminal_pty' if pty else 'terminal_tcp'
        directory=entry('host',identity,identity,'STM32 UART terminal'+(' (Linux PTY)' if pty else ' (TCP)'),
            'Terminal UART STM32'+(' (PTY Linux)' if pty else ' (TCP)'),
            'Bidirectional UART echo from real STM32 firmware.','Eco UART bidirecional executado pelo firmware STM32 real.',host=True,
            notes=('Linux: Play → autorizar → Host Interfaces mostra /dev/pts/N. Abra em um terminal serial 115200/8N1. '
                   'No Windows selecione serial/virtual-com e um par COM previamente instalado.\n\n'
                   'Linux: open the PTY shown in Host Interfaces with a 115200/8N1 serial terminal. '
                   'Windows requires an installed virtual COM pair selected in Simulation model.' if pty else
                   'Após Play, execute `python3 terminal.py`. Destino: 127.0.0.1:7778; o programa é um terminal externo, não inicia automaticamente.\n\n'
                   'After Play run `python3 terminal.py`. Destination: 127.0.0.1:7778. The external terminal never runs automatically.'))
        firmware=directory/'firmware';uart_echo(firmware);shutil.copy2(Path(__file__).with_name('firmware.py'),firmware/'firmware.py')
        s=Schematic(ROOT,directory,identity);supply(s);mcu(s,False,'uart_echo.hex',{'PA9':'MCU_TX','PA10':'MCU_RX'})
        host_symbol(s,'host_uart' if pty else 'module_uart_host','HST1' if pty else 'U2',
            {'1':'VCC','2':'GND','3':'MCU_RX','4':'MCU_TX'}, {'transport':'pty' if pty else 'tcp-server','address':'127.0.0.1','port':'7778'},x=240)
        s.text('STM32 USART1 115200/8N1: terminal externo / external terminal');s.text('Play pede permissao / Play asks permission. Stop fecha / closes.',y=27);s.save()
        if not pty:
            (directory/'terminal.py').write_text('"""Optional external TCP terminal. Run manually after Play; standard Python only."""\n'
                'import socket, threading\nwith socket.create_connection(("127.0.0.1",7778),timeout=60) as port:\n'
                '    port.settimeout(None)\n    def receive():\n        try:\n            while data:=port.recv(4096):\n                print(data.decode("utf-8",errors="replace"),end="",flush=True)\n'
                '        except OSError:pass\n    threading.Thread(target=receive,daemon=True).start()\n'
                '    print("TCP UART terminal; Ctrl-D/Ctrl-Z exits")\n    try:\n        while True:port.sendall((input()+"\\r\\n").encode())\n    except (EOFError,KeyboardInterrupt,OSError):pass\n')
    directory=entry('host','stm32_http','stm32_http','STM32 HTTP over UART bridge','STM32: HTTP pela ponte UART',
        'A real browser receives an HTTP response generated by STM32 firmware. Host OS owns TCP/IP.',
        'Um navegador real recebe a resposta HTTP produzida pelo firmware STM32. TCP/IP pertence ao sistema operacional.',host=True,
        notes='Play → autorizar → abra http://127.0.0.1:7777/ ou `curl --max-time 60 http://127.0.0.1:7777/`. '
              'Isso testa HTTP sobre UART/socket, não Ethernet ou USB.\n\n'
              'After Play and authorization, open http://127.0.0.1:7777/. This is UART/socket transport, not Ethernet or USB.')
    (directory/'firmware').mkdir(exist_ok=True)
    for file in ('stm32f103-http.hex','stm32f103-http.bin','build.py'):shutil.copy2(ROOT/'qa/data/simulation/host_bridge'/file,directory/'firmware'/file)
    s=Schematic(ROOT,directory,'stm32_http');supply(s);mcu(s,False,'stm32f103-http.hex',{'PA9':'MCU_TX','PA10':'MCU_RX'})
    host_symbol(s,'host_network_uart','HST1',{'1':'VCC','2':'GND','3':'MCU_RX','4':'MCU_TX'},{'transport':'tcp-server','port':'7777'},x=240)
    s.text('Firmware HTTP: http://127.0.0.1:7777/');s.text('Host TCP/IP + STM32 USART1. Nao e Ethernet / not Ethernet.',y=27);s.save()
    directory=entry('host','wifi_at_http','wifi_at_http','Virtual Wi-Fi AT: STM32 HTTP server','Wi-Fi AT virtual: servidor HTTP STM32',
        'STM32 firmware commands a virtual AT module and serves a browser through the host TCP/IP stack.',
        'Firmware STM32 comanda o módulo AT virtual e atende um navegador pela pilha TCP/IP do computador.',host=True,
        notes='Play → autorizar 127.0.0.1:7777 → aguarde o monitor indicar SSID CircuitAlive associado e listening. '
              'Abra http://127.0.0.1:7777/. Firmware envia CWJAP, CIPSERVER, CIPSEND e CIPCLOSE. '
              'SSID é virtual; não altera o Wi-Fi físico e não executa firmware ESP.\n\n'
              'After Play authorize localhost:7777 and wait for virtual association/listening, then open the browser URL. '
              'This is an AT protocol abstraction; it does not execute ESP firmware or change physical Wi-Fi.')
    firmware=directory/'firmware';wifi_http(firmware);shutil.copy2(Path(__file__).with_name('firmware.py'),firmware/'firmware.py')
    s=Schematic(ROOT,directory,'wifi_at_http');supply(s);mcu(s,False,'wifi_http.hex',{'PA9':'MCU_TX','PA10':'MCU_RX'})
    host_symbol(s,'module_wifi_at_host','U2',{'1':'VCC','2':'GND','3':'MCU_RX','4':'MCU_TX','5':'VCC','6':'VCC'},
                {'transport':'tcp-server','port':'7777','ssid':'CircuitAlive','password':''},x=240)
    s.text('Wi-Fi AT virtual + STM32: http://127.0.0.1:7777/');s.text('Abstracao AT / AT abstraction. Firmware ESP e RF nao emulados.',y=27);s.save()
    usb_examples()
    ethernet_examples()
    directory=entry('host','usb_diagnostico','usb_diagnostico','USB diagnostic: firmware without a USB stack',
        'Diagnóstico USB: firmware sem pilha USB',
        'GPIO-only firmware does not provide USB descriptors. The bridge waits without exporting a device.',
        'Firmware somente GPIO não fornece descritores USB. A ponte aguarda sem exportar um dispositivo.',host=True,diagnostic=True,
        notes='**Diagnóstico de firmware sem USB.** Host Interfaces mostra aguardando descritores do firmware. '
              'VBUS=5 V; STM32 separado em 3,3 V. D+/D− ligam PA12/PA11. Firmware HAL pisca PC13, não implementa USB. '
              'Nenhum CDC/HID aparecerá no sistema.\n\n'
              '**Diagnostic only.** Host Interfaces waits for firmware descriptors. No CDC/HID device will enumerate.')
    hal_firmware(directory,'f103-hal');s=Schematic(ROOT,directory,'usb_diagnostico');supply(s)
    mcu(s,False,'f103-hal.elf',{'PA11':'USB_DM','PA12':'USB_DP','PC13':'BLINK'})
    host_symbol(s,'host_usb','HST1',{'1':'VBUS_5V','2':'GND','3':'USB_DP','4':'USB_DM'},{},x=240)
    led(s,'BLINK',1,225,150)
    s.text('USB: DIAGNOSTICO / DIAGNOSTIC — firmware sem USB / no USB firmware');s.text('Nao enumera CDC/HID; firmware HAL apenas pisca PC13.',y=27);s.save()
    directory=entry('systems','stm32_duplo','stm32_duplo','Two STM32s: UART, SPI, ADC/DMA and PWM',
        'Dois STM32: UART, SPI, ADC/DMA e PWM',
        'F103 master and F427 slave exchange UART/SPI data; ADC DMA and hard-float result LEDs show completion.',
        'F103 mestre e F427 escravo trocam UART/SPI; LEDs indicam ADC DMA e cálculo com FPU.',duration=.009,
        notes='PB8=UART, PB9=SPI, PB10=ADC/DMA; PB11 no F427=FPU. PA8=PWM 1 kHz/25%. '
              'V2=1,65 V; V3=0,825 V. A simulação interpretada pode executar abaixo do tempo real.\n\n'
              'PB8=UART, PB9=SPI, PB10=ADC/DMA; F427 PB11=FPU. PA8=1 kHz/25% PWM. Interpreted execution may be slower than real time.')
    hal_firmware(directory,'f103-io');hal_firmware(directory,'f427-io')
    s=Schematic(ROOT,directory,'stm32_duplo');supply(s,x=25,y=100);supply(s,'1.65','ADC0','V2',25,155);supply(s,'.825','ADC1','V3',25,205)
    for index,f4 in enumerate((False,True)):
        nets={'PA0':'ADC0','PA1':'ADC1','PA9':'UART_B' if f4 else 'UART_A','PA10':'UART_A' if f4 else 'UART_B',
              'PA8':'PWM_'+str(index)}
        nets.update({pin:'SPI_'+pin for pin in ('PA4','PA5','PA6','PA7')})
        nets.update({pin:pin+'_'+str(index) for pin in ('PB8','PB9','PB10','PB11')})
        mcu(s,f4,('f427' if f4 else 'f103')+'-io.elf',nets,x=105+index*180,y=140,ref='U'+str(index+1))
        for j,pin in enumerate(('PB8','PB9','PB10','PB11') if f4 else ('PB8','PB9','PB10')):
            led(s,pin+'_'+str(index),index*4+j+1,150+index*170,60+j*45)
        s.probe('PWM '+('F427' if f4 else 'F103'),'PWM_'+str(index),80+index*180,245)
    s.text('STM32F103 + STM32F427 / ST HAL: UART, SPI, ADC/DMA, PWM, FPU');s.text('PB8 UART | PB9 SPI | PB10 ADC/DMA | PB11 F427 FPU. Sem acesso externo / no host access.',y=27);s.save()
    manifest=dict(schema_version=1,categories=[dict(id=id,name=dict(en=en,pt_BR=pt)) for id,_,en,pt in CATEGORIES],examples=EXAMPLES)
    (DEST/'catalog.json').write_text(json.dumps(manifest,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    (DEST/'README.md').write_text('# Exemplos CircuitAliveEDA / CircuitAliveEDA examples\n\n'
        'Abra pelo menu **Arquivo → Exemplos New Feature** no gerenciador ou editor, ou abra o `.kicad_pro` de cada pasta normalmente. '
        'O menu abre o original diretamente e nunca inicia Play, scripts ou conexões automaticamente. '
        'Cada projeto inclui instruções, símbolos embutidos e seus dados/firmwares relativos. Os exemplos ESP IDE upload começam vazios e usam a IDE habitual.\n\n'
        'Use Save as / Salvar como para manter uma versão separada. Exemplos que usam Host Bridge pedem autorização somente em Play. '
        'Os exemplos de rede usam 127.0.0.1 e devem ser executados um de cada vez na porta 7777. '
        'O terminal TCP usa 7778; Ethernet lwIP usa 8080, ESP32 HTTP usa 8081 e USB/IP usa 3240. '
        'A categoria ESP executa firmware Xtensa nos ESP8266/ESP32; o exemplo Wi-Fi AT da categoria Host é uma abstração de protocolo. '
        'USB CDC tem exemplos funcionais por USB/IP; o diagnóstico separado usa firmware sem USB.\n\n'
        'Open **File → Examples New Feature**, or open any project directly. The menu never starts simulation, scripts or host connections. '
        'Read each project README for controls, expected results and limitations. The original opens directly.\n\n'
        '## Coleção / Collection\n\n'+''.join(f'- [{e["title"]["pt_BR"]}]({e["readme"]}) / {e["title"]["en"]}\n' for e in EXAMPLES)+
        '\nRegeneração para desenvolvedores / Developer regeneration: `python3 tools/circuitalive/examples/generate.py`. '
        'Símbolos KiCad: CC BY-SA 4.0 com exceção para projetos. Código e exemplos originais: GPL-3.0-or-later. '
        'Firmwares HAL preservam avisos ST (BSD) e CMSIS (Apache-2.0) dentro de firmware/.\n',encoding='utf-8')
    print(f'{len(EXAMPLES)} projects generated in {DEST}')


if __name__ == '__main__':make_collection()
