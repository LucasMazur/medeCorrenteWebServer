#include <ESP8266WiFi.h>
#include <LittleFS.h>
#include <time.h>
#include "secrets.h"  // Credenciais locais; arquivo ignorado pelo Git

// ============================================================================
//      PROTÓTIPOS DAS FUNÇÕES  (necessário para evitar erro de "undeclared")
// ============================================================================
void salvarPersistentes();
void carregarPersistentes();
void registraHistorico();
void enviarHistorico(WiFiClient &client);

// ============================================================================
//      CONFIG WIFI
// ============================================================================
// ssid e password são definidos em include/secrets.h
WiFiServer server(80);

// Valores persistentes ao vivo
int cont1A = 0, cont2A = 0, cont1B = 0, cont2B = 0, cont3B = 0;
float corr1A = 0, corr2A = 0, corr1B = 0, corr2B = 0, corr3B = 0;

// Controle de timeout
unsigned long ultimaAtualizacao = 0;
const unsigned long timeout = 20UL * 60UL * 1000UL;

// Tempo do teste
unsigned long tempoInicioTeste = 0;
bool testeIniciado = false;

// NTP
const char* ntpServer = "pool.ntp.org";
const long gmtOffset_sec = -3 * 3600;
const int daylightOffset_sec = 0;


// ============================================================================
//      SETUP
// ============================================================================
void setup() {
  Serial.begin(115200);

  WiFi.begin(ssid, password);
  Serial.print("Conectando");
  while (WiFi.status() != WL_CONNECTED) { delay(400); Serial.print("."); }
  Serial.println("\nWiFi OK → IP: " + WiFi.localIP().toString());

  server.begin();
  LittleFS.begin();

  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);

  carregarPersistentes();
}


// ============================================================================
//      SALVA E CARREGA VALORES
// ============================================================================
void salvarPersistentes() {
  File f = LittleFS.open("/live.dat", "w");
  if (!f) return;
  f.printf("%d,%d,%d,%d,%d,%.3f,%.3f,%.3f,%.3f,%.3f",
           cont1A, cont2A, cont1B, cont2B, cont3B,
           corr1A, corr2A, corr1B, corr2B, corr3B);
  f.close();
}

void carregarPersistentes() {
  File f = LittleFS.open("/live.dat", "r");
  if (!f) return;
  String s = f.readString();
  f.close();

  int idx[10], c = 0;
  for (int i = 0; i < s.length(); i++)
    if (s[i] == ',') idx[c++] = i;

  if (c < 9) return;

  cont1A = s.substring(0, idx[0]).toInt();
  cont2A = s.substring(idx[0] + 1, idx[1]).toInt();
  cont1B = s.substring(idx[1] + 1, idx[2]).toInt();
  cont2B = s.substring(idx[2] + 1, idx[3]).toInt();
  cont3B = s.substring(idx[3] + 1, idx[4]).toInt();

  corr1A = s.substring(idx[4] + 1, idx[5]).toFloat();
  corr2A = s.substring(idx[5] + 1, idx[6]).toFloat();
  corr1B = s.substring(idx[6] + 1, idx[7]).toFloat();
  corr2B = s.substring(idx[7] + 1, idx[8]).toFloat();
  corr3B = s.substring(idx[8] + 1).toFloat();
}


// ============================================================================
//      REGISTRA HISTÓRICO APÓS TIMEOUT
// ============================================================================
void registraHistorico() {

  time_t now = time(nullptr);
  struct tm *t = localtime(&now);
  char dataHora[25];
  strftime(dataHora, sizeof(dataHora), "%d/%m/%Y %H:%M", t);

  File file = LittleFS.open("/dados.csv", "a");
  if (file) {
    file.printf("%d,%d,%d,%d,%d,%.2f,%.2f,%.2f,%.2f,%.2f,%s\n",
                cont1A, cont2A, cont1B, cont2B, cont3B,
                corr1A, corr2A, corr1B, corr2B, corr3B,
                dataHora);
    file.close();
  }

  cont1A = cont2A = cont1B = cont2B = cont3B = 0;
  corr1A = corr2A = corr1B = corr2B = corr3B = 0;

  salvarPersistentes();
  testeIniciado = false;
}


