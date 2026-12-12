# Ligacoes - NodeMCU ESP8266 + GC9A01 + 2x TTP223

## Display GC9A01 (SPI)

| Display | NodeMCU |
|---|---|
| VCC | 3V3 |
| GND | GND |
| SCK / CLK | D5 (GPIO14) |
| SDA / MOSI | D7 (GPIO13) |
| CS | D2 (GPIO4) |
| DC / A0 | D0 (GPIO16) |
| RST | 3V3 |
| BL / BLK | 3V3 (se disponivel no modulo) |

O firmware usa SPI por hardware e reset por software do controlador GC9A01. Por isso, RST do modulo fica em 3V3 e nao ocupa um GPIO. Confirme a identificacao dos pinos no seu modulo antes de energizar.

## Sensores touch TTP223

| Sensor | NodeMCU |
|---|---|
| OUT do BAIXO | D1 (GPIO5) |
| OUT do CONFIRMAR | D6 (GPIO12) |
| VCC dos dois | 3V3 |
| GND dos dois | GND |

Os sensores devem fornecer nivel logico HIGH quando tocados. D6 tambem e o pino MISO padrao do barramento SPI, mas o GC9A01 e utilizado somente para escrita e nao usa MISO; portanto, D6 pode ser lido como entrada do segundo TTP223.

## Comunicacao com o Arduino

- Arduino TX -> entrada RX do NodeMCU (GPIO3 / RX).
- GND do Arduino e do NodeMCU em comum.
- Preserve o divisor de tensao ou conversor de nivel que ja protege o RX do ESP8266. O ESP8266 nao aceita sinal logico de 5 V diretamente.
- UART: 115200 baud, 8N1.
- O formato recebido permanece: `delta1A,delta2A,delta1B,delta2B,delta3B,corr1A,corr2A,corr1B,corr2B,corr3B\n`.
- A mensagem `RESET` encerra e arquiva o teste atual, zerando os valores ao vivo.

## Observacoes

1. Nao conecte os sensores touch em pinos de boot (D3, D4 ou D8).
2. Alimente display e TTP223 com 3,3 V, salvo se a documentacao especifica do seu modulo indicar outra coisa.
3. O firmware reserva a UART RX para o Arduino; nao use o monitor serial para diagnosticos durante a medicao.
4. A configuracao Wi-Fi e feita pelo menu do display e fica armazenada na EEPROM.
