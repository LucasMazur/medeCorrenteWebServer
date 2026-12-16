#pragma once

// O Wi-Fi e configurado pelo menu do display e armazenado na EEPROM.
// Para habilitar OTA, defina uma senha forte e descomente a linha abaixo.
// Use a mesma senha no terminal pela variavel PIO_OTA_PASSWORD.
// Nunca envie seu secrets.h real ao GitHub.
#define OTA_PASSWORD "ALTERE_PARA_UMA_SENHA_FORTE"

// Endereco do servidor local no computador. Substitua pelo IPv4 do PC.
// Exemplo: #define DASHBOARD_SERVER_URL "http://192.168.1.20:5000/api/telemetry"
