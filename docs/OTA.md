# Atualizacao OTA - NodeMCU ESP8266

## 1. Preparar a senha

Copie `include/secrets.example.h` para `include/secrets.h`. Edite `OTA_PASSWORD` e substitua `ALTERE_PARA_UMA_SENHA_FORTE` por uma senha propria. O arquivo `secrets.h` e ignorado pelo Git e nao deve ser enviado ao repositorio.

## 2. Primeiro carregamento

Compile e grave inicialmente pela USB usando o ambiente `nodemcuv2`. Configure a rede Wi-Fi pelo menu do display. O NodeMCU precisa estar conectado a mesma rede do computador para receber a atualizacao OTA.

## 3. Preparar o terminal

No PowerShell, defina a mesma senha usada em `OTA_PASSWORD`:

```powershell
$env:PIO_OTA_PASSWORD = "SUA_SENHA_OTA"
```

## 4. Enviar firmware pela rede

```powershell
pio run -e nodemcuv2_ota -t upload
```

O ambiente OTA esta configurado inicialmente para `medidor-corrente.local`. Se o mDNS nao resolver na sua rede, edite `upload_port` no `platformio.ini` para o endereco IP atual do NodeMCU, por exemplo `192.168.1.50` (use o IP mostrado na tela de status Wi-Fi).

## 5. Comportamento durante a atualizacao

O firmware chama `ArduinoOTA.handle()` continuamente quando o Wi-Fi esta conectado. Durante a gravacao, o display mostra o estado/progresso da atualizacao. Nao desligue o equipamento durante o processo. Ao final, o ESP8266 reinicia com o novo firmware.

## Observacoes

- OTA exige que o firmware inicial ja tenha sido gravado pela USB.
- A senha de `OTA_PASSWORD` e a variavel `PIO_OTA_PASSWORD` precisam ser identicas.
- O OTA nao utiliza o servidor Web; o servidor permanece removido.
- O Wi-Fi configurado no menu e armazenado na EEPROM e permanece apos reinicializacao.
