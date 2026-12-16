# Ligacoes - NodeMCU ESP8266 + OLED I2C 128x64 + 2x TTP223

## Display OLED I2C

O firmware foi configurado inicialmente para controlador SSD1306, endereco I2C 0x3C, usando U8g2. Como o controlador do modulo nao esta identificado, se a tela permanecer em branco sera testada a variante SH1106.

| Display OLED | NodeMCU |
|---|---|
| GND | GND |
| VCC | 3V3 |
| SCL | D1 (GPIO5) |
| SDA | D2 (GPIO4) |

Use 3,3 V inicialmente. Nao conecte o modulo a 5 V sem confirmar que a placa possui regulador e conversao de nivel adequados.

### Alternativa SH1106

Se o display nao funcionar com SSD1306, adicione a definicao abaixo no inicio de `src/main.cpp`, antes da selecao do driver:

```cpp
#define OLED_DRIVER_SH1106
```

O firmware usa o construtor `U8G2_SH1106_128X64_NONAME_F_HW_I2C` quando essa macro esta definida. O endereco I2C tambem pode ser 0x3D em alguns modulos; nesse caso, altere `oled.setI2CAddress(0x3C * 2)` para `oled.setI2CAddress(0x3D * 2)`.

## Sensores touch TTP223

| Sensor | NodeMCU |
|---|---|
| OUT do BAIXO | D5 (GPIO14) |
| OUT do CONFIRMAR | D6 (GPIO12) |
| VCC dos dois | 3V3 |
| GND dos dois | GND |

Os sensores devem fornecer nivel logico HIGH quando tocados. Confirme a configuracao de saida dos modulos TTP223.

## Comunicacao com o Arduino

- Arduino TX -> entrada RX do NodeMCU (GPIO3 / RX).
- GND do Arduino e do NodeMCU em comum.
- Preserve o divisor de tensao ou conversor de nivel que ja protege o RX do ESP8266. O ESP8266 nao aceita sinal logico de 5 V diretamente.
- UART: 115200 baud, 8N1.
- O formato recebido permanece: `delta1A,delta2A,delta1B,delta2B,delta3B,corr1A,corr2A,corr1B,corr2B,corr3B\\n`.
- A mensagem `RESET` encerra e arquiva o teste atual, zerando os valores ao vivo.

## Observacoes

1. O barramento I2C usa D1 e D2; por isso o sensor BAIXO foi movido para D5. O sensor CONFIRMAR permanece em D6.
2. Nao conecte os sensores touch em pinos de boot (D3, D4 ou D8).
3. O firmware reserva a UART RX para o Arduino; nao use o monitor serial para diagnosticos durante a medicao.
4. A configuracao Wi-Fi e feita pelo menu do display e fica armazenada na EEPROM.
5. O display e os sensores devem compartilhar GND com o NodeMCU.


## Saída de comando de parada

- GPIO: **D0 / GPIO16**.
- Função: somente solicitar a parada do mecanismo.
- Acionamento padrão: nível HIGH por 1 segundo; depois retorna a LOW.
- A saída é inicializada no estado inativo durante o boot.
- D0 foi escolhido para não conflitar com I2C (D1/D2), sensores touch (D5/D6) ou UART RX (GPIO3).
- A tela OLED exige confirmação antes de enviar o pulso: MENU → PARAR ENSAIO → CONFIRMAR.
- O firmware não comanda a retomada. A retomada permanece manual pelo comando original da máquina.

**Atenção:** GPIO do ESP8266 é sinal lógico de 3,3 V e não deve alimentar diretamente bobina, válvula ou carga. Use interface/driver apropriado para o módulo de relé. O nível ativo pode ser alterado em compilação por `STOP_OUTPUT_ACTIVE_LEVEL` caso o módulo seja acionado em LOW. Confirme a lógica do módulo antes de conectar ao equipamento.