// ============================================================================
//      HISTÓRICO SEM RAM
// ============================================================================
void enviarHistorico(WiFiClient &client) {

  File file = LittleFS.open("/dados.csv", "r");
  if (!file) {
    client.println("<h3>Nenhum histórico encontrado.</h3>");
    return;
  }

  const int max = 5;
  int count = 0;
  unsigned long pos[max];

  while (file.available()) {
    pos[count % max] = file.position();
    String linha = file.readStringUntil('\n');
    count++;
  }

  int total = (count < max) ? count : max;
  int inicio = (count >= max) ? (count % max) : 0;

  client.println("<h3>Histórico dos Últimos 5 Testes</h3>");
  client.println("<table><tr>"
                 "<th>Data</th><th>C1A</th><th>C2A</th><th>C1B</th><th>C2B</th><th>C3B</th>"
                 "<th>I1A</th><th>I2A</th><th>I1B</th><th>I2B</th><th>I3B</th></tr>");

  for (int i = 0; i < total; i++) {
    file.seek(pos[(inicio + i) % max]);
    String linha = file.readStringUntil('\n');

    int p[11], k = 0;
    for (int j = 0; j < linha.length(); j++)
      if (linha[j] == ',') p[k++] = j;

    String c1a = linha.substring(0, p[0]);
    String c2a = linha.substring(p[0] + 1, p[1]);
    String c1b = linha.substring(p[1] + 1, p[2]);
    String c2b = linha.substring(p[2] + 1, p[3]);
    String c3b = linha.substring(p[3] + 1, p[4]);
    String i1a = linha.substring(p[4] + 1, p[5]);
    String i2a = linha.substring(p[5] + 1, p[6]);
    String i1b = linha.substring(p[6] + 1, p[7]);
    String i2b = linha.substring(p[7] + 1, p[8]);
    String i3b = linha.substring(p[8] + 1, p[9]);
    String data = linha.substring(p[9] + 1);

    client.printf("<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td>"
                  "<td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td></tr>",
                  data.c_str(), c1a.c_str(), c2a.c_str(), c1b.c_str(), c2b.c_str(), c3b.c_str(),
                  i1a.c_str(), i2a.c_str(), i1b.c_str(), i2b.c_str(), i3b.c_str());
  }

  client.println("</table>");
  file.close();
}


// ============================================================================
//      LOOP PRINCIPAL
// ============================================================================
void loop() {

  // Recebe do Arduino
  if (Serial.available()) {

    String dados = Serial.readStringUntil('\n');
    dados.trim();

    if (dados == "RESET") {
      registraHistorico();
      ultimaAtualizacao = millis();
      return;
    }

    int idx[10], c = 0;
    for (int i = 0; i < dados.length(); i++)
      if (dados[i] == ',') idx[c++] = i;

    if (c == 9) {
      cont1A += dados.substring(0, idx[0]).toInt();
      cont2A += dados.substring(idx[0] + 1, idx[1]).toInt();
      cont1B += dados.substring(idx[1] + 1, idx[2]).toInt();
      cont2B += dados.substring(idx[2] + 1, idx[3]).toInt();
      cont3B += dados.substring(idx[3] + 1, idx[4]).toInt();

      corr1A = dados.substring(idx[4] + 1, idx[5]).toFloat();
      corr2A = dados.substring(idx[5] + 1, idx[6]).toFloat();
      corr1B = dados.substring(idx[6] + 1, idx[7]).toFloat();
      corr2B = dados.substring(idx[7] + 1, idx[8]).toFloat();
      corr3B = dados.substring(idx[8] + 1).toFloat();

      ultimaAtualizacao = millis();
      if (!testeIniciado) {
        tempoInicioTeste = millis();
        testeIniciado = true;
      }

      salvarPersistentes();
    }
  }

  // Timeout 20 min
  if (testeIniciado && (millis() - ultimaAtualizacao > timeout)) {
    registraHistorico();
  }

  // Servindo página web
  WiFiClient client = server.accept();
  if (!client) return;

  String req = client.readStringUntil('\r');
  client.flush();

  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/html\n");
  client.println("<html><head><meta charset='UTF-8'><title>Monitor</title>");

  client.println("<style>"
                 "body{font-family:Arial;background:#f0f2f5;text-align:center;}"
                 ".container{display:flex;justify-content:center;flex-wrap:wrap;gap:20px;margin-top:20px;}"
                 ".card{background:white;border-radius:15px;box-shadow:0 4px 12px rgba(0,0,0,0.1);padding:20px;width:200px;}"
                 ".valor{font-size:40px;font-weight:bold;}"
                 ".corrente{font-size:18px;color:#555;}"
                 "table{border-collapse:collapse;margin:20px auto;width:95%;background:white;border-radius:10px;}"
                 "th,td{border:1px solid #ddd;padding:8px;text-align:center;}th{background:#007bff;color:white;}"
                 "</style></head><body>");

  client.println("<h2>Monitoramento</h2>");

  client.println("<div class='container'>");
  client.printf("<div class='card'><h3>1A</h3><div class='valor'>%d</div><div class='corrente'>%.2f A</div></div>", cont1A, corr1A);
  client.printf("<div class='card'><h3>2A</h3><div class='valor'>%d</div><div class='corrente'>%.2f A</div></div>", cont2A, corr2A);
  client.printf("<div class='card'><h3>1B</h3><div class='valor'>%d</div><div class='corrente'>%.2f A</div></div>", cont1B, corr1B);
  client.printf("<div class='card'><h3>2B</h3><div class='valor'>%d</div><div class='corrente'>%.2f A</div></div>", cont2B, corr2B);
  client.printf("<div class='card'><h3>3B</h3><div class='valor'>%d</div><div class='corrente'>%.2f A</div></div>", cont3B, corr3B);
  client.println("</div>");

  enviarHistorico(client);

  client.println("</body></html>");
  client.stop();
}
