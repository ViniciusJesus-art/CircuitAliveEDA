# ATmega328P: ADC e LED / ATmega328P ADC and LED

Firmware AVR real lê A0; ajuste RV1 para controlar D13.

Abra `uno_adc.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Play solicita autorização de conexão externa para o upload pela Arduino IDE. Desative o upload nas propriedades de A1 para simular apenas o firmware incluído.



## English

Preloaded real AVR firmware reads A0; adjust RV1 to control D13.

Open `uno_adc.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

Play requests Host Bridge authorization for Arduino IDE upload. Disable IDE upload in A1 properties to simulate only the bundled firmware.


O upload pela Arduino IDE está habilitado por padrão. Play solicita autorização do Host Bridge e configura a integração na primeira execução. Para simular apenas o firmware incluído, sem conexão externa, desative o upload pela IDE nas propriedades de A1. Uploads ficam salvos em `firmware/circuitalive/`.
