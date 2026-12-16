# Servidor local de ensaios

## Instalação no Windows (PowerShell)
1. Abra o terminal na pasta do repositório.
2. Execute:
   py -m venv .venv
   .\.venv\Scripts\Activate.ps1
   py -m pip install -r server\requirements.txt
   py server\app.py
3. Abra http://127.0.0.1:5000.

## Conectar o ESP8266
Descubra o IPv4 do computador com ipconfig. Edite o arquivo local include/secrets.h (não versionado) e acrescente:
#define DASHBOARD_SERVER_URL "http://IP_DO_PC:5000/api/telemetry"
Grave o firmware pela USB. ESP8266 e computador devem estar na mesma rede. Libere TCP 5000 no Firewall do Windows para rede privada.

## Operação
Antes de cada ensaio, pressione RESET no Arduino para zerar os contadores. Em seguida, preencha nome do ensaio, tipo de interruptor e linha e clique Iniciar antes de começar a ciclagem. O painel atualiza a cada 500 ms. Finalize no painel ou use RESET do Arduino ao concluir.

O banco SQLite fica em data/ensaios.sqlite3. O banco é local e está excluído do Git.

## Critério inicial de alerta
O sistema usa os 30 intervalos mais recentes. Após 3 intervalos válidos, o limite é o maior entre 1,5 vezes a média e média + 3 desvios padrão. Se o próximo acionamento não ocorrer antes desse limite, o canal gera alerta. Esse critério é configurável e deve ser validado com o ritmo real do ensaio; não é um limite normativo.

Os intervalos são calculados com o horário de recepção no servidor. Atrasos de rede podem introduzir pequena variação.

## Pausa e retomada do ensaio

- A opção **PARAR ENSAIO** no OLED gera o pulso físico na saída D0 e envia ao servidor uma solicitação de pausa.
- O dashboard identifica o ensaio como **PAUSADO** e deixa de contabilizar novos dados de telemetria enquanto estiver pausado.
- Depois de rearmar a máquina manualmente pelo comando original, clique em **Registrar retomada**. Esse botão apenas registra o evento no software; não aciona a máquina.
- **Finalizar ensaio** encerra o registro, independentemente de estar em execução ou pausado.
- Os eventos de início, pausa, retomada e finalização ficam armazenados na tabela `execution_events`.
- A atualização do banco adiciona as colunas de pausa sem apagar os ensaios anteriores.
