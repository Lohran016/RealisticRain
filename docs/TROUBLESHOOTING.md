# Solução de problemas

Guia de diagnóstico do Realistic Rain (`RealisticRainPlugin.dll`), plugin nativo do Euro Truck Simulator 2 (uma DLL do SCS Telemetry SDK com hooks de Direct3D 11) que simula água de chuva no para-brisa e nas janelas do caminhão: as janelas das portas e, quando o caminhão os tem, o vidro de teto e as janelas inferiores das portas. Mensagens de log, chaves do `.cfg`, nomes de arquivos e textos do painel aparecem em inglês, exatamente como no código.

Este guia descreve o código do commit `7e7e645` (2026-10-28).

**Ambiente validado:** ETS2 1.61.1.9 em DirectX 11, Windows 11, NVIDIA GeForce RTX 5070, 1920x1080, qualidade Ultra, caminhão DAF XF Euro 6, com o snowymoon (proxy `dxgi.dll`) instalado. Outras versões do jogo, outros caminhões e outros mods ou overlays não foram validados.

## Diagnóstico rápido

| Sintoma | Seção |
|---|---|
| Não existe nenhum `RealisticRainPlugin.log` | 3 |
| O atalho não abre o painel, ou o caminhão não responde | 4 |
| O painel abre, mas não aparece água | 5 |
| Água fora do vidro, faltando numa janela, ou com aparência de plano | 6 |
| As palhetas do jogo não se mexem nos testes, ou a água não some onde a palheta passa | 6.9 |
| FPS baixo | 7 |
| O jogo fechou sozinho ou travou | 8 |
| Fechar o jogo demora muito | 9 |
| O céu fica preto atrás do para-brisa | 10.1 |
| Outro mod gráfico instalado e a imagem fica errada | 10.2 |
| A tecla End abre outro menu | 10.3 |
| Remover o plugin | 11 |
| Procurar uma mensagem do log | 12 |

## Níveis de status

- **IMPLEMENTADO**: o código existe.
- **COMPILADO**: o código faz parte da DLL gerada.
- **TESTADO**: coberto pelos testes unitários (`tools/build.ps1 -Test` ou `build/relwithdebinfo/rr_tests.exe`: 84 testes `RR_TEST` em `tests/*.cpp` no commit `7e7e645`, todos passando) ou pelo banco offline `tools/rain_lab` (com o jogo fechado).
- **VALIDADO NO JOGO**: observado e medido no ETS2 1.61.1.9, no ambiente acima.

| Recurso citado neste guia | Status |
|---|---|
| Carregamento no ETS2 1.61.1.9 junto com o proxy `dxgi.dll` do snowymoon | VALIDADO NO JOGO |
| Água composta antes da HUD | VALIDADO NO JOGO |
| Céu da vista principal intacto com o replay do vidro ligado (binds por `gfx::BindTargets`, constant buffers restaurados com a faixa; seção 10.1) | VALIDADO NO JOGO (sessão 11, 2026-10-28, DAF XF Euro 6 com snowymoon) |
| Água só no vidro real do caminhão (os draws de vidro do jogo são reproduzidos num buffer próprio) | VALIDADO NO JOGO (DAF XF Euro 6) |
| Medição do para-brisa e das janelas das portas a partir desse buffer | VALIDADO NO JOGO (DAF XF Euro 6) |
| Para-brisa e duas janelas das portas simulados juntos (custo medido na seção 7) | VALIDADO NO JOGO |
| Vidro de teto e janelas inferiores das portas (`[Glass] OtherWindows`); janela da porta e janela inferior separadas pela altura | Vidro de teto: VALIDADO NO JOGO em 11 cabines (sessões s106 e s107, 2026-11-04: água sobre 99,8 a 100 % do vidro do teto). Janelas inferiores: TESTADO (testes unitários de calibração), não validadas no jogo |
| Vista de depuração `Contact` (mostra as palhetas do jogo; seção 6.3) | VALIDADO NO JOGO (sessão 11, com o motor ligado) |
| Leitura do modo do limpador na memória do jogo | VALIDADO NO JOGO (sessões 10 e 11: o modo lido chegou ao valor pedido pelo script de teste) |
| Física da palheta do plugin: toda gota varrida é carregada à frente da palheta (seção 6.9) | COMPILADO, não validado no jogo |
| Limpador do plugin seguindo as palhetas do jogo (`src/simulation/wiper_tracking.*`) | TESTADO (testes unitários); em andamento: ainda não ligado à simulação |
| Água soprada do para-brisa para as janelas das portas, contornando a coluna A (forma simplificada; seção 6.2) | COMPILADO, não validado no jogo |
| Janela abaixada: a água desce com o vidro e a borracha da porta a remove | COMPILADO. No jogo, só a detecção da descida foi registrada (sessão 10); o comportamento da água não foi validado |
| Detecção de cobertura (pontes, túneis, marquises) pela profundidade da cena | COMPILADO, não validado no jogo |
| `DynamicQuality` / `GpuBudgetMs` | COMPILADO, não validado no jogo |
| Diagrama de vetores (`[Debug] ShowVectors`) | COMPILADO, não validado no jogo |
| Releitura da projeção da câmera a cada 4 quadros | COMPILADO, não validado no jogo |
| Leitura de clima e tipo de câmera na memória do jogo; controle do clima pelo console | COMPILADO. As assinaturas foram encontradas no jogo (sessão 9: `Game memory scan: console=true environment=true rainAtVehicle=true camera=true wiper=true`), mas o comportamento não tem validação registrada |

## 1. Arquivos do plugin

`<ETS2>` é a pasta de instalação do jogo (na Steam, normalmente `...\steamapps\common\Euro Truck Simulator 2`).

| Arquivo | Pasta | Para que serve |
|---|---|---|
| `RealisticRainPlugin.dll` | `<ETS2>\bin\win_x64\plugins\` | O plugin. `tools/install.ps1` copia junto o `RealisticRainPlugin.pdb` (símbolos de depuração) quando ele existe. |
| `RealisticRainPlugin.cfg` | a mesma da DLL | Configuração, criada com os valores padrão na primeira execução. `install.ps1` nunca a sobrescreve. |
| `RealisticRainPlugin.log` | a mesma da DLL | Log da sessão atual (seção 2). |
| `RealisticRainPlugin.log.old` | a mesma da DLL | Log anterior (seção 2.1). |
| `RealisticRainPlugin.frames.txt` | a mesma da DLL | Estrutura de passes de renderização de dois quadros, gerada sob demanda (seção 8.3). |
| `RealisticRainWipers.txt` | a mesma da DLL | Por caminhão: os braços do limpador medidos e o para-brisa do jogo, em coordenadas da cabine. Com eles, as palhetas do jogo são seguidas desde a primeira passada. |
| `RealisticRainGlass.txt` | a mesma da DLL | Desde 2026-11-04, por caminhão: o para-brisa e as janelas medidos pela calibração. Na próxima sessão a água já começa nesse vidro. Desde 2026-11-05 (versão 3 do arquivo) também o para-brisa medido pela profundidade, como o do Volvo FH 2021 (`... loaded: ... (measured from its opening in the depth)`), e as janelas medidas assim. As janelas gravadas pelas versões 1 e 2 são medidas de novo uma vez (`its windows were stored by an older version and are measured again`). A calibração confere: a primeira vista parada da maior parte do vidro do jogo confirma (`Stored glass ... checked`) ou, com diferença de mais de 2 cm ou 1°, mede tudo de novo (`... no longer matches ...: measured again`). Apagar o arquivo também faz medir de novo. |
| `RealisticRainRearWiper.txt` | a mesma da DLL | Desde 2026-11-10, por veículo com limpador traseiro (no ATS, o Ford Bronco): o painel traseiro do jogo, as posições da palheta e a ponta em que ela descansa. Com ele o limpador traseiro funciona desde a primeira olhada para trás. Pode ser apagado: é refeito na primeira vez que o vidro traseiro for visto com o veículo parado e os limpadores ligados. |
| `RealisticRainPlugin.commands`, `RealisticRainPlugin.status.json` e a pasta `RealisticRainCaptures\` | a mesma da DLL | Só com `[Debug] TestHarness=true` (automação de testes). |

**Pasta de reserva.** Se a pasta da DLL não aceitar escrita (o plugin testa criando o arquivo temporário `RealisticRainPlugin.write_test`), o `.cfg`, o log e os demais arquivos de dados vão para `Documentos\Euro Truck Simulator 2\`, a pasta Documentos do usuário (`FOLDERID_Documents`, que pode estar redirecionada, por exemplo para o OneDrive). Ver `Plugin::Init` em `src/core/plugin.cpp`. O caminho do `.cfg` em uso aparece em cinza na aba **General** do painel; o log fica na mesma pasta.

**O `.cfg` é reescrito ao salvar.** O painel salva sozinho ao fim de cada ajuste (controle deslizante solto, caixa ou lista alterada). O arquivo é então reescrito inteiro a partir da lista de opções do código: comentários seus e chaves desconhecidas desaparecem (`SerializeConfig` em `src/config/config.cpp`).

### 1.1 Avisos sobre o `.cfg`

Valores inválidos nunca impedem o plugin de iniciar: chaves ausentes ficam com o padrão, valores inválidos são trocados pelo padrão e números fora da faixa são limitados. Cada caso gera uma linha `WARN` começando com `Config:`:

| Mensagem | Significado |
|---|---|
| `Config: unknown setting [<Seção>] <Chave> (line <n>) ignored` | Chave que o plugin não conhece (geralmente erro de digitação). |
| `Config: [<Seção>] <Chave>=<valor>: expected true/false` | Esperava `true` ou `false`. |
| `Config: [<Seção>] <Chave>=<valor>: expected a number` | Esperava um número. |
| `Config: [<Seção>] <Chave>=<valor>: <v> is outside <a>..<b>, clamped to <c>` | Número fora da faixa; foi limitado. |
| `Config: [<Seção>] <Chave>=<valor>: unknown option` | Opção inexistente (por exemplo, em `Quality`, `InjectionPoint` ou `View`). |
| `Config: [<Seção>] <Chave>=<valor>: invalid value` | Valor recusado (por exemplo, `LogLevel` ou `RandomSeed`). |
| `Config: [General] MenuHotkey=<valor>: invalid key combination (examples: ALT+R, CTRL+SHIFT+R, F10)` | Atalho inválido; vale o padrão `ALT+R`. O atalho que estava em uso antes da leitura não é mantido, porque cada leitura do arquivo parte dos valores padrão (`Plugin::ReloadConfig` em `src/core/plugin.cpp`). |
| `Config: line <n>: expected Key=Value`, `line <n>: unterminated section header`, `line <n>: duplicate key '<k>' (last one wins)` | Erro de sintaxe do arquivo. |

Com `[Advanced] HotReload=true` (padrão), o arquivo é verificado cerca de uma vez por segundo enquanto o jogo desenha: `Configuration file changed on disk; reloading` e depois `Configuration reloaded`. Se o arquivo for apagado, a verificação automática não faz nada (`Plugin::PollConfigFile`). O botão **Reload Config** da aba General recria o arquivo com os valores em uso e registra `Configuration file missing; recreating it with current values`; qualquer gravação pelo painel também o recria. Falhas de gravação: `Could not create <caminho>: <erro>` (primeira execução) e `Saving configuration failed: <erro>`, que também aparece em vermelho na aba Debug (`Last error:`).

## 2. O log

O log fica em `<ETS2>\bin\win_x64\plugins\RealisticRainPlugin.log`, ou na pasta de reserva da seção 1.

### 2.1 Rotação

- Cada inicialização do plugin começa um log novo e renomeia o anterior para `RealisticRainPlugin.log.old`. Só uma geração é guardada: o `.old` mais antigo é apagado.
- Se o log passar de 4 MB durante a sessão, ele também vira `.old` e um novo começa.
- Por isso, **copie o `RealisticRainPlugin.log` antes de abrir o jogo de novo.** Depois de reabrir, o log da sessão com problema está no `.old`, e só até a inicialização seguinte (`src/utils/log.cpp`).

### 2.2 Formato

```
AAAA-MM-DD HH:MM:SS.mmm [NÍVEL] [id da thread] mensagem
```

Cada linha é gravada e descarregada no disco na hora. As últimas linhas antes de um fechamento inesperado ficam no arquivo.

### 2.3 Níveis

| `LogLevel` | O que é gravado |
|---|---|
| `ERROR` | Só erros. |
| `WARN` | Erros e avisos. |
| `INFO` (padrão) | Também o diagnóstico normal: inicialização, hooks, calibração dos vidros, projeção da câmera, watchdog. |
| `DEBUG` | Também `Panel opened/closed`, `Telemetry paused/started`, `Configuration saved` e `Scene depth lost`. |
| `TRACE` | Aceito, mas hoje nenhuma mensagem usa esse nível: equivale a `DEBUG`. |

Para trocar, use `[General] LogLevel=` no `.cfg` ou **General > Log level** no painel. A mudança vale na hora. As primeiras linhas de cada sessão, escritas antes de o `.cfg` ser lido, saem sempre em `INFO`. Para investigar ou reportar um problema, use `INFO` ou `DEBUG`: com `WARN` ou `ERROR`, as mensagens de calibração, de projeção e do watchdog não são gravadas.

### 2.4 Cópia no log do jogo

Mensagens `WARN` e `ERROR` também vão para o `game.log.txt` do jogo (em `Documentos\Euro Truck Simulator 2\`), com o prefixo `[RealisticRain] `, pela função de log que o SDK entrega ao plugin (`SdkLogSink` em `src/core/plugin.cpp`).

### 2.5 Sequência normal de uma sessão

Uma sessão saudável produz, aproximadamente nesta ordem, as linhas abaixo. Os valores entre `<>` variam.

```
# ao iniciar (dentro de scs_telemetry_init, depois do aviso do SDK)
RealisticRain plugin 0.2.1 (built <data> <hora>) starting
Game executable: <ETS2>\bin\win_x64\eurotrucks2.exe (file version <versão>)
Loaded module: <caminho>          (uma por módulo relevante: dxgi.dll, d3d11.dll, dinput8.dll, overlays conhecidos)
A dxgi.dll proxy is present in the game folder (snowymoon or similar); hooks target the system DXGI code
Loaded configuration <caminho>\RealisticRainPlugin.cfg      (na primeira vez: Created default configuration ...)
SCS telemetry API <x.y>, game '<nome>' (id 'eut2'), telemetry game version <x.y>
DXGI swapchain vtable belongs to <módulo>
Hooked IDXGISwapChain::Present at <endereço> (<módulo>)      (também ResizeBuffers e, se houver, Present1 e ResizeBuffers1)
Hooked IDirectInputDevice8W::GetDeviceState at ...          (também GetDeviceData, user32!SetCursorPos, user32!ClipCursor)
Initialisation complete (menu hotkey ALT+R)
Game memory scan: console=<true|false> environment=<...> rainAtVehicle=<...> camera=<...> wiper=<...> (<n> ms)

# no primeiro quadro apresentado pela janela do jogo
Game swapchain: <L>x<A> <formato> buffers=<n> swap effect=<n> flags=<...> window=<...>
GPU: <placa> (<n> MB VRAM), feature level <...>
ImGui <versão> overlay initialised (dpi scale <x>)
Subclassed game window <...>
ID3D11DeviceContext vtable belongs to <módulo>              (seguida das linhas Hooked Ctx::...)
Rain simulation resources (windshield): quality Ultra capacity 65536 drops, ...   (uma por vidro: também left window, right window, roof window, lower left window e lower right window)
Rain random seed <n>
Back buffer <L>x<A> <formato>                                (de novo só quando o back buffer muda)
Rain simulation (re)initialised (windshield)                (repete a cada troca de caminhão; uma linha por janela quando ela passa a ser simulada)

# no jogo, com um caminhão carregado e a câmera interna
Truck configuration: id='<id>' brand='<marca>' name='<nome>' cabin=(...) head=(...)
Scene depth: <L>x<A> <formato> (<n> draws/frame, the last deferred view)   (sem o final quando o jogo não usa G-buffer; se não aparecer: No scene depth identified for <n> frames (...), seção 6.8)
Camera projection: vertical FOV <graus> deg, aspect <...>, near <...>, far <...>, reversed Z, <...> major
Game glass buffer <L>x<A>
Game glass draws bind pixel constants as a range (<n> constants at <n>): restored with the range
Cabin glass: <n> cells, projection depth x view depth = <...> (10-90 %: <...>); main camera near <...>
Windshield calibration #1 (game glass): distance <m> m, rake <graus> deg, width <m> m, height <m> m, ...
Window calibration (left window) #1: plane <m> m from the cabin's centre (normal ...), length <m> m, height <m> m, ...
Window (right window): mirrored from the left window until seen
```

Os recursos de GPU dos seis vidros são criados na inicialização, mesmo com `SideWindows=false` ou `OtherWindows=false` (`CreateSimResources` em `src/graphics/rain_system.cpp`). No ambiente validado (sessões 10 e 11, 2026-10-28), a linha `Game glass draws bind pixel constants as a range (16 constants at 4368): restored with the range` apareceu uma vez por sessão (seção 10.1).

Onde a sequência para indica a seção a consultar:

- Nenhum arquivo de log: seção 3.
- O log termina antes de `Initialisation complete`: seção 3.1.
- Não aparece `Game swapchain:`: o plugin nunca viu um quadro do jogo (hooks de DXGI falharam ou o jogo não está em DirectX 11). Seções 3 e 3.1.
- Não aparece `ImGui ... overlay initialised`: seção 4.
- Não aparece `Truck configuration:`: carregue um save; sem caminhão não há água (seção 5).
- Não aparece nenhuma linha `Windshield calibration #...`: seção 6.1.

### 2.6 Diagnóstico do jogador: início, a cada minuto e no fim

Linhas para entender o relatório de um jogador sem precisar de outros arquivos (`src/core/diagnostics.cpp`, `LogDiagnosticsMinute` em `src/core/plugin.cpp`, `RenderReport` em `src/graphics/frame_tracker.cpp`, `TakeWaterReport` em `src/graphics/rain_system.cpp`). Contam com poucos inteiros por quadro; o texto é montado uma vez por minuto.

No início:

- `Build: source <id> (git <commit> + <n> changed files), plugin file SHA-256 <16 hex>`: qual código é. O hash é o mesmo que as notas de teste usam para nomear builds (`Get-FileHash`, os 16 primeiros dígitos); `<id>` é um hash do conteúdo de `src/` e `shaders/`, gerado a cada build por `cmake/BuildId.cmake`.
- `Game render settings (config.cfg ...)`: as configurações do jogo que mudam o quadro (r_device, resolução, r_scale, r_aa, r_dof, SSAO, espelhos, multimonitor, as gotas internas do jogo, Tobii/TrackIR), como a última sessão do jogo deixou.
- `Settings: <n> differ from the defaults: ...`: o que o jogador mudou no plugin. Mudanças depois disso saem em `Settings changed since the last such line` no minuto seguinte.
- `ReShade loaded: ...`, `ReShade settings: ...`, `ReShade preset: <n> effects on: ...`: só com ReShade. Diz o nome com que ele foi carregado (como `dxgi.dll` ou `d3d11.dll` ele embrulha os objetos Direct3D do jogo), as opções de depth do `ReShade.ini` e os efeitos ligados no preset.

A cada minuto, junto da linha `Performance:`:

- `Frame times`: média, o 1 % mais lento, o pior quadro, quadros acima de 33/50/100 ms, o custo do plugin por quadro (CPU e GPU) e quanto o jogo esperou dentro do `Present`. Espera perto do tempo do quadro: a GPU, o v-sync ou um limitador dão o ritmo; espera pequena: a CPU.
- `System`: CPU e memória do processo do jogo, memória livre da máquina, fonte de energia. `Power: on battery` e `battery saver on` também saem na hora em que mudam.
- `Water in <n> frames`: em quantos quadros a água foi desenhada (antes da HUD ou no Present) e por que não nos outros (câmera fora da cabine, assentando depois de uma troca, sem caminhão, simulação desligada, pausado, vidro seco parado, sem depth da cena, projeção desconhecida).
- `Frame structure in <n> frames`: onde a água entrou no quadro, quando o depth da cena ficou pronto e se outra coisa o copiou ou limpou depois (o add-on de depth do ReShade, por exemplo), trocas e perdas do depth da cena, as gotas do jogo escondidas ou por quê não, a interface desenhada sobre a imagem, e os desenhos de tela cheia no back buffer. O jogo faz um por quadro; mais que isso depois da interface são efeitos de outra camada sobre a imagem.
- `Plugin frames`: quadros sem o trabalho da água e por quê (plugin desligado, sem sistema de chuva, back buffer indisponível).

Na hora em que acontecem, no máximo uma linha por intervalo: `Scene depth switch: ... (<regra>); this frame's depth buffers: [...]`, `Scene depth lost`, `Water now drawn present (was before HUD)`, `Game paused`/`Game running`.

No fim: quatro linhas `Session summary` com os mesmos totais da sessão inteira.

Gravações automáticas (`src/utils/flight_recorder.h`): o plugin guarda na memória os últimos ~20 s, quadro a quadro, e grava um arquivo em `RealisticRainDiagnostics\` (ao lado da DLL) quando algo dá errado durante o jogo. Isso acontece quando:

- o depth da cena troca ou some com a água sendo desenhada;
- a água some por um segundo depois de pelo menos 5 s desenhada, por um motivo que não é do jogador (sem depth, projeção desconhecida, nada para desenhar);
- um quadro passa de 250 ms;
- as gotas do jogo aparecem e somem 8 vezes em 600 quadros.

Na hora, a estrutura dos próximos quadros vai para `<data>_<tipo>_frames.txt`; 2 s depois, os últimos 22 s vão para `<data>_<tipo>.txt`, uma linha por quadro (tempo, duração, custo do plugin, depth, motivo da água, ponto de entrada, gotas do jogo, desenhos no back buffer, flags). O log avisa com `Diagnostics: <tipo> at <t> s ...`. Cada tipo grava no máximo uma vez a cada 10 minutos, com no máximo 8 gravações por sessão; a pasta guarda os 40 arquivos mais novos.

Pacote de diagnóstico: o botão **Gerar pacote de diagnóstico**, no card de medições da página Diagnóstico, grava `RealisticRainDiagnostics\RealisticRain_diagnostico_<data>.zip`. O pacote traz:

- o log e o da sessão anterior;
- o `.cfg`;
- o autodiagnóstico;
- os últimos 20 s;
- a última captura de quadro;
- as gravações automáticas desta sessão.

Não leva imagens. É esse arquivo que o jogador deve mandar com o relato. Logo abaixo do botão fica o autodiagnóstico, uma linha por item com bolinha verde (ok), âmbar (aviso), vermelha (falha) ou cinza (informação). Os itens são: quadros do jogo, caminhão, câmera, depth da cena, projeção, água, ponto da água, gotas do jogo, outras camadas gráficas (ReShade, proxy dxgi), multiplayer, desempenho, memória de vídeo e o último erro.

Para quem analisa o relato: `python tools/log_report.py <log> [--game game.log.txt] [--compare log_bom.log] [--out relatorio.txt]` resume o log de um jogador em uma página. O resumo traz:

- identidade: build, jogo, GPU, módulos e camadas gráficas (ReShade inclusive);
- as configurações de render do jogo (do próprio log ou, nos logs antigos, do `game.log.txt` com `--game`) e as do plugin;
- os totais por minuto somados e a linha do tempo, com as linhas repetidas agrupadas;
- os avisos e erros;
- uma lista de achados: água ausente por falha, projeção nunca encontrada, depth trocando de buffer, depth copiado ou limpo por outra camada, efeitos sobre a imagem, gotas do jogo piscando, parte do plugin no quadro, ritmo dado pela GPU ou pela CPU, travamentos, memória de vídeo, ReShade e feature level 11.0.

`--compare` põe os números principais lado a lado com um log de uma sessão que funcionou. Serve para logs de qualquer build: nos antigos usa as linhas `Performance:`, `Camera projection` e as das gotas do jogo.

Privacidade: a pasta do usuário do Windows sai como `%USERPROFILE%` em toda linha do log (`src/utils/privacy.cpp`). Os valores do `ReShade.ini` e do `config.cfg` que são caminhos saem como `<path>`. O plugin não grava nome de perfil, Steam ID nem nada do save.

## 3. O plugin não carrega

**Sinal:** não existe `RealisticRainPlugin.log` nem na pasta da DLL nem em `Documentos\Euro Truck Simulator 2\`, e o painel não abre. O log só é criado dentro de `scs_telemetry_init`. Se ele não existe, o jogo não carregou a DLL ou não chegou a inicializá-la.

1. **Aviso do SDK.** Com plugins na pasta, o jogo mostra a cada início um aviso sobre o uso de recursos avançados do SDK, que precisa ser confirmado com OK. Só depois disso o jogo chama `scs_telemetry_init` e o plugin cria o log (`src/core/plugin_main.cpp`; o estudo de viabilidade, seção 4).
2. **Pasta errada.** A DLL tem que estar em `<ETS2>\bin\win_x64\plugins\`, porque o jogo carrega toda DLL dessa pasta. Ela não funciona em `<ETS2>\bin\win_x64\` (onde fica o `dxgi.dll` do snowymoon), em `Documentos\Euro Truck Simulator 2\mod\` nem empacotada como mod `.scs`. A pasta `plugins` pode não existir; `tools/install.ps1` a cria.
   - `install.ps1` acha o jogo pelo registro da Steam, por `libraryfolders.vdf` e por `appmanifest_227300.acf`. Se não achar, ele para com `Euro Truck Simulator 2 was not found. Pass -GameDir "<path to Euro Truck Simulator 2>".`
   - Com o jogo aberto, a DLL fica bloqueada e o script recusa: `eurotrucks2.exe is running - close the game before installing (the DLL is locked while the game runs).`
3. **32/64 bits.** O projeto só gera DLL de 64 bits (o `CMakeLists.txt` aborta em qualquer outra configuração) e ela é para `bin\win_x64`. A DLL não depende do Visual C++ Redistributable (CRT estático).
4. **Versão.**
   - O plugin aceita as versões 1.00 e 1.01 da API de telemetria. Com outra versão, ele recusa a inicialização antes de criar o log (`src/core/plugin_main.cpp`).
   - Só o ETS2 1.61.1.9 foi validado. Em outra versão, confira no log `Game executable: ... (file version ...)` e avisos como `Telemetry game version is newer than this SDK knows; channel semantics may have changed`, `Unexpected telemetry game version ...` e `Channel '...' unavailable (result ...) - the feature using it will degrade`.
   - `Game id is '<id>', not 'eut2' - the plugin is designed for Euro Truck Simulator 2` indica outro jogo, como o American Truck Simulator, que não é suportado.
   - Leitura de clima, câmera, limpador e o console dependem de assinaturas no executável e podem ficar indisponíveis após uma atualização (`Game memory scan: ...` com `false`). O resto do plugin continua. As heurísticas de renderização (profundidade da cena, ponto antes da HUD, reconhecimento dos draws de vidro) dependem de como o jogo desenha e não foram verificadas fora do 1.61.1.9.
5. **Renderizador.** Só DirectX 11 é suportado. Com outro renderizador, o log mostra `The swapchain is not driven by Direct3D 11 (DX12/Vulkan backend?). The plugin only supports the DX11 renderer.` e nada é desenhado. No ambiente validado, o `game.log.txt` mostra `[gfx] Selected rendering device 'dx11'`.

### 3.1 O log existe, mas a inicialização parou

| Mensagem | Efeito |
|---|---|
| `Exception 0x........ during initialisation; plugin disabled` | O plugin se desativa nesta sessão; o jogo segue. Reporte (seção 8.3). |
| `register_for_event(<n>) failed` seguida de `Telemetry registration failed; plugin disabled` | O SDK recusou o registro; plugin desativado. |
| `MinHook initialisation failed: ...` | Nenhum hook foi instalado: sem painel e sem água. |
| `Could not create a dummy swapchain (0x...); graphics features disabled` ou `DXGI hooks unavailable: overlay and rain rendering disabled` | Sem painel e sem água; a telemetria continua. |
| `Hook '<nome>' not installed: ...`, `MH_CreateHook(<nome>) failed: ...`, `MH_EnableHook(<nome>) failed: ...` | Aquele hook específico falhou. O nome indica o que foi afetado: `IDXGISwapChain::*` (tudo), `IDirectInputDevice8W::*` (bloqueio do jogo com o painel aberto), `Ctx::*` (ponto antes da HUD, vidro do jogo). |

## 4. O painel não abre

1. **Atalho.** O padrão é `ALT+R`. O atalho em uso aparece no log (`Initialisation complete (menu hotkey ALT+R)`) e na aba **General**. Para trocar, use `[General] MenuHotkey=` (exemplos aceitos: `ALT+R`, `CTRL+SHIFT+R`, `F10`, `SHIFT+F7`) ou **General > Change Hotkey**: pressione a nova combinação (Esc cancela). A troca gera `Menu hotkey changed to <atalho>`. Um valor inválido no `.cfg` gera o aviso da seção 1.1 e volta ao padrão `ALT+R`, mesmo que outro atalho estivesse em uso.
2. **Combinação exata.** Modificadores a mais impedem o acionamento: com `ALT+R`, `CTRL+ALT+R` não abre (`HotkeyMatches` em `src/config/hotkey.h`).
3. **Foco.** O atalho só é lido com a janela do jogo em primeiro plano (`Plugin::PollHotkey` em `src/core/plugin.cpp`).
4. **O painel ainda não existe.** Ele é criado no primeiro quadro apresentado pela janela do jogo. Procure no log `Game swapchain: ...` e `ImGui ... overlay initialised (dpi scale ...)`.
   - `Overlay unavailable`, `ImGui Win32 backend init failed` ou `ImGui DX11 backend init failed`: não há painel, mas a água pode continuar funcionando.
   - `DXGI hooks unavailable: ...` ou o erro de Direct3D 11 da seção 3: não há painel nem água.
5. **Outros menus e atalhos.** A tecla End abre o menu do snowymoon, não o deste plugin (seção 10.3). Não use `END` como `MenuHotkey`. Outros programas residentes podem usar a mesma combinação; se dois menus reagirem juntos, troque o atalho. O uso do painel ao mesmo tempo que o menu do snowymoon, ou que overlays como os da Steam e do RTSS, não foi testado.
6. **Apito ao abrir o painel.** Até 2026-11-04 o `ALT+letra` do atalho fazia o Windows apitar, porque o caractere gerado pela tecla (`WM_SYSCHAR`) chegava ao jogo como um atalho de menu sem menu. O plugin agora o descarta.
7. **"O caminhão não responde."** Com o painel aberto, o plugin entrega ao jogo um mouse neutro pelos hooks de DirectInput: o painel é usado com o mouse. Isso é intencional. A barra compacta (o painel recolhido) também é o painel aberto. Feche o painel com o atalho ou com o botão de fechar.
   - **O teclado fica com o jogo** com o painel aberto, desde 12/11/2026 (pedido do usuário: o painel não usa teclado). Antes, o teclado também era entregue neutro ao jogo, e com o painel aberto não se dirigia pelo teclado nem se abria o console. Agora o painel não recebe nenhuma tecla (`Overlay::HandleWndProc`); por isso o Esc e o Ctrl+número do painel não fazem mais nada (com as teclas indo também para o jogo, o Esc fecharia o painel e abriria o menu de pausa). O teclado só fica com o plugin enquanto **Change Hotkey** espera a nova combinação (`SetGameKeyboardBlocked`). Os atalhos do plugin (painel e ar-condicionado) continuam funcionando com o painel aberto ou fechado: são lidos à parte (`GetAsyncKeyState`, `Plugin::PollHotkey`).
   - **Volante, pedais, câmbio, joystick e gamepad** continuam indo para o jogo com o painel aberto, desde 12/11/2026: só o teclado e o mouse ficam com o painel. Antes, os dados em fila do DirectInput (`GetDeviceData`) de todos os dispositivos eram descartados com o painel aberto, e a entrada bruta (`WM_INPUT`) era engolida inteira; um jogador relatou o volante parado com o painel ou a barra compacta abertos. Agora o plugin pergunta o tipo de cada dispositivo (`GetCapabilities`) e só segura os do tipo teclado e mouse; a entrada bruta de dispositivos HID passa para o jogo (`src/hooks/input_hooks.cpp`, `src/ui/overlay.cpp`). COMPILADO; não testado com um volante (não há um no PC de desenvolvimento).
   - **O console do jogo** abre pela tecla à esquerda do 1, embaixo do Esc (no teclado americano ela mostra `~`, no ABNT2 as aspas, no alemão `^`: é a mesma tecla, `DIK_GRAVE`). Até 12/11/2026, com o painel aberto ou a barra compacta na tela, essa tecla ia para o painel e o console não abria; agora ela vai para o jogo também com o painel aberto. Teste de 12/11/2026 (sessão 168a, ETS2 1.62.2.1s, `uset g_console "1"`): com o plugin carregado o console abriu e fechou pela tecla, também depois de abrir e fechar o painel. O plugin não mexe em `g_console` nem em nenhum outro valor do `config.cfg` do jogo; o console precisa de `uset g_console "1"` lá. Se o log tiver `No DirectInput hook installed; game input cannot be blocked while the panel is open`, o jogo continua recebendo os comandos mesmo com o painel aberto. Ao acionar o atalho, a tecla principal fica escondida do jogo enquanto estiver pressionada, para que `ALT+R` não dispare também a função do R no jogo.
8. **Janelas que não são o painel.** Com **Debug Mode** ligado e o painel fechado, a janela fixa no canto superior esquerdo (`RealisticRain <fps> fps  CPU <ms> ms  GPU <ms> ms`) é o HUD de estatísticas (`[Debug] ShowStats`). Com **Show vectors**, aparece um diagrama na borda esquerda da tela, centralizado na vertical, com o painel aberto ou fechado (`[Debug] ShowVectors`, não validado no jogo). Desligue **Debug Mode** para escondê-los.

## 5. Não aparece água

Abra o painel na aba **Debug**: ela mostra quase tudo que esta lista verifica. Siga a ordem.

**Desde a build de 15/11/2026, o próprio plugin avisa quando a água deveria aparecer e não aparece** (seção 27.1 de a arquitetura). Depois de 3 s sem conseguir desenhar, as gotas do próprio jogo voltam ao vidro (o vidro não fica mais seco na chuva), a linha de estado no canto do painel fica vermelha com o motivo, e o log ganha `Water that should be on the glass is not drawn (<motivo>; ...)`. Depois de 8 s aparece um aviso na tela, com o painel fechado, por 14 s (no máximo 3 por sessão). Os motivos:

| Texto na tela | No log | O que quer dizer |
|---|---|---|
| "Sem água: o jogo desenha por outro dispositivo." | `the game draws through another device than the one its frames are presented through` | uma camada apresenta os quadros por um dispositivo próprio (Smooth Motion, outra geração de quadros). Veja o parágrafo do Smooth Motion abaixo; se o log também mostrar `how its frames get there was not recognised`, a camada é outra: envie o pacote de diagnóstico |
| "Sem água: profundidade da cena não encontrada." | `the scene depth is not found` | o plugin não achou o depth do quadro (um mod que muda os passes, upscaler muito baixo, MSAA); a linha `Scene depth` e as `Frame structure` do log dizem o que ele viu |
| "Sem água: câmera do jogo não encontrada." | `the camera's projection is not found` | a matriz da câmera não foi achada nas constantes do jogo |
| "Sem água: a imagem do jogo não pode ser usada." | `the picture cannot be drawn on` | o alvo final não aceitou o desenho (formato ou vista de alvo) |
| "Sem água: nada para desenhar neste quadro." | `nothing to draw` | `[Advanced] InjectionPoint=BeforeUI` e nenhum HUD desenhado (volte para `Auto`) |

O aviso só conta os quadros em que **o próprio jogo desenhou as gotas dele** (ou em que o jogo desenha por outro dispositivo): vidro seco, câmera olhando para dentro da cabine, o mapa em tela cheia e os segundos depois de carregar um veículo não disparam nada.

O aviso some sozinho quando a água volta (`Water drawn again` no log). Em qualquer um dos casos, o que ajuda é o pacote de diagnóstico (painel, aba DIAGNÓSTICO, "Gerar pacote de diagnóstico"); `tools/log_report.py` resume esses avisos na lista de achados. Status: VALIDADO NO JOGO com a falha forçada pelo harness (`override waterfault 1`, sessão e392); nenhum dos motivos foi provocado por uma camada de verdade.

**Antes da lista: o painel abre, o clima obedece e não há água em vidro nenhum.** Em builds anteriores a 10/11/2026 22:23, isso acontece quando o plugin não vê os draws do jogo. O log mostra `Water not drawn: no scene depth ... depth never captured`, `Projection unknown; constant uploads in a scanned frame: 0 discard maps` e, na linha `Performance:`, `0 draws` (ou muito poucos) com milhares de `hooked calls`. A causa conhecida é o Direct3D trocar as funções de desenho do contexto depois de cada flush, quando os hooks do plugin entram logo depois de um (seção 4.3 de a arquitetura; visto no Windows 10.0.26300, reproduzido e corrigido no jogo nas sessões 153a e 153b). A build de 10/11/2026 22:23 em diante engancha todas; nela, a linha `Graphics calls ...` diz quantas chamadas do jogo foram vistas e se a tabela mudou. Se ela mostrar `the game's 0` com chamadas `on other contexts`, o jogo desenha por outro contexto e o caso é o do parágrafo seguinte.

**O mesmo sintoma com o NVIDIA Smooth Motion ligado** (ou "funciona quando desligo o Smooth Motion"). O Smooth Motion apresenta os quadros do jogo por um dispositivo próprio, e as builds até a 0.2.1 seguiam esse dispositivo em vez do dispositivo do jogo: `Graphics calls ...: the game's N (draws 0) ... on other contexts ... of another device`, `Water not drawn: no scene depth`. A build de 11/11/2026 em diante muda-se para o dispositivo do jogo (seção 4.2.1 de a arquitetura); o log mostra `The game draws on another device than the one its frames are presented through ...` e, logo depois, `the plugin moved to the game's device ...`. Nesse modo o contador mostra dois números, `115/233 fps`: os quadros do jogo e os que chegam à tela com os gerados. Não é preciso desligar o Smooth Motion. Se o log mostrar `how its frames get there was not recognised: the water stays off`, a camada é outra ou trabalha de outro jeito: envie o log, ele traz 80 linhas `Other context: ...` com o que ela faz. Status: VALIDADO NO JOGO no ETS2 com snowymoon (sessão 156e); sem snowymoon e no ATS, não testado.

**Jogo iniciado com `-experimental_vr -openvr` (ou `-openxr`, `-oculus`) e aberto como janela comum, sem água.** O plugin sabe que o jogo foi *pedido* em VR pela linha de comando; se o runtime não inicia, o jogo fica na tela e nenhuma imagem de olho aparece. O log do jogo (`game.log.txt`) diz o motivo; visto aqui no ATS em 14/11/2026: `<ERROR> [openvr] Unable to init entrypoints`, porque a pasta `bin\win_x64` do jogo não tinha a `openvr_api.dll` (o jogo não vem com ela; no ETS2 ela foi copiada do SteamVR). Até a build de 14/11/2026 21:16 o plugin ficava esperando os olhos e não desenhava nada. Nas builds seguintes, depois de 600 quadros dirigindo (jogo não pausado) sem nenhuma imagem de olho, o log mostra `VR: the game was asked into a headset (-experimental_vr) and has drawn no eye picture in 600 frames of driving: it is on the screen ... the water goes into the window` e a água volta para a janela. Status: COMPILADO; a troca foi vista no log (sessão a346), a água na janela depois dela não foi fotografada. Para jogar em VR de verdade com o OpenVR, a `openvr_api.dll` do SteamVR (`SteamVR\bin\win64`) precisa estar ao lado do executável do jogo.

1. **Plugin e simulação ligados.** **General > Enable Plugin** (`[General] Enabled`) e **General > Rain Simulation** (`[General] RainSimulation`). Com `Enabled=false`, nada é simulado nem desenhado, mas o painel continua abrindo.
2. **Câmera interna.** A água só é desenhada na câmera interna da cabine (tecla 1 nos controles padrão do jogo). Na aba Debug, procure `Camera: interior (2, source game)`. As outras câmeras (`behind`, `window`, `cabin`, `top` e as demais) escondem a água. Quando o tipo de câmera não pode ser lido, a linha mostra `source assumed` e o plugin assume câmera interna. A mensagem `Camera type signatures: ... - camera detection falls back to depth heuristics` fala em heurísticas de profundidade, mas o código atual apenas assume câmera interna.
3. **Caminhão carregado.** A água só aparece depois que o SDK envia a configuração do caminhão (log `Truck configuration: id='...' ...`; aba Debug `Truck: <id>`). No menu principal, antes de carregar um perfil, não há água.
4. **Intensidade da chuva.** Na aba Debug, veja `Rain: <intensidade> (<mm/h>) source <game, manual ou override>`. Na aba **Environment**, veja `Game weather: <nice, bad (rain) ou unknown>   rain <x>   at truck <y>` (o valor `-1.00` quer dizer leitura indisponível).
   - Com **Rain source** = `Game` (padrão), o plugin usa a intensidade lida na memória do jogo. Se o valor `rain` da aba Environment estiver em zero (tempo sem chuva), não há água. Se a leitura não estiver disponível (assinatura não encontrada, menus, carregamento), o plugin usa o controle **Rain > Rain Intensity** e a linha mostra `source manual`. Com a leitura disponível, **Rain Intensity** não tem efeito.
   - Medido na sessão 9 (2026-10-28): 41 s depois do comando de console `g_set_weather 1 i`, a intensidade usada pelo plugin, com fonte `game`, estava em 0,01. Mudar o clima do jogo para chuva não garante água imediata; não há medição com espera mais longa.
   - Para ter chuva independente do clima do jogo: **Environment > Rain source** = `Manual` e **Rain > Rain Intensity** maior que zero.
   - Os botões de preset (`Rain`, `Clear`, `Cloudy`, `Storm`, `Custom`, `Auto`) só agem com **Control game weather** ligado. Nesse caso, o plugin envia comandos de console (`uset g_bad_weather_factor`, `g_set_weather`, `g_set_skybox`), só em single player (com TruckersMP: `TruckersMP detected: the plugin never changes the game weather in multiplayer`) e só se o executor de console foi encontrado (`Console executor at exe+...`; caso contrário, `Console command '...' not executed (console bridge unavailable)`). Com o controle desligado, o preset é apenas gravado no `.cfg`. A mensagem `... only the plugin's rain follows it` diz o contrário, mas o código atual não usa o preset na simulação. Status: COMPILADO, sem validação no jogo registrada.
   - **A chuva do jogo vai a 0 e volta sem parar, com o céu trocando** (relato de 2026-11-17): controle do clima ligado, um preset que não é chuva à direita (`Clear`, `Cloudy`, `Auto` ou `Custom`) e a intensidade manual à esquerda. O preset deixava o jogo voltar ao tempo bom, e a chuva manual pedia tempo ruim de novo. Corrigido na build `A8211B33E1265EFC` (a arquitetura seção 15): enquanto a intensidade manual estiver ligada, ela segura o tempo ruim, e o preset da direita volta quando ela desligar. No log: `Weather: the manual rain (...) holds the game's weather over the preset ...` ao ligar e `Weather: the manual rain no longer holds the game's weather: the preset ... again` ao desligar. Várias linhas `Weather: the game's rain stopped (...): asking again` seguidas, com a intensidade manual ligada, indicam um caso novo: pedir o log.
   - A intensidade muda aos poucos: a constante de tempo é `RainTransition`/3 (padrão `RainTransition=25` s). Com o jogo pausado, ela não muda.
5. **Cobertura.** Sob pontes, túneis e marquises, o plugin para de criar gotas novas; a água que já está no vidro fica. A aba Debug mostra `cover <0 a 1> (<fonte>)`, com fonte `depth: covered`, `depth: open sky`, `depth: no view` ou `game area` (chuva que chega ao caminhão, lida no jogo). Para descartar essa causa, use `[Advanced] CoverDetection=false`. `[Advanced] CoverSensitivity` vai de 0 a 1: valores maiores contam como cobertura superfícies mais distantes (de 4 m a 16 m, pelo código). Desde 2026-11-04, com o caminhão parado, só contam superfícies sobre ele (raio de visão subindo 20° ou mais, a superfície 1,5 m ou mais acima do olho e a até 6 m na horizontal). Também não contam as peças do próprio caminhão a menos de 1 m além do para-brisa. Antes, no DAF XF (XF105) parado, a estrada e o morro à frente cortavam a chuva até a câmera girar (`cover 1.00 (depth: covered)` com o caminhão a céu aberto). Status: VALIDADO NO JOGO nesse caso (sessão s103); sob uma ponte, não testado. O log registra `Cover probe: ...` quando a decisão muda.
6. **Pausa.** Com o jogo pausado, a simulação congela (aba Debug: `Telemetry: paused`) e a água some na hora, qualquer que seja o ponto de composição (desde 2026-11-16; antes, composta antes da HUD, ela continuava visível sob os menus e em volta deles por alguns segundos). Ao sair da pausa, ela volta.
7. **`[Advanced] InjectionPoint`** (só no `.cfg`).
   - `Auto` (padrão): compõe antes da HUD. Num quadro em que isso não aconteceu, compõe no `Present`, por cima da HUD.
   - `BeforeUI`: só antes da HUD, sem reserva. Se o ponto antes da HUD não for detectado, não há água.
   - `Present`: sempre no `Present`, com a água por cima da HUD e oculta durante a pausa.
   - Sem água com `BeforeUI`: volte para `Auto`. A mensagem `Some context hooks failed; before-HUD injection may fall back to Present` indica que o ponto antes da HUD pode não estar disponível.
8. **Vista de depuração ativa.** Com **Debug Mode** ligado e **Debug view** diferente de `None`, a água normal é trocada por cores de diagnóstico; `GameGlass` e `Contact` cobrem a tela inteira (seção 6.3).
9. **Erros.** A aba Debug mostra `Last error: ...` em vermelho.
   - `Rain renderer fault; rain disabled`: a água foi desligada até o jogo ser reiniciado (seção 8.1).
   - `Rain renderer initialisation failed; rain disabled (overlay keeps working)` no log: falhou a criação de shaders ou de recursos de GPU. Veja as linhas anteriores: `Creating the rain shaders failed`, `Creating rain pipeline states failed`, `Allocating simulation buffers failed (<vidro>)` ou `Creating simulation views/textures failed (<vidro>)`. Nos dois últimos casos, tente uma `Quality` menor no `.cfg` e reinicie o jogo.
   - Se a recriação dos recursos falhar depois de uma troca de qualidade, a água para sem outra mensagem além dessas linhas.

### 5.x A agenda de chuva não faz chover (desde 2026-11-16)

A agenda (`RealisticRainSchedule.cfg`, `CONFIGURATION` 8.4.1) comanda o clima do jogo. Procure no log, em ordem:

| No log | O que quer dizer | O que fazer |
|---|---|---|
| `Rain schedule: no RealisticRainSchedule.cfg (off)` | não há agenda | crie chuvas na página AGENDA do painel (ALT+R), ou escreva o arquivo |
| `Rain schedule: off, ...` | o arquivo tem `Enabled=false` | `Enabled=true` |
| `Rain schedule: [Slot.N] ...: ...; the slot is switched off` | uma chuva com um valor ilegível (a linha está no aviso) | corrija o valor; as outras chuvas valem |
| `Schedule: dry at ...` sem nenhum `clouds`/`rising` | a hora da agenda não chegou (relógio do jogo ≠ relógio do PC: veja `Clock`) | a linha mostra o dia e a hora que a agenda está usando |
| nenhuma linha `Schedule: 'g_set_weather ...` | sem console (`console=false` na linha `Game memory scan`), ou multiplayer (TruckersMP, ou o Convoy do jogo) | a agenda nunca muda o clima em multiplayer |
| `Schedule: the game's rain could not be held here` | o clima desta região não tem valores de chuva no tempo ruim | a agenda pede tempo ruim e, se não chover em 8 s, o clima padrão (o céu pode mudar de cor) |
| `Schedule: the weather ... chosen by hand stands until ...` | um bloco de clima foi clicado no painel | vale até a próxima mudança da agenda |

O status do harness (`schedule`) mostra o estado (`on`, `off`, `suspended: multiplayer`, `no console`, `player override`,
`waiting for the game`), a fase e a próxima chuva. Status: IMPLEMENTADO, nada validado no jogo.

### 5.y A chuva do plugin não aparece na print do jogo

Relato de um jogador da 0.2.1 (2026-11-16): "quando tira uma print no jogo, a chuva não aparece na print, aparece a padrão do
jogo". Com a build `05F17FDA482FEFD0` não se reproduz (er16, ETS2, 1920x1080). A print do jogo (F10, e também a da Steam, que o
jogo trata com `g_steam_screenshots`) é a imagem apresentada, com o HUD e com a água do plugin. A cada quadro, antes de tudo, o
jogo copia o back buffer apresentado (`copy ... <- BACKBUFFER` na estrutura do `capture_frames`). O usuário confirmou que a print
agora sai normal. Se o relato voltar, pergunte a versão do plugin e como a imagem foi tirada:

- **modo foto** (tecla `=`): o jogo pausa e a câmera passa a ser a 13. O plugin não desenha água fora da câmera do interior e
  devolve as gotas do próprio jogo (no log, `Camera: 2 -> 13 (not interior)` e `The game's raindrops on its glass are no longer
  hidden`). Com a câmera do lado de fora é o certo (er17). Uma câmera do modo foto posta dentro da cabine não foi testada;
- `hq_screenshot` (console): o jogo desenha a imagem de novo, em blocos e em alta resolução. Não testado;
- capturas por fora do jogo (Print Screen, Xbox Game Bar, NVIDIA): leem a tela apresentada, que já tem a água.

## 6. Água no lugar errado ou faltando em um vidro

### 6.1 A calibração precisa ver o vidro

- Até a primeira medição, o para-brisa usa a geometria padrão de `[Glass]` (`Distance`, `Rake`, `Width`, `Height`, `Bottom`, `CenterX`), que pode não coincidir com o caminhão.
- Com `[Glass] AutoCalibrate=true` (padrão), o plugin mede os vidros a partir dos draws de vidro do próprio jogo. Até a 1.61, o jogo desenha cada vidro em duas passadas, uma multiplicativa e uma aditiva; na 1.62, numa passada só, com blend de duas fontes. O plugin reconhece a passada que tinge a cena atrás do vidro e a repete num buffer próprio, com o teste de profundidade do jogo, guardando 1/w de clip (a profundidade métrica). Os pontos de vidro são separados em até seis planos (RANSAC), do maior para o menor (`src/simulation/glass_calibration.cpp`):
  - a normal classifica cada plano: para a frente, para-brisa; para a esquerda ou para a direita, janela lateral; para cima, teto; o resto, "outro";
  - o maior plano voltado para a frente é o para-brisa, e o maior voltado para cima é o vidro de teto;
  - de cada lado, a janela da porta é o maior plano lateral cujo topo fica a menos de 0,6 m abaixo do olho; um plano inteiro abaixo dela é a janela inferior da porta (`SelectMainPanes`). O tamanho na tela não decide: olhando para baixo, a janela inferior pode ocupar mais da imagem que a da porta.
- A medição só roda quando três condições valem ao mesmo tempo:
  - `AutoCalibrate=true`;
  - a profundidade da cena é válida no quadro (na aba Debug, `Scene depth:` mostra tamanho, near e far, e não `no depth this frame` nem `projection unknown`);
  - a água está "visível" (câmera interna, caminhão carregado, `RainSimulation=true`).

  Não precisa estar chovendo. O intervalo é de 0,5 s enquanto houver menos de 5 medições do para-brisa e de 3 s depois disso (pelo código).
- **O que fazer:** na câmera interna, olhe para a frente com o para-brisa inteiro na tela; depois olhe para a esquerda e para a direita, para as janelas das portas (com o mouse ou as teclas de olhar para os lados); se o caminhão tiver vidro de teto ou janelas inferiores, olhe para eles também. Partes do vidro fora da imagem não são medidas: o plugin mantém a borda anterior ou espelha a borda do outro lado, porque a cabine é simétrica.
- **Onde conferir:** a aba Debug mostra `Windshield: <fonte> d=... rake=... w=... h=... bottom=... x=...; left <...>; right <...>`, seguida de `; roof window <...>`, `; lower left window <...>` e `; lower right window <...>` quando esses vidros são conhecidos.
  - Fonte `default`: ainda sem medição.
  - Fonte `depth opening`: medida pela abertura na profundidade da cabine, sem o vidro do jogo. Quando a profundidade da cabine não é métrica (o caso do ETS2, segundo o código), distância e inclinação ficam as de `[Glass] Distance` e `Rake` (desde 2026-11-04, as do retângulo em que o jogo desenha as gotas, quando ele é conhecido), e só as bordas são medidas. A linha termina com `; windshield <n> % game glass` quando essa parte foi medida. Se o jogo desenha como vidro menos de 40 % do para-brisa (Volvo FH 2021: só a faixa escura do topo), vem ` (water by depth)`: a água do para-brisa segue a profundidade, e não o vidro do jogo.
  - Fonte `game glass`: medida no vidro do jogo.
  - Para as janelas: `measured <L>x<A> at <distância>`, `mirrored ...` ou `none`.
- **No log:** `Windshield calibration #<n> (<fonte>): distance ... m, rake ... deg, width ... m, height ... m, bottom ... m, centre ... m (...)`, gravada na medição #1, na #6 e na primeira feita a partir do vidro do jogo. Quando a medição refina um plano, a água é movida para ficar no mesmo lugar do vidro: `Water remapped (<vidro>): pane origin moved <mm> mm, size ... -> ...`. Isso é normal.
- **Referência medida (DAF XF Euro 6, VALIDADO NO JOGO):**
  - Sessões anteriores: para-brisa a 1,01 m do olho, inclinação de 12,2° a 12,6°, largura de pelo menos 2,25 m; janela esquerda a 1,222 m e direita a 1,224 m do centro da cabine; janela da porta direita com 1,14 x 0,77 m quando inteira na vista.
  - Sessões 10 e 11 (2026-10-28, código de seis vidros): aba Debug com `game glass d=1.01 rake=11.1`, largura de 2,26 a 2,35 m e altura de 0,77 m; janelas das portas a 1,22 m a 1,23 m do centro da cabine, com 1,11 a 1,20 m de comprimento e 0,76 a 0,80 m de altura.
  - Outros caminhões não foram medidos. O DAF XF Euro 6 não tem vidro de teto nem janelas inferiores.
- Os controles da aba **Glass** (`Distance`, `Rake`, `Width`, `Height`, `Bottom edge`, `Centre offset`) só valem antes da primeira medição do caminhão ou com **Auto calibrate** desligado. Com `AutoCalibrate=false`, o para-brisa usa só esses valores e nenhuma outra janela é simulada.

Falhas do para-brisa aparecem como `Windshield calibration: no result (<motivo>): ...`, gravada quando o motivo muda e depois a cada 20 falhas:

| Motivo | Significado |
|---|---|
| `too little cabin glass` | Pouco vidro da cabine no quadro. |
| `no windshield pane in view` | Há vidro, mas nenhum plano voltado para a frente (por exemplo, olhando para o lado). |
| `pane differs from the fitted windshield` | Depois do ajuste, um plano frontal muito diferente (mais de 0,3 m ou 10°) foi ignorado, como uma tela ou a tampa dos instrumentos. |
| `pane differs from the game's windshield` | Desde 2026-11-04: o plano frontal discorda do retângulo em que o próprio jogo desenha as gotas (mais de 5° ou 0,10 m; a arquitetura, seção 7.4). |
| `roof glass not flat (the windshield's top)` (linha `Window calibration (roof window)`) | Desde 2026-11-04: um vidro voltado para cima que não é plano é o topo curvo do para-brisa, e não vidro de teto. O limite é 3 mm de desvio, ou 6 mm se a normal estiver a até 15° da vertical (um alçapão nivelado e levemente abaulado, como o do Actros MegaSpace, 4,1 mm). No Volvo FH 2021 é o caso normal, olhando para a frente (8,8 mm). A linha traz o desvio medido (`spread`). |
| `the game draws little of its windshield as glass` | Desde 2026-11-04: o jogo desenha como vidro menos de 40 % do para-brisa (Volvo FH 2021: só a faixa escura do topo). É o caso normal desse caminhão: o para-brisa fica medido pela abertura na profundidade, no plano do jogo, e a água segue a profundidade. |
| `implausible distance`, `implausible rake`, `implausible size` | Medida fora dos limites aceitos pelo código. |
| `no glass grid` | Sem dados do buffer de vidro. |
| `no depth`, `camera not facing forward`, `no opening ahead`, `windshield not ahead in view`, `opening too small`, `frame not visible`, `opening not on the plane`, `frame not planar` | Motivos do método de reserva, pela abertura na profundidade, usado antes de existir medição pelo vidro do jogo. Desde 2026-11-05, quando os dois métodos falham, a linha traz os dois: `no result (<motivo do vidro>; depth opening: <motivo da abertura>)`. |

**O para-brisa fica na geometria configurada (`glass: default ...` no report), com uma faixa seca junto a uma coluna.** Num caminhão cujo para-brisa o jogo quase não desenha como vidro (Volvo FH 2021), ele só é medido pela abertura na profundidade. Até a DLL de 2026-11-04, isso só acontecia olhando para a frente, ou a partir de um para-brisa já medido. Olhando só para os lados, para cima ou pelo zoom, ele não era medido nunca (relato de 2026-11-05, 00:21: 18 minutos). Desde 2026-11-05, os pontos do retângulo em que o jogo desenha as gotas servem de semente, e a primeira vista do para-brisa, de qualquer ângulo, já o mede (a arquitetura, seção 7.4).

Outras mensagens: `Windshield calibration unavailable (using the configured glass)` (a calibração não pôde ser criada; vale a geometria configurada) e `Game glass calibration unavailable (windshield measured from the depth opening only)`.

### 6.2 Uma janela sem água (portas, teto, janelas inferiores)

1. Janelas das portas: `[Glass] SideWindows=true` (aba **Glass**, **Side windows**). Vidro de teto e janelas inferiores das portas: `[Glass] OtherWindows=true` (padrão; aba **Glass**, **Roof and lower windows**).
2. `[Glass] AutoCalibrate=true`: a geometria das janelas só vem da calibração. Desligada, nenhuma janela é simulada.
3. `[Glass] UseGameGlass=true` (só no `.cfg`): as janelas só são desenhadas com o vidro do jogo daquele quadro.
4. A janela precisa ter sido vista ao menos uma vez, ou a do lado oposto, que é então espelhada (esquerda e direita; inferior esquerda e inferior direita). O vidro de teto não tem par: precisa ser visto. Olhe para os dois lados.
   - No log: `Window calibration (left window) #1: plane <m> m from the cabin's centre ...` e `Window (right window): mirrored from the left window until seen`. Os nomes são `left window`, `right window`, `roof window`, `lower left window` e `lower right window`.
   - Falhas aparecem como `Window calibration (<janela>): no result (<motivo>), <n> cells`. A linha só é gravada quando a janela tem células na vista e o motivo mudou: uma janela simplesmente fora da vista não gera linha.
   - Depois de trocar de caminhão, as janelas só são medidas passados 3,5 s, e uma janela de porta nova precisa de duas vistas seguidas que mostrem o mesmo vidro (cerca de meio segundo olhando para ela). Uma linha `Glass of truck '<id>': the stored right window rises ... above the windshield's top (...): the door windows are measured again` diz que o arquivo guardava um vidro errado para aquele caminhão (seção 7.5 de a arquitetura); basta olhar para as duas janelas de novo.
   - Motivos: `too little glass of that window`, `implausible distance`, `implausible size`, `too far from its door window` (uma janela inferior a mais de 0,3 m do plano da janela da porta), `roof glass too high above the eye` (vidro de teto a mais de 1,5 m do olho) e `roof glass not flat (the windshield's top)`.
   - Vidro de teto que o jogo não desenha como vidro (o Volvo FH 2021 l2h1): é medido pela abertura na profundidade, o céu visto pelo forro. O log diz `Window calibration (roof window, from its opening in the depth) #1: ...` ou `... no result (<motivo>)`, e a aba Debug mostra `roof window measured (depth)`. Motivos: `rim of the opening not visible`, `rim of the opening not level`, `rim of the opening not flat`, `opening not at a roof's height`, `the game draws that opening as glass`, `implausible size`. Olhe para o alçapão com a cabeça parada.
   - Vidro de teto de outra cabine do mesmo modelo: o arquivo de vidros guarda uma linha por modelo. Um teto guardado que a primeira vista desta cabine não confirma é medido de novo, e o log diz `Window calibration (roof window): the stored one (...) is not this cab's (...): measured again`.
   - **Nenhuma linha `calibration` no log inteiro** = nenhuma vista foi medida. Até a build `DC55A339D1AC5060` (2026-11-16, noite), isso acontecia quando a câmera calculada ficava a mais de 0,5° da câmera real do jogo (linha `Modelled camera vs the game's (its cabin draws): ... X deg mean`). Foi o caso do Crown Victoria do usuário no ATS, em modo carro: 1,04°. Sem a memória, só o para-brisa tinha água; com ela, a porta traseira direita ficava seca. Agora a medida usa a câmera do jogo, e o log diz uma vez por veículo `Glass measured through the game's own camera (its interior draws): the modelled camera stands ... off it`. Se ainda não houver nenhuma linha `calibration`, a cabeça não parou (é preciso 0,25 s parada, com o campo de visão estável por 1 s) ou o zoom estava apertado.
5. `Window simulation unavailable (<janela>): out of GPU memory?`: os recursos de GPU daquela janela não puderam ser criados. O para-brisa continua; tente uma `Quality` menor.
6. **Água vinda do para-brisa (forma simplificada, COMPILADO, não validado no jogo):** as gotas que saem por uma borda lateral do para-brisa reaparecem na borda dianteira da janela da porta daquele lado, na altura em que saíram, já escorrendo para trás, até 64 por lado e por quadro (`shaders/sim.hlsl`, `RainSystem::OnPresent`). O escoamento em volta da coluna A não é modelado. Fora isso, a janela recebe água de impactos diretos e de turbulência. Janelas das portas com menos água que o esperado em velocidade não são, por si, sinal de defeito.
7. Janelas inferiores não foram validadas no jogo. O vidro de teto foi validado em 11 cabines (sessões s106 e s107). O Volvo FH16 l2h3 (`volvo.fh16`) não tem vidro de teto desenhado pelo jogo.

### 6.3 Vistas de depuração

Ligue **General > Debug Mode** (`[Debug] Enabled=true`) e escolha **Debug > Debug view** (`[Debug] View=`). Sem Debug Mode, a escolha não tem efeito. As vistas aparecem nas mesmas condições da água (câmera interna, caminhão carregado, `RainSimulation` ligado) e substituem a água normal.

| Vista | O que mostra |
|---|---|
| `GameGlass` | A tela inteira. Preto: nenhum vidro do jogo no pixel; tela toda preta, olhando para um vidro, quer dizer que o buffer de vidro não está disponível naquele quadro. Vermelho: vidro do jogo. Verde: profundidade desse vidro, de 0 a 3 m (verde no máximo: 3 m ou mais; vidro a 3 m ou mais não recebe água). Azul: o plano a que o pixel pertence, com intensidade crescente na ordem para-brisa, janela esquerda, janela direita, teto, janela inferior esquerda, janela inferior direita, entre os vidros ativos. Vidro sem azul está longe de todos os planos (0,15 m do para-brisa, 0,08 m das janelas planas), ou o raio de visão não cruza nenhum deles perto desse vidro, ou fica a mais de 4 cm além do retângulo medido de todos os painéis (o painel foi medido menor que o vidro: olhe para esse vidro com a cabeça parada, ou pare o caminhão, para a calibração aumentar a borda); esse vidro fica sem água. Desde a versão 0.1.2, vidro da cabine que fica sem água por um motivo aparece sem vermelho: azul puro é a tampa de uma tela ou de um mostrador (regra da tampa, seção 6.6), e ciano é vidro que um painel só alcança pela margem além do seu retângulo (o painel foi medido menor que o vidro ali). |
| `Contact` | A tela inteira. O que está logo além do vidro do jogo, ao longo do raio de visão: as palhetas e os braços do limpador, a moldura do vidro. Vermelho a amarelo: a superfície visível está de 0 a 12 cm além do vidro. Cena com tom verde: mais longe. Azul: algo na frente do vidro (não deveria acontecer onde o vidro está visível). Cena escurecida: sem vidro do jogo no pixel; a tela inteira fica escurecida quando falta o buffer de vidro ou a profundidade da cena. VALIDADO NO JOGO na sessão 11: com o motor ligado, as duas palhetas do jogo apareceram como faixas radiais (seção 6.9). |
| `Mask` | Dentro do retângulo de cada plano: vermelho onde a água pode aparecer, verde onde está bloqueada (sem vidro, cabine na frente). |
| `GlassUV` | Xadrez de 10 cm nas coordenadas do plano. O verde cresce da borda inferior para a superior do plano; o vermelho tem uma rampa que se repete a cada 0,5 m na horizontal. Mostra posição, inclinação e limites do plano simulado. |
| `Height`, `Film`, `Micro` | Os mapas de água: gotas, filme e trilhas, microgotas. |
| `Depth` | A tela inteira, em metros: vermelho = profundidade da cena, verde = vidro do jogo (ambos sobre 4 m), azul = tampa de tela ou de mostrador. Painel, colunas e volante devem aparecer com vermelho escuro (perto); se aparecerem como o céu, a profundidade da cena está errada (seção 6.6). |
| `Cover` | Apesar do nome, mostra a visibilidade da água: vermelho é visível, azul é oculta. |

### 6.4 Troca de caminhão

Cada evento de configuração do caminhão (log `Truck configuration: id=...`) volta o para-brisa à geometria padrão de `[Glass]`, esquece todas as janelas (portas, teto e inferiores) e limpa a água (`Rain simulation (re)initialised (...)`). Depois de trocar de caminhão ou carregar outro save, olhe de novo para o para-brisa e para as janelas.

### 6.5 Janela abaixada

Status: COMPILADO, **não validado no jogo**.

O comportamento implementado é este. A cada quadro, o plugin amostra onde termina o vidro da janela da porta, comparando o vidro do jogo com a abertura acima dele. A água desce junto com o vidro, o que passa pela borracha da porta é removido e a chuva só cai no vidro abaixo da borda. No log: `Side window (<left window ou right window>): glass lowered (<m> m down)` ou `glass closed (...)`. Com o topo da janela fora da vista, vale o último valor medido. Vidro de teto e janelas inferiores não abrem.

No jogo, na sessão 10 (2026-10-28), com o perfil de teste em que a janela esquerda está abaixada, o log registrou `Side window (left window): glass lowered (0.34 m down)`. Isso mostra só que a detecção rodou; o comportamento da água não foi verificado.

### 6.6 Água sobre o painel, as colunas ou os retrovisores

- Com o vidro do jogo (`[Glass] UseGameGlass=true`, padrão), a água fica só nos pixels em que o vidro do caminhão é a superfície visível, a menos de 3 m do olho (profundidade ao longo da direção de visão), e no plano a que o pixel pertence. Painel, colunas e retrovisores na frente do vidro ficam de fora, porque o vidro é repetido com o teste de profundidade do jogo. Vidro de outros veículos e de prédios (a mais de 3 m) é ignorado.
- **Telas com tampa de vidro** (as telas dos retrovisores por câmera nas colunas, a navegação, o rádio, os mostradores): o jogo desenha a tampa delas com o mesmo material dos vidros, e ela aparece no buffer de vidro. Desde a versão 0.1.1, a tampa fica sem água por duas regras do composite (`shaders/composite.hlsl`, `CoverGlass` e `NearestPane`):
  - vidro com uma superfície opaca a menos de 5 cm atrás dele (a própria tela, o mostrador) só pertence a um painel se estiver a menos de 4 cm do plano dele. Assim, o vidro colado na moldura e o vidro sobre uma palheta continuam com água;
  - o vidro de uma janela plana (portas, teto, janelas inferiores) precisa estar a menos de 8 cm do plano dela (`kFlatPaneReach`). Antes eram 25 cm, e uma tela presa na coluna, ao lado da janela, passava por vidro da janela.
  - Para conferir no jogo, use a vista `GameGlass` (seção 6.3): desde a versão 0.1.2, a tampa que a primeira regra (4 cm) tira de um painel aparece em azul puro, sem vermelho; vidro que nenhum painel alcança, nem sem essa regra (por exemplo, a mais de 8 cm de uma janela plana), aparece em vermelho sem azul. Nos dois casos ele fica sem água.
- Sem o vidro do jogo naquele quadro (`UseGameGlass=false` ou buffer indisponível), só o para-brisa é desenhado, e a máscara usa a profundidade da cena e `[Glass] CabinDepth` (padrão 1,6 m; nada mais perto que isso recebe água). Essa máscara é menos precisa porque a cabine é desenhada com projeção e faixa de profundidade próprias. Medido no jogo: near de cerca de 0,094 m e faixa de viewport [0.9, 1.0] para a cabine; [0.01, 0.9] para o mundo. O próprio código registra que, assim, os retrovisores externos vistos através do vidro são tratados como se estivessem na frente dele, e essa parte do vidro fica sem água. Mantenha `UseGameGlass=true`.

- **Gotas do próprio jogo sobre os mostradores** (2026-11-04, Renault Magnum, com e sem snowymoon):
  - O Magnum tem 4 draws de gotas do jogo (o DAF XF tem 2), e um deles cai sobre a tampa dos mostradores. Com `[Glass] GameDrops=Hide`, o plugin tira esses draws.
  - Ele os reconhecia só pelo passe: alvo SNORM sobre a profundidade da cena. No log do usuário, esse reconhecimento falhou por 3 a 76 s de cada vez, começando quando a câmera dava zoom ou virava. Nessas janelas o log mostra `The game's raindrops on its glass are no longer hidden`, e a linha do limpador fica com `game 0% ... lost 100%` (as palhetas do jogo também deixam de ser lidas).
  - Revisão do mesmo dia: as janelas "no longer hidden" coincidem com `no windshield pane in view` (o motorista olhando para o lado), quando o jogo não desenha esse passe. Elas não explicam as gotas nos mostradores.
  - **Causa medida** (sessões s70 a s74, RainTest, Renault Magnum trocado por `cheat load_truck`):
    - O jogo descarta a profundidade da cena (`ID3D11DeviceContext1::DiscardView`) logo depois do passe das gotas, antes do pós-processamento. Depois disso o conteúdo é indefinido.
    - O plugin copiava a profundidade no fim do último passe sobre ela, já depois do descarte. Na sessão s72, essa cópia tinha 523 mil pixels inválidos e 1,66 milhão diferentes da profundidade no fim do passe transparente.
    - No painel do Magnum a cópia tinha 0 ou lixo (até −1,5e19). Para o composite não havia cabine ali, e a tampa de vidro dos mostradores (a 1,20 m do olho, com os mostradores 1,3 cm atrás) recebia água como se fosse para-brisa.
    - Com os efeitos do snowymoon ligados, ele copia a profundidade antes do descarte, e o plugin usa essa cópia. Por isso os defeitos apareciam sem o snowymoon, ou com ele sem efeitos.
    - A primeira explicação estava errada: ela dizia que os mostradores eram quadros desenhados sem escrita de profundidade, sobre o capô. Ela foi tirada da profundidade estragada. Os quadros com textura de tela são os retrovisores e as telas, e o jogo também os desenha no G-buffer, com escrita de profundidade.
  - **Correção** (2026-11-04): o plugin intercepta `DiscardResource`, `DiscardView` e `DiscardView1` e copia a profundidade da cena logo antes de o jogo descartá-la. O log registra uma vez `The game discards its scene depth after its last pass on it: the depth is taken right before`.
    - **VALIDADO NO JOGO** (RainTest, Magnum, com snowymoon sem efeitos na s73 e sem snowymoon na s74):
      - profundidade no cluster de 1,21 m;
      - a tampa dos mostradores fica como tampa (`CoverGlass`) e sem água;
      - a máscara de água sai do painel.
    - A palheta vista na profundidade passou a concordar mais com a palheta do jogo: desvio-padrão de 2,2 a 3,8°, contra 4,0 a 5,1° antes (s69 a s72).
    - A palheta fantasma e as piscadas relatadas sem snowymoon não foram reproduzidas depois da correção. Elas também dependiam dessa profundidade, mas ainda não houve uma sessão longa só para elas.
  - Desde 2026-11-04 (COMPILADO, não validado no jogo):
    - o formato SNORM vale também pela view do alvo;
    - os pixel shaders dos draws de gotas, aprendidos no passe reconhecido, identificam esses draws em outro passe da vista principal (sobre a profundidade da cena, com pelo menos 1/4 do tamanho da saída), na faixa de profundidade da cabine.
  - As palhetas do jogo só são lidas do passe de gotas do próprio jogo.
    - A primeira versão aceitava qualquer passe. Ela pegou um alvo 256x128 sobre outra profundidade, provavelmente o retrovisor, e leu dele as constantes como se fossem do para-brisa.
    - Resultado: uma passada fantasma girando em torno do alto do vidro, saltos da câmera do jogo de até 627 mm e 25° e piscadas.
  - Quando só os shaders reconhecem, o log registra `The game's raindrops drawn in a pass not taken for their own (...)`, com o formato, o número de alvos e a profundidade do passe.

### 6.7 A água escorrega sobre o vidro ao virar a cabeça

- A água usa sempre o FOV da câmera do jogo; a aba Vidros mostra o valor em uso (**Campo de visão**, só leitura). Até 2026-11-04, `[Glass] InteriorFov` diferente de 0 substituía esse FOV e deslocava a água. A chave agora é ignorada.
- A projeção da câmera é descoberta nos constant buffers do jogo e relida a cada 4 quadros, porque o FOV interno muda com o movimento da câmera (COMPILADO, não validado no jogo). No log: `Camera projection: vertical FOV <graus> deg, aspect ..., near ..., far ..., reversed Z, ...`. Quando muda o tipo de câmera, aparece `Projection candidates (count per scanned frame): [...]`.
- **Referência medida** (ETS2 1.61.1.9, configurações padrão): câmera principal com near de 0,2 m, reversed Z e FOV vertical de 59,84°. A cabine usa outra projeção, com near de cerca de 0,094 m (linha `Cabin glass: ... projection depth x view depth = ...`; na sessão 10, `0.0935`, com 10 a 90 % entre `0.0927` e `0.0968`). Valores muito diferentes desses, nesse ambiente, merecem ser reportados junto com essas linhas.

- **A câmera do jogo em cada quadro** (desde 2026-11-04, VALIDADO NO JOGO nas sessões s113, s118 e s119). Numa virada de cabeça, a câmera que o jogo desenha vai até 0,38 m e 16° atrás da cabeça da telemetria, e a água é corrigida para ela em cada quadro (a arquitetura, seção 11.2.1).
  - A cada 10 s, o log diz `Camera fix: <n> frames in the cabin, the game's camera live in <n> (<%>), held in <n>, none in <n>; ...`. Com a chuva do jogo ligada, o normal é 100 % ao vivo; "none" acima de alguns quadros por janela, ou leituras "past 0.6 m / 30 deg", merecem relato.
  - Sem a chuva do próprio jogo (clima seco no jogo, chuva só do plugin), não há leitura da câmera do jogo, e a água segue a cabeça da telemetria (o escorregar volta nas viradas rápidas).
- **Um quadro com outro FOV**, durante um zoom ou uma troca de caminhão, não é desenhado: `Projection: a single frame at <x> deg never drawn (the water kept <y> deg)`. Um resumo vem a cada 10 s (`Projection over 10 s: ...`).
- **Trocas de câmera** vão para o log (`Camera: <tipo> -> <tipo> (interior|not interior) ...`; 2 é a câmera interna). Desde 2026-11-14 a água volta no próprio quadro em que a câmera interna é retomada (a linha diz `the water was drawn in the cut's own frame`); a espera de 0,6 s ficou só para a troca de veículo e a primeira leitura de câmera da sessão.

### 6.8 A água parece "chapada", como um plano, e não acompanha a forma do vidro

Isto descreve o modelo atual, não um defeito de instalação (`src/simulation/glass_mapping.h`, `shaders/composite.hlsl`, `src/simulation/glass_calibration.cpp`).

- Cada vidro simulado (para-brisa, janelas das portas, vidro de teto, janelas inferiores das portas) é um **plano retangular**. Gotas, filme e trilhas vivem nas coordenadas desse plano.
- Na composição, cada pixel da tela é levado ao plano por uma homografia, isto é, ao ponto onde o raio de visão cruza o plano. O buffer de vidro do jogo decide apenas **onde** a água pode aparecer (o contorno real de cada vidro) e **a qual plano** cada pixel de vidro pertence: o mais próximo, até 0,25 m, entre os planos que o raio de visão cruza a menos de 0,3 m desse vidro (`NearestPane`). Um plano visto de lado não recebe o vidro curvo de uma coluna: esse vidro vai para o para-brisa.
- Por isso, a água não acompanha a curvatura do vidro real. Nas partes curvas, como os cantos do para-brisa junto às colunas A, ela é desenhada no plano escolhido; vidro que não cumpre essas distâncias para nenhum plano fica sem água. Nenhuma opção de configuração muda esse modelo. Não há validação no jogo registrada para esses cantos curvos.

Situações que **são** defeito e têm causa verificável:

- **Um retângulo de água que passa do contorno do vidro** (por cima do painel, das colunas ou do teto): o vidro do jogo não foi usado naquele quadro. Confira `[Glass] UseGameGlass=true`. Na aba Debug, `Scene depth:` deve mostrar tamanho, near e far, e não `no depth this frame` nem `projection unknown`. A vista `GameGlass` toda preta confirma que o buffer de vidro não está disponível.
- **"A água dá uns flicks / um zoom rápido com o caminhão andando"** (relato de 2026-11-16, `g_cam_fov_speed` ligado: o jogo abre o campo de visão com a velocidade). A causa era a leitura do campo de visão pegando por quadros outra vista ou ficando parada numa frenagem. Desde a build de 16/11 a leitura é julgada pelo campo de visão do próprio desenho de gotas do jogo (a arquitetura 27.5). No log: `Field of view against the game's raindrop draw over 10 s: ... the water's off by over 0.5 % in N ... leaps the game's did not make M; readings of the scan refused R (X replaced, the check on ...)`. Com a correção agindo, N e M ficam perto de 0 e R conta as leituras trocadas. `the check not armed yet` por muito tempo, ou `Field of view: the game's raindrop draw disagreed with the scan in ... frames ... no longer replaced`, indicam um caso novo: pedir o log. O jogador não precisa mudar nada.
- **"O vidro muda de posição rapidamente e corrige"** (relato de 2026-11-17, Scania Touring, build `558F68D6210A53DA`). Duas causas no log, corrigidas na build seguinte (a arquitetura 27.5 e 25.2):
  - `FOV trace (...)` com um quadro de veredito `z` sem o jogador ter dado zoom, e a linha de 10 s `Field of view against ...` com `over 2 % in N` e `leaps the game's did not make M` acima de 0 andando: leituras de outra vista tomadas por início de zoom;
  - `The game's own camera (cabin draws): the water placed by it in X of Y frames` com X = Y - 3 cada vez que o número de malhas do interior sobe 3: quadros sem câmera exata. Nas builds novas a linha diz `(N more by its last reading held)` e `Camera fix: ... none in 0`. `none` acima de 0 indica quadros que ficaram na câmera modelada (o mapa segurado velho ou mudando rápido demais): pedir o log.
- **"As gotas tremem ao girar a câmera / ficam borradas andando"**, com DLSS, XeSS ou FSR (relato de 2026-11-17, snowymoon com SnowyDLSS5). A água entrava na imagem que o upscaler temporal amplia, e ele a misturava com os quadros anteriores pelos vetores de movimento da cena. Desde a build `09A11E18DA6380D4`, com o módulo do upscaler carregado no jogo, a água entra depois dele (a arquitetura 5.5). No log, a linha `A temporal upscaler is in the game (nvngx_dlss.dll): the water goes in after it ...` deve aparecer, e a linha `Frame structure in ...` deve contar os quadros em `before the HUD's first draw`, não em `separate final pass`. Se a linha não aparecer com um upscaler ligado, o módulo dele tem outro nome: pedir o log, cujas linhas `Module (...)` e `Loaded module:` listam os módulos. O jogador não precisa mudar nada.
- **`Water not drawn: ...`** (aviso do log): desde a build de 16/11/2026 (depois de `DB0BB9989B043782`), ele diz a causa: `no scene depth for N attempts in a row` (falta o depth da cena) ou `the camera's projection unknown for N attempts in a row` (falta a projeção). A contagem é por tentativa de desenho, cerca de duas por quadro enquanto a água cai para o Present. As builds anteriores diziam `no scene depth for N frames` nos dois casos; a causa estava no parêntese (`projection unknown` ou `no depth this frame`).
- **`Scene depth: projection unknown`** ou **`no depth this frame`**: o plugin ainda não achou a projeção da câmera (o log não tem `Camera projection:`) ou não capturou a profundidade da cena naquele quadro. Sem ela, nada separa o vidro do que está na frente dele (volante, painel, colunas). Por isso, desde a versão 0.1.1, a água não é desenhada nesses quadros e volta com uma transição suave quando a profundidade reaparece. Antes, a água cobria o retângulo inteiro do para-brisa, por cima do volante e do painel. Os primeiros quadros depois de um carregamento ou de uma mudança de resolução nunca têm profundidade (o plugin espera 30 quadros estáveis para escolhê-la), e isso não é registrado. Uma sequência de 120 quadros seguidos sem profundidade registra `Water not drawn: no scene depth for <n> frames in a row (...)`, repetido a cada 3600 quadros da mesma sequência. Se a profundidade da cena não for identificada por 600 quadros, o log também lista os depth buffers do quadro em `No scene depth identified for <n> frames (...)`: tamanho, formato, amostras (`x4` é MSAA, que o plugin não suporta), draws e se o buffer foi ligado com um alvo de cor do mesmo tamanho. Mande essas duas linhas ao relatar o problema.
- **`Windshield: default ...` ou `depth opening ...`** em vez de `game glass ...`: o plano do para-brisa ainda não foi ajustado ao vidro do jogo. Olhe para o para-brisa (seção 6.1).

### 6.9 Limpadores

**Há dois limpadores diferentes.**

- As palhetas que aparecem na tela são do jogo (o modelo 3D do caminhão).
- A água é removida pelo limpador do plugin (`src/simulation/wiper_model.*`): duas palhetas em tandem com posição genérica (`DefaultTandemLayout`, ajustada à largura e à altura do para-brisa medido) e temporização própria. Esse modelo não segue as palhetas do jogo: posição, alcance e fase podem não coincidir com o que se vê na tela. Por isso, a água pode sumir onde a palheta do jogo não passou, ou ficar onde ela passou. Com **Debug Mode** e **Show vectors** ligados, o diagrama do para-brisa desenha as palhetas do plugin em cinza; a vista `Contact` mostra as do jogo.
- **Em andamento:** seguir as palhetas do jogo. O módulo `src/simulation/wiper_tracking.*` acha as faixas das palhetas em cada quadro (RANSAC) e calcula, ao longo de uma varredura, o pivô, o alcance e o curso de cada braço. Status: TESTADO pelos 3 testes de `tests/test_wiper_tracking.cpp`; ainda não ligado à simulação. Até isso ser concluído, vale a diferença descrita acima.

**De onde vem o modo do limpador** (aba **Wipers**; `[Wipers] Source`):

- `Telemetry` (padrão): o modo lido na memória do jogo (desligado, intermitente, lento, rápido, mais rápido). Se a leitura não estiver disponível, vale o sinal liga/desliga da telemetria, com a velocidade de `[Wipers] Speed` (padrão `Slow`).
- `Manual`: sempre ligado, na velocidade de `Speed`. `Off`: nunca.
- A aba Wipers mostra `Telemetry wipers: <on|off>   game wiper mode: <n>`; a aba Debug mostra `Wiper: <modo> (sweep <n>%)` enquanto as palhetas do plugin se movem.
- O limpador do plugin não consulta o motor: ele segue só o modo lido (ou a telemetria).

**As palhetas do jogo não se mexem nos testes: o motor precisa estar ligado.** Medido no ETS2 1.61.1.9: as palhetas do jogo só se movem com o motor ligado. Ligue o motor antes de testar os limpadores. No perfil de teste RainTest, a tecla E liga o motor e as teclas I e K sobem e descem o modo do limpador; em outro perfil, use as teclas configuradas nele. Como o limpador do plugin não consulta o motor, a água pode ser varrida com as palhetas do jogo paradas.

**Ver as palhetas do jogo:** vista `Contact` (seção 6.3). Na sessão 11 (2026-10-28), com o motor ligado, as duas palhetas do jogo apareceram como faixas radiais limpas. A vista precisa do vidro do jogo (`UseGameGlass=true`) e da profundidade da cena; sem eles, a tela inteira fica escurecida.

**Como a palheta do plugin age sobre a água** (desde `7e7e645`; COMPILADO, não validado no jogo):

- toda gota que a palheta varre é carregada logo à frente dela (3 mm além do raio de contato da gota), na velocidade da palheta; nenhuma passa pela borracha;
- as gotas carregadas (flag `kDropCarried`) recolhem a película do caminho e formam a onda de proa; não se dividem nem soltam gotículas até serem soltas no fim do curso, onde ficam como uma fileira de gotas grandes que depois escorre;
- atrás da palheta fica só a película residual, de 0,3 + 1,2 × `Residue` µm pelo código (`[Wipers] Residue`, aba Wipers, **Blade residue**, padrão 0,5).

Na versão anterior a `7e7e645`, uma parte das gotas varridas ficava para trás como resíduo (probabilidade de 6 % × `Residue`, com 12 % do volume). Se gotas atravessam a palheta do plugin, confira se a DLL é anterior a essa versão (a primeira linha do log mostra `built <data> <hora>`).

**Um rastro, como se a palheta tivesse passado, com o limpador desligado** (corrigido de novo em 2026-11-05; VALIDADO NO JOGO na sessão s122: nenhuma palheta em movimento e nenhuma gota arrastada em 2649 a 3464 leituras por fase, três caminhões; a arquitetura, seção 14.7):

- **Sinal:** com o limpador do jogo desligado (motor ligado ou não), ao mover a câmera, uma parte do para-brisa fica limpa de repente, no formato da varredura de uma palheta.
- **Causa, até a DLL de 2026-11-04:** com as palhetas lidas do próprio jogo, a escolha de quem limpa ficava nas palhetas do jogo mesmo com o limpador desligado. Nos quadros em que o jogo não forneceu a palheta, valia o rastreador pela profundidade, que toma a moldura e as colunas deslocadas pelo giro da cabeça por uma palheta passando.
- **Como conferir na DLL nova:**
  - com o limpador desligado, o status do harness e a aba Debug mostram `off - model, ...`, não `off - game's blades (read)`;
  - a cada 10 s, o log diz `Wipers off: <n> frames simulated, no blade moving, no drop carried in <r> GPU readings`;
  - o report tem a linha `wipers off (since start): <n> frames, a blade moving in <m>, drops carried in <k> of <r> GPU readings`, e o status do harness tem `wiperOff` com os mesmos números. `m` e `k` têm de ser 0.
- Se o log avisar `Wipers off: ... a blade wiped with the wipers off`, guarde o log e o report (seção 2) e mande os dois.

### 6.10 Condensação sobre itens do painel ou em tracinhos na moldura de uma janela aberta

Dois defeitos corrigidos em 14/11/2026 (build `74B411F5AF48C611` em diante; TESTADO NO JOGO no ETS2 em quatro veículos, sessão e313, não nos caminhões do ATS; o visual não foi julgado pelo usuário):

- **Manchas do véu sobre o microfone, as tampas ou um poste junto do para-brisa** quando a palheta passa por trás deles, ou com ela parada. A regra que cobre com o véu uma palheta à frente do vidro do jogo confundia esses itens com ela. Agora o plugin aprende, no espaço do vidro, o que fica parado encostado no para-brisa enquanto nenhuma palheta está por perto, e nunca põe véu nisso (a arquitetura seção 25.6). Um item colado na linha da palheta parada só é aprendido depois da primeira passada; antes disso vale um teste de forma (o item cruza a linha da lâmina, não corre ao longo dela).
- **Tracinhos cinza dentro da borracha, ao lado da abertura de uma janela aberta.** O jogo deixa uma tirinha de vidro de poucos milímetros esticada ao longo da moldura; ela recebia água e condensação. Agora um filete de vidro com moldura ou abertura a 12 mm dos dois lados não é janela (seção 25.10).

Para conferir num veículo: ligue a condensação (painel, aba Clima), `override perfmask 4` no harness de testes e a vista de depuração `Fog`: no para-brisa, o que não é vidro aparece em vermelho forte onde o mapa tem um item da cabine e com verde onde foi coberto como palheta. `override perfmask 2048` e `override perfmask 32768` desligam cada regra para comparar. Se o defeito aparecer num veículo, mande a foto com o nome dele e o log da sessão.

### 6.11 Palheta longe da água, água que fica para trás, cortes na condensação da janela, microgotas depois de abrir e fechar o vidro

Corrigidos em 14/11/2026 à noite (build `B4ADE59A7DED5844` em diante; TESTADO NO JOGO no ETS2 em seis cargas de veículo, sessão e314; a arquitetura seção 25.11). O que olhar no log se voltar a acontecer:

- **Palheta longe da faixa limpa, ou água deixada para trás.** A faixa limpa segue a lâmina do próprio jogo, mas passa por um braço (pivô e raios). Um braço guardado para outra cabine do mesmo caminhão ficava de 16 a 28 cm fora. Agora ele é conferido a cada leitura e descartado: `Wiper arms from the store: the game's own blade <n> lies <mm> mm off where arm <n> puts it ... dropped`. Sem braço, o primeiro sai dos primeiros 2 a 3° de movimento: `Wiper arms fitted to the game's own blades (<n> arms, from the first degrees of their stroke): blade 1: two poses <graus> deg apart ...`. Na linha periódica `The engine's own wiper blades ...` os números a olhar são `the arms fed by them in <n> frames` (igual ao número de leituras) e, no status do harness, `engineBlades.offReads` (tem de ficar em 0).
- **O para-brisa "volta a ser medido" no meio do passeio**: a linha `Windshield: the engine's pane holds <a> of <b> cells ... within 10 cm of it ... the pane is not where this vehicle's glass is`. Só deve aparecer num veículo cujo painel de gotas está a mais de 10 cm do vidro (um mod). Num caminhão do jogo, mande o log.
- **Água remapeada ao trocar de veículo** (`Water remapped (windshield): pane origin moved <mm> mm` com centenas ou milhares de mm logo antes de `Truck configuration`): era o painel do veículo novo posto a partir do olho do anterior. Não deve mais aparecer; se a telemetria nunca mandar a configuração, o log diz `The engine's glass panes changed <s> s ago and the telemetry told no other vehicle`.
- **Faixa sem condensação nem chuva junto à moldura do vidro da porta**: a máscara do jogo termina antes do vidro. A orla coberta agora vai a 3,2 cm. Para comparar: `override perfmask 16384` (regra antiga) e `override perfmask 4` com a vista `Fog` (vermelho: o que o painel cobre; azul sem vermelho: vidro do painel sem cobertura).
- **Remendo torto num vidro de passageiro de ônibus** (vista `GlassUV`): uma janela de leito ou inferior medida sobre vidro que já tem painel da engine. Agora fica de fora, com a linha `Window (<nome>): its measured rectangle ... lies on glass the engine's own panes hold ... not run`.
- **Microgotas e gotas que voltam com o vidro depois de abrir e fechar**: o que entra na porta é limpo (`seal.hlsl`). A linha `Side window (...): glass closed (...); the water of the glass in the door taken off in <n> frame(s)` diz quantas vezes o passe rodou; `override sealwater 0` desliga para comparar.
- **Espelho "sem condensação"**: o véu sempre cobriu o espelho; o que mudou é que o que fica longe do vidro agora aparece desfocado através dele (`override perfmask 65536` mostra a imagem nítida de antes).

### 6.12 O vidro demora a ter água depois de carregar o veículo, ou "fica sem chuva e tem que carregar"

Medido em 15/11/2026 (build `9F1C6972A3730BCB`; a arquitetura seções 25.20 e 25.23). Há três casos, e o log diz qual é:

- **Modo normal: o plugin pega os vidros direto da engine (lê os objetos de vidro do jogo na memória).** Para-brisa e janelas das portas ficam postos 0,1 a 0,2 s depois de `Truck configuration`: `Windshield: the engine's own pane #<n> is its pane for good` e `Side window (...): by the engine's own pane #<n>`. O que ainda se vê nesse modo: a água começa do zero a cada veículo carregado e leva alguns segundos de chuva para encher; e, em caminhões cujo vidro passa do retângulo do jogo, cerca de 20 s depois a área simulada cresce uma vez e a água é recolocada (`Windshield of '...': its glass goes on past its pane's rectangle ...` seguida de `Water remapped (windshield)`).
- **Versão do jogo que o leitor não conhece.** Aí a leitura da engine não vale e o plugin se vira pelos desenhos de gotas do jogo: `Windshield: the pane of the game's own raindrop draws is its pane for good` (2 a 4 s; até 13 s se o veículo anterior tinha um painel do mesmo tamanho). As outras janelas são medidas aos poucos pelas vistas e podem levar 15 s ou mais sem água. Se essa linha aparecer na sua versão do jogo, mande o log: é sinal de que o leitor precisa ser atualizado para ela.
- **Passo de teste com a leitura desligada de propósito** (`override enginepanes 0`, o interruptor "Sem ler a memória do jogo" da janela de testes): é o caso anterior, provocado. A tela mostra o rótulo do teste e o log tem `Test window: the engine's glass objects are NOT read ...`.

## 7. Desempenho

### 7.1 Números medidos

| Medição | Resultado | Status |
|---|---|---|
| `rain_lab` offline (jogo fechado), cenário `parked`, 1080p, Ultra, só o para-brisa | GPU: simulação 0,176 ms (média), composição 0,110 ms, total 0,286 ms (média). CPU: 0,030 ms por quadro. | TESTADO |
| No jogo, para-brisa e duas janelas das portas, 6 capturas olhando para a frente, para a esquerda e para a direita | GPU total de 0,52 a 0,59 ms (simulação de 0,37 a 0,40 ms, composição de 0,13 a 0,20 ms). CPU do plugin de 0,17 a 0,20 ms por quadro. Jogo entre 107 e 160 FPS, conforme a vista. | VALIDADO NO JOGO |
| No jogo, sessão 9 (2026-10-28): 19 capturas com chuva forçada pelo test harness (parado, 20 a 130 km/h, frenagem, aceleração, curva, vento lateral, túnel, fim da chuva, limpadores, chuva extrema, noite, câmera externa) | GPU de 0,396 a 0,750 ms. CPU do plugin de 0,107 a 0,667 ms por quadro. Jogo entre 162 e 199 FPS. | VALIDADO NO JOGO |
| No jogo, sessões 10 e 11 (2026-10-28), código de seis vidros (no DAF XF, só para-brisa e janelas das portas ativos), 8 capturas | GPU de 0,376 a 0,525 ms. Jogo entre 128 e 208 FPS. CPU do plugin não registrada. | VALIDADO NO JOGO |

Todas as medições foram feitas com RTX 5070, 1920x1080 e `Quality=Ultra`. Não há medição do FPS sem o plugin na mesma cena, então o impacto em FPS não foi medido diretamente. Também não há medições em outras qualidades, resoluções ou placas, nem com vidro de teto ou janelas inferiores ativos.

### 7.2 Onde ler os números

- Aba **Debug**: `FPS ... plugin CPU ... ms   GPU sim ... / composite ... / total ... ms`.
- Com **Debug Mode** e **Show statistics HUD** ligados, uma janela no canto superior esquerdo mostra `RealisticRain <fps> fps  CPU <ms> ms  GPU <ms> ms` com o painel fechado.
- O que entra em cada número, pelo código:
  - `GPU`: carimbos de tempo da GPU em torno da simulação e da composição, suavizados. O replay dos draws de vidro, a calibração e a sonda de cobertura ficam de fora.
  - `plugin CPU`: o tempo do plugin no `Present` (simulação e interface), suavizado. A composição antes da HUD e o replay dos draws de vidro acontecem dentro das chamadas do jogo e não entram nesse número.

### 7.3 O que ajustar

- **`Quality`** (aba Visual; `[Visual] Quality`): `Low`, `Medium`, `High`, `Ultra` (padrão) ou `Experimental`. A capacidade do para-brisa no código é de 8192, 16384, 32768, 65536 e 131072 gotas, respectivamente. Cada janela das portas usa metade (mínimo de 4096) e o vidro de teto e cada janela inferior usam um quarto (mínimo de 2048), com mapas menores. Trocar a qualidade recria a simulação, e a água recomeça do zero. Só `Ultra` foi medida.
- **`DynamicQuality`** e **`GpuBudgetMs`** (aba Visual, **Dynamic Quality** e **GPU budget**; padrão desligado e 1,0 ms). Status: COMPILADO, não validado no jogo. Pela regra do código:
  - desce um nível depois de 5 s acima de 120% do orçamento;
  - sobe um nível depois de 60 s abaixo de 60% do orçamento;
  - nunca passa da `Quality` escolhida e só avalia com a água visível;
  - cada troca recria a simulação e gera `Dynamic quality: GPU <ms> ms for a <ms> ms budget -> quality <nível>`.
- **`SideWindows`** (aba Glass, **Side windows**): desligar tira as duas janelas das portas da simulação e da composição. O ganho no jogo não foi medido. O único número só com o para-brisa é o do `rain_lab`, que não é diretamente comparável com o jogo.
- **`OtherWindows`** (aba Glass, **Roof and lower windows**; padrão ligado): teto e janelas inferiores só são simulados depois de medidos, num caminhão que os tenha. O custo não foi medido. Os recursos de GPU desses vidros são criados mesmo com a opção desligada.
- Para jogar, deixe desligados **Debug Mode**, `[Debug] FrameDiagnostics` e `[Debug] TestHarness`, e mantenha `LogLevel` em `INFO`. O custo desses itens não foi medido; eles só servem para diagnóstico.
- `Enabled=false` para a simulação e o desenho, mas os hooks continuam instalados. Para comparar o jogo com e sem o plugin, o teste limpo é tirar a DLL da pasta `plugins`.

### 7.4 Quedas de FPS em placas de 4 GB

- **Caso registrado** (2026-11-04, versão 0.1.2): um tester com GTX 1650 de 4 GB, back buffer 1366x768 e cena renderizada a 2056x1536.
  - Na tempestade, com os limpadores do jogo ligados, ficou em 64 fps com `High`. Com `Ultra`, caiu para 44 a 49 fps.
  - Com `Ultra` e os limpadores parados, ficou em 63,6 fps.
  - Parado no mesmo lugar, o FPS descia devagar de cerca de 58 para 40 em 3 a 5 minutos e depois voltava.
- No `rain_lab`, com essa resolução e o cfg dele, o `Ultra` custou só 0,1 ms de GPU a mais que o `High`. A causa no jogo não está medida; a suspeita é a memória de vídeo esgotada.
- **O que olhar no log:**
  - `Video memory over budget: ...`: o jogo passou do orçamento de memória de vídeo. Baixe a `Quality`, ou a textura e a escala de resolução do jogo.
  - `Performance: ...` (a primeira aos 20 s, depois uma por minuto): FPS, o custo de GPU e CPU do plugin e a memória de vídeo. Compare as linhas com `High` e com `Ultra` na mesma cena.
  - `Frame hitch: ...`: um quadro travado e quanto o plugin gastou nele.

### 7.5 FPS que despenca assim que o plugin carrega (placas AMD)

- **Caso registrado** (2026-11-12, build 0.2.1 de 11/11 17:53): Radeon RX 9070 XT, Ryzen 9 3900X, 3440x1440, `Ultra`, ETS2 1.62.2.1 sem TruckersMP nem ReShade. O jogador relatou: "assim que clico OK no pedido do SDK, o fps cai de 120 para 25-29, com micro travamentos".
- **O que os três logs dele mostram:**
  - sessões de 5 a 18 s, todas nos menus (`Camera: -1 -> 14 (not interior)`, sem caminhão);
  - a projeção da câmera nunca foi achada (`Projection not found; candidate rejected (aspect 2.3889)`);
  - nenhuma linha de tempo: a `Performance` saía só a cada minuto.
- **O custo nesse estado, pelo código:** sem projeção conhecida, o plugin copiava a cada 4 quadros o envio inteiro de 2 MB das constantes mapeadas do jogo. Essa memória é write-combined nas placas AMD (a arquitetura 12.1), e a cópia acontecia dentro do `Unmap` do jogo. A correção de 11/11 só valia depois de achada a projeção.
- **Desde 2026-11-12:**
  - nada das constantes do jogo é lido enquanto a câmera do jogo é conhecida e não é a interna: menus, telas de carregamento e câmeras de fora. A água só aparece na câmera interna. O log diz uma vez `Constants: the game's camera is not the interior one (14): its constants are not read until the cab view`;
  - com a câmera na cabine e nenhuma projeção achada em 150 varreduras, as varreduras passam a vir a cada 16 quadros (`Projection: none found in 150 scanned frames ...`).
- **Diagnóstico novo no log:**
  - a primeira linha `Performance` sai aos 20 s, também sem água desenhada (`water drawn: n/a`);
  - `Constants: the first N KB of the game's mapped constants read in X ms (Y MB/s)` sai uma vez, logo depois do primeiro megabyte lido;
  - `Slow plugin frame` passa a somar a leitura das constantes (`reading the game's mapped constants X`).
- **O que pedir a quem relatar isso:**
  - um log de 2 a 3 minutos com parte dentro da cabine;
  - um A/B no mesmo lugar trocando, com o jogo aberto, `Enabled=false`, depois `RainSimulation=false`, depois `Quality=Low`;
  - se o Smart Access Memory (Resizable BAR) está ligado.
- **Status:** VALIDADO NO JOGO no PC de desenvolvimento (RTX 5070, ETS2, 1920x1080). Builds `F912E83AE3BE142D` (sessão s176a) e `627E86BB2B303958` (s176c); os testes unitários passam.
  - Menu: depois de `Camera: -1 -> 14`, nada é lido por cerca de 10 s.
  - Entrada na cabine: a leitura volta no mesmo quadro de `Camera: 14 -> 2 (interior)`, e a projeção é achada 0,5 s depois.
  - Na cabine: 20 a 23 KB por quadro, de 0,008 a 0,010 ms. Os seis zooms passam (61,64° → 29,35°).
  - Câmera de para-choque (tecla 6 no RainTest): a leitura vai a 0,0000 ms. De volta à cabine, ela retorna em menos de 0,4 s, com o mesmo campo de visão (59,84°) e a água desenhada (`camout`: 5 de 5 PASS).
  - Primeira linha `Performance` aos 20 s. Velocidade de leitura neste PC: 5429 a 6671 MB/s.
  - **Não validado em placa AMD:** só com o log do jogador se sabe quanto do fps volta. Na velocidade medida no outro PC AMD (~330 MB/s), a cópia antiga custaria cerca de 7 ms a cada 4 quadros, o que não explica sozinho os 25-29 fps. Também não foi rodado no ATS nem no ETS2 1.61.

### 7.6 Leitura das constantes muito lenta (cópia-sombra)

- **Caso registrado** (2026-11-12, build 0.2.1): RX 6700 XT, Ryzen 5 1600X, 1080p (cena em 1920x2160), ReShade 6.8 com DBM Deep Light.
  - De 22 a 32 fps.
  - `the game's constants read in 2.9` a `14.6 ms` por quadro, `copied at 15 MB/s`.
  - Cerca de 1,4 engasgo por segundo, que são as varreduras de ~1 MB a cada 16 quadros.
  - O resto do plugin pesava pouco: hooks ~0,9 ms, CPU no Present 0,5 a 0,8 ms, GPU 1,5 a 2,7 ms.
- **Desde 2026-11-12:** abaixo de 200 MB/s medidos, o plugin liga a cópia-sombra. O log diz `Constants shadow on: the game's mapped constants read at N MB/s ...`. O jogo passa a escrever as constantes numa cópia em memória comum, o plugin lê dali, e as páginas escritas vão para o buffer do jogo a cada `Unmap` (a arquitetura 12.1). Em PCs onde essa memória é rápida (aqui, cerca de 6 GB/s) nada muda.
- **No log:**
  - a linha `Performance` mostra `shadow: N maps, X KB copied to the game's buffers in Y ms a frame`;
  - se um `Unmap` escapar dos hooks, `Constants shadow: a constant buffer of the game's was unmapped without the hooks seeing it ...` aparece e a cópia-sombra desliga até o fim da sessão.
- **Para comparar:** um arquivo vazio `RealisticRainPlugin.hooktest_noshadow` ao lado da DLL impede a cópia-sombra; `RealisticRainPlugin.hooktest_shadow` liga desde o início.
- **Status:** VALIDADO NO JOGO no PC de desenvolvimento com a chave `hooktest_shadow` (sessão s176d).
  - 1578 KB copiados por quadro em 0,119 ms.
  - A cena do jogo intacta e os seis zooms passam.
  - Detalhes em a arquitetura 12.1.
  - Ainda não rodou num PC AMD de leitura lenta: o ganho de fps lá só se vê no log do jogador.

## 8. Fechamento inesperado, travamento ou congelamento

### 8.1 Proteção contra falhas

Parte do código do plugin passa por um guarda de exceções estruturadas (`GuardedInvoke` em `src/utils/seh.h`): o tratamento do `Present` e do `ResizeBuffers`, o `RainSystem::OnPresent`, os dois eventos de meio de quadro da chuva (captura da profundidade e composição antes da HUD), a inicialização e o desligamento chamados pelo SDK, as leituras da memória do jogo, o executor do console e a thread de varredura da memória. Uma exceção nesses pontos, como `0xc0000005` (violação de acesso) ou `0xe06d7363` (exceção C++), é capturada e registrada, e o jogo continua.

**Sem guarda:** os callbacks por chamada do contexto Direct3D 11 (acompanhamento da estrutura do quadro, replay dos draws de vidro, varredura dos constant buffers em `Map`/`Unmap`), a WndProc e os hooks de DirectInput, `SetCursorPos` e `ClipCursor`. Uma exceção nesses pontos não é capturada pelo plugin.

| Mensagem | Consequência |
|---|---|
| `Exception 0x........ during initialisation; plugin disabled` | O plugin inteiro fica desligado nesta sessão. |
| `Exception 0x........ in the rain renderer; rain disabled for this session` | A água é desligada. |
| `Exception 0x........ in the rain renderer (depth capture); rain disabled for this session` ou `(before-HUD composite)` | A água é desligada. |
| `Exception 0x........ in Present handler (caught; the failing subsystem will disable itself)` | Exceção capturada no tratamento do `Present`. A linha se repete no máximo uma vez a cada 10 s. |
| `Exception 0x........ in ResizeBuffers handler` | Exceção capturada durante uma mudança de resolução. |
| `Console command '...' raised exception 0x........; console bridge disabled` | O envio de comandos de console (controle de clima) é desligado. |

Depois de `rain disabled for this session`, o painel continua abrindo e a aba Debug mostra `Last error: Rain renderer fault; rain disabled`. A água só volta reiniciando o jogo.

A proteção **não** cobre travamentos (o jogo parar de responder sem exceção) nem falhas fora do código do plugin (no jogo, no driver de vídeo ou em outros mods). Para travamentos existe o watchdog, que apenas registra onde a thread está parada; ele não destrava nada.

### 8.2 Watchdog de travamento

Uma thread do plugin acompanha os quadros apresentados pelo jogo (`src/debug/hang_watchdog.cpp`). Se nenhum quadro for apresentado por 3 s, ela amostra a pilha provável da thread de renderização a cada 4 s, com no máximo 24 amostras por parada, e grava em `INFO`:

```
Render thread has not presented for <s> s (<n> hooked D3D11 calls since the last sample, constant scan <on|off>); stack: <módulo>+0x<offset> < <módulo>+0x<offset> < ...
```

Na segunda amostra de cada parada, grava também a pilha de cada outra thread do processo:

```
  thread <id> '<nome>': <módulo>+0x<offset> < ...
```

Como ler essas linhas:

- A pilha é heurística: o endereço atual seguido de endereços de retorno achados no topo da pilha. Pode conter quadros antigos.
- `RealisticRainPlugin.dll+...` no topo da pilha da thread de renderização, em amostras seguidas, aponta para o plugin: reporte.
- Topo em `eurotrucks2.exe`, no driver de vídeo ou em outra DLL aponta para fora do plugin.
- `<n> hooked D3D11 calls since the last sample` conta as chamadas de Direct3D 11 interceptadas desde a amostra anterior. Maior que zero indica que ainda há chamadas de Direct3D 11 acontecendo.
- Paradas longas também acontecem sem erro nenhum, por exemplo na saída do jogo (seção 9). Nesse caso, as linhas são diagnóstico, não erro.
- O watchdog só aparece no log com `LogLevel` em `INFO` ou mais detalhado.

### 8.3 Como reportar

1. Deixe `LogLevel` em `DEBUG` (ou pelo menos `INFO`) e reproduza o problema.
2. Feche o jogo e, **antes de abri-lo de novo**, copie `RealisticRainPlugin.log`, `RealisticRainPlugin.log.old` e `RealisticRainPlugin.cfg` (seção 1). Se o jogo já foi reaberto, o log da sessão com problema está no `.old`.
3. Inclua o `game.log.txt` do jogo (`Documentos\Euro Truck Simulator 2\`). Nele, as mensagens do plugin começam com `[RealisticRain]`.
4. O começo do log já traz versões e ambiente: versão do plugin e data de compilação (`RealisticRain plugin ... (built ...) starting`), versão do jogo (`Game executable: ... (file version ...)`), módulos carregados (`Loaded module: ...`), placa (`GPU: ...`) e swapchain (`Game swapchain: ...`). Diga também quais mods e overlays estão instalados.
5. Descreva a situação: caminhão (aba Debug, `Truck: <id>`), câmera, para onde estava olhando, clima, se o motor estava ligado, se o jogo estava pausado e o que tinha acabado de mudar.
6. Para água no lugar errado: capturas de tela com **Debug Mode** ligado nas vistas `GameGlass` e `Mask` (seção 6.3) e as linhas `Windshield:`, `Scene depth:`, `Camera:` e `injection:` da aba Debug. Para limpadores: uma captura na vista `Contact` com o motor e o limpador ligados, e a linha `Wiper:` da aba Debug.
7. Para água por cima da HUD, sem composição antes da HUD ou para o céu preto: a estrutura de dois quadros, gravada em `RealisticRainPlugin.frames.txt` ao lado da DLL. Gere-a em **Debug > Capture frame structure (2 frames)** ou com `[Debug] FrameDiagnostics=true`, que grava uma vez por sessão depois de 600 quadros (`Frame diagnostics: writing the render-pass structure of two frames to RealisticRainPlugin.frames.txt`).
8. Para congelamentos: as linhas `Render thread has not presented ...` e `thread ...` do watchdog (seção 8.2).
9. Avançado, para problemas de calibração: com `[Debug] TestHarness=true`, a linha `dump_calib <nome>` em `RealisticRainPlugin.commands` grava a última grade de calibração em `RealisticRainCaptures\<nome>.txt`. O comando `rain_lab --calib <arquivo>` reprocessa essa grade fora do jogo. Desligue o `TestHarness` em seguida: com ele ligado, o plugin executa os comandos que encontrar nesse arquivo, inclusive comandos de console do jogo (`console <linha>`).
   - Limitação conhecida no commit `7e7e645`: `--calib` mede só as janelas das portas (esquerda e direita), e a lista de planos usa uma tabela de 4 nomes para 5 tipos de plano (`kinds[]` em `tools/rain_lab/main.cpp`). Um plano de teto sai rotulado `other`, e um plano do tipo "outro" lê além do fim da tabela. A listagem das seis posições está em andamento e ainda não faz parte do commit.

### 8.4 `ResizeBuffers failed (0x887a0001)`

O jogo chama `ResizeBuffers` quando a janela muda de tamanho ou de modo (por exemplo, ao alternar com Alt+Tab). O código
`0x887a0001` é `DXGI_ERROR_INVALID_CALL`: alguém ainda segurava uma referência à imagem da tela (o back buffer). Até a
versão de 29/10/2026 22:10, o rastreador de quadros do plugin podia segurar o alvo do último passe do jogo depois que o
jogo o desligava com `ClearState`; isso aparece duas vezes no log da sessão de 29/10 (21:33 e 21:58). Agora o plugin solta
essa referência antes de cada `ResizeBuffers` e registra:

```
Resize: the frame tracker's reference to the back buffer was dropped     (quando segurava)
Swap chain resized                                                        (quando o jogo conseguiu redimensionar)
```

Status: IMPLEMENTADO, COMPILADO. O mecanismo foi reproduzido fora do jogo (um swap chain real, flip e blt: a referência
mantida após `ClearState` faz o `ResizeBuffers` falhar com `0x887a0001`; solta, ele funciona). Ainda não foi visto no
jogo que esta era a causa dos dois avisos. Se `ResizeBuffers failed` continuar aparecendo, reporte o log (seção 8.3).

### 8.5 O jogo fecha ao abrir, com OptiScaler (e RivaTuner)

**Sintoma** (log de um jogador com a 0.2.1, 2026-11-16; reproduzido aqui em 2026-11-17 com o OptiScaler 0.9.5 como
`winmm.dll`): o log do plugin para logo depois de `Truck configuration: id=''`, antes de `Game swapchain`, e o
`game.crash.txt` mostra `ACCESS_VIOLATION` no `dxgi.dll` do Windows, chamado por `CreateDXGIFactory2+66AB` (o invólucro
de swap chain do OptiScaler), pelo overlay da Steam e pelo `RTSSHooks64.dll` (RivaTuner).

**Causa:** qualquer dispositivo Direct3D 11 temporário criado dentro do jogo depois da partida. O plugin criava dois (para
achar o `Present` e o `CreatePixelShader`); o plugin de DLSS do SnowyMoon (`plugins\0SnowyDLSS5.dll`) cria um também, e com
o OptiScaler ele derruba o jogo **sozinho, sem o nosso plugin**. Além disso, alguns segundos depois o RivaTuner regrava o
início do `Present`, e o caminho dele de volta ao código original pulava um gancho posto no código da função: a água parava
depois do primeiro quadro.

**Correção (build `FB86F3C2357B83C6`, `src/hooks/remote_probe.*`), só quando um módulo do OptiScaler está carregado** (pelo
nome do produto no recurso de versão): nenhum dispositivo temporário é criado no jogo. O `rundll32` roda a exportação
`RRProbeOffsetsW` da nossa DLL, cria o dispositivo lá e devolve a posição de cada função dentro do `dxgi.dll` e do
`d3d11.dll`. O `Present` e o `ResizeBuffers` são presos na tabela de métodos da swap chain (o invólucro do OptiScaler chama
o `Present` real por ela), e o plugin segue depois para onde a tabela apontava: RivaTuner, overlay da Steam e código
original continuam funcionando. Sem OptiScaler, a partida é a de antes.

No log: `A layer that falls when a plugin makes a temporary Direct3D device is loaded (...)`, `Remote probe: ...`,
`Hooked IDXGISwapChain::Present in the swap chain's method table (...)`. Se a água parar com o jogo desenhando, a linha
`No Present while drawing: Present's first bytes ... -> <módulo>` diz quem tomou o início do `Present`.

Status: IMPLEMENTADO, COMPILADO, TESTADO (testes de unidade) e rodado no ETS2 com OptiScaler + RivaTuner: com as opções
padrão e com a geração de quadros FSR FG a partir do upscaler, sem fechamento e com a água desenhada (cerca de 13 mil
quadros pelo gancho em cada execução). Não testado: as saídas XeFG e DLSS-G do OptiScaler, o ATS, a máquina do jogador.

### 8.6 O menu (ALT+R) não abre e não há água: `No Present has reached the plugin`

**Sintoma** (log de um jogador com a 0.3.0, 2026-11-18): ReShade 6.8 como `dxgi.dll`, com os add-ons "DLSS 5 Bridge" e RenoDX,
OptiScaler (`WINMM.dll`) com geração de quadros FSR/XeSS e SnowyMoon. O plugin carrega e prende o `Present` do DXGI, mas
`No Present has reached the plugin in 600 game frames`: uma camada abaixo do ReShade mostra os quadros por uma swap chain própria
(geração de quadros, ponte DLSS), e o `Present` da swap chain DXGI presa nunca roda. Sem ele, não há água nem menu.

**Correção (build `5FD2811BBFD1988D`, `src/hooks/dxgi_hooks.cpp`):**
- **Com um ReShade no processo**, o plugin se registra como add-on dele (cabeçalhos em `external/reshade`, licença BSD). O ReShade
  vê o `Present` do jogo antes de qualquer camada abaixo dele e chama os add-ons qualquer que seja a swap chain de baixo, inclusive
  uma criada antes de o plugin carregar.
- Enquanto os quadros chegam ao `Present` do DXGI, nada muda. Depois de 120 `Present` seguidos do ReShade sem nenhum lá embaixo,
  o trabalho do plugin passa para os eventos do ReShade: a água e o menu são desenhados em `reshade_present`, depois dos efeitos e
  do overlay do ReShade (a mesma ordem de antes); o quadro fecha em `finish_present`; uma mudança de tamanho passa por
  `destroy_swapchain`/`init_swapchain`. Depois de 600 quadros que voltam a chegar lá embaixo, o plugin volta para o DXGI.
- **Sem ReShade**, a criação de swap chains na fábrica DXGI também é presa, e a swap chain que o jogo recebe (o invólucro de uma
  camada) tem o seu `Present` como reserva, pela mesma regra. **Limite:** no ETS2 a swap chain do jogo já existe quando o plugin
  carrega (a fábrica não a viu criar no teste daqui), então esse caminho só vale para uma swap chain criada depois (troca de modo
  de tela). Uma camada de geração de quadros **sem** ReShade continua sem solução.
- Linhas novas no log: `Registered as a ReShade add-on ...`, `Swap chain made by <módulo> ...`, e `Present: 120 of ReShade's Presents
  in a row did not reach the DXGI swap chain hooked ...` quando o caminho de reserva assume.
- Teste forçado: um arquivo `RealisticRainTopPresent.flag` ao lado do plugin usa o caminho de reserva desde o primeiro quadro.

Status: IMPLEMENTADO, COMPILADO, TESTADO (testes de unidade) e rodado no ETS2 com o ReShade 6.8 na montagem do jogador
(`dxgi.dll` + SnowyMoon como `dxgi2.dll`): normal, registrado como add-on e a água desenhada no DXGI como antes (sessão tpa); com o
caminho forçado, a água e o menu desenhados pelos eventos do ReShade, o menu por cima dos efeitos (sessão tpb). Não testado: a
geração de quadros do OptiScaler e a ponte DLSS 5 (não instaladas aqui), o ATS, a máquina do jogador.

## 9. A saída do jogo demora cerca de 95 s

Medido: fechar o jogo leva cerca de 95 s por causa do desligamento do `color_feedback` do ASUS AURA, feito pelo próprio jogo. A demora acontece também **sem o plugin**: foi esse o experimento de controle, com a DLL removida. Portanto, não é o plugin. Não há solução medida além de esperar.

- No log, `Shutting down`, `Removed <n> hooks` e `Shutdown complete` marcam, com horário, o trecho de saída do próprio plugin. O plugin espera no máximo 2 s por hooks ainda em execução; se passar disso, grava `Some hooks were still executing after 2 s`.
- Enquanto o plugin ainda não foi desligado, o watchdog pode gravar linhas `Render thread has not presented ...` durante essa espera. Elas são diagnóstico, não erro.
- `Another module subclassed the game window after the plugin; keeping the plugin pinned in memory` na saída é informativa: outro módulo, como um overlay, se encadeou na janela do jogo depois do plugin, e o plugin fica na memória para não quebrar essa cadeia.

Para repetir o experimento de controle: tire `RealisticRainPlugin.dll` de `<ETS2>\bin\win_x64\plugins\`, abra e feche o jogo e meça o tempo.

## 10. Céu preto, mods gráficos e o snowymoon

### 10.1 Céu preto atrás do para-brisa

**Sintoma.** Com o plugin ativo, o céu da vista principal, visto pelo para-brisa e pelas janelas, fica preto; o resto da cena aparece normal. Acontecia sempre que o replay dos draws de vidro rodava (`[Glass] UseGameGlass=true`, padrão).

**Causa (medida no ETS2 1.61.1.9 com o snowymoon).**

- Para medir os vidros e recortar a água (seção 6.1), o plugin repete os draws de vidro do jogo num buffer próprio, no meio do quadro do jogo, e para isso troca os render targets. Até antes do commit `7e7e645`, essa troca usava `ID3D11DeviceContext::OMSetRenderTargets`.
- O proxy `dxgi.dll` do snowymoon intercepta exatamente essa chamada (só `Ctx::OMSetRenderTargets`) para acompanhar os passes do jogo. Ele reagia aos binds do plugin no meio do quadro, e o céu da vista principal saía preto. Qualquer `OMSetRenderTargets` do plugin no meio do quadro tinha esse efeito.
- Problema relacionado, no mesmo trecho: o jogo liga as constantes de pixel como faixas de um buffer circular (no vidro, PS CB0 com 16 constantes a partir da 4368, medido). Restaurar só o buffer, sem a faixa, religa-o desde o início, e os draws seguintes do jogo leem as constantes de outro draw (comentário de `CbRange` em `src/graphics/d3d_util.h`).

**Correção (commit `7e7e645`; VALIDADO NO JOGO na sessão 11, 2026-10-28, DAF XF Euro 6 com snowymoon).**

- Todo bind de render targets que o plugin faz durante o quadro do jogo usa `OMSetRenderTargetsAndUnorderedAccessViews`, chamada direto no `d3d11`, fora da vista do proxy. Quase sempre isso passa por `gfx::BindTargets` (`src/graphics/d3d_util.cpp`): replay do vidro, simulação, composição e `StateBackup`. A composição de uma janela de porta que amostra a posição do vidro chama `OMSetRenderTargetsAndUnorderedAccessViews` diretamente.
- O `StateBackup` e o replay do vidro salvam e restauram os constant buffers com a faixa (`*GetConstantBuffers1` e `*SetConstantBuffers1`, `gfx::CbRange`).
- Medido na sessão 11: o pixel de céu (1000, 250) passou de (0, 0, 0) para (210, 233, 253).

**Se o céu ainda ficar preto:**

1. Confira se a DLL é do commit `7e7e645` ou posterior. A primeira linha do log mostra `RealisticRain plugin 0.1.0 (built <data> <hora>)`; a versão `0.1.0` não mudou com a correção, então só a data de compilação diferencia as DLLs. Uma DLL compilada antes de 2026-10-28 não tem a correção.
2. No log, procure `Game glass draws bind pixel constants as a range (<n> constants at <n>): restored with the range`. No ambiente validado, ela aparece uma vez por sessão (sessões 10 e 11: `16 constants at 4368`).
3. Coloque `[Glass] UseGameGlass=false` no `.cfg` (a opção não está no painel). Sem o vidro do jogo, o replay não roda. Se o céu voltar, o replay do vidro é o gatilho. A contrapartida é a máscara menos precisa e as janelas sem água (seção 6.6). Reporte (seção 8.3) com a lista de mods e o `RealisticRainPlugin.frames.txt`.
4. Tire a DLL da pasta `plugins` para confirmar que o céu preto vem do plugin, e não de outro mod.

### 10.2 Mods gráficos que interceptam `OMSetRenderTargets`

- Mods gráficos instalados como proxy de uma DLL do sistema (como o `dxgi.dll` do snowymoon) ou que injetam hooks no Direct3D 11 costumam acompanhar os passes do jogo interceptando chamadas do contexto. O snowymoon intercepta só `Ctx::OMSetRenderTargets` (medido).
- Para não confundir esses mods, o plugin não usa `OMSetRenderTargets` durante o quadro do jogo (seção 10.1). Ainda usam essa chamada, fora do quadro do jogo: o desenho do painel (ImGui, `src/ui/overlay.cpp`) no `Present` e a liberação dos alvos antes de `ResizeBuffers` (`Plugin::OnBeforeResize`).
- Um mod que intercepte outras chamadas, como `OMSetRenderTargetsAndUnorderedAccessViews` ou `*SetConstantBuffers*`, veria os binds do plugin. Isso não foi testado.
- O próprio plugin intercepta chamadas do contexto (`Ctx::OMSetRenderTargets`, `Ctx::OMSetRenderTargetsAndUnorderedAccessViews`, os draws, `Map`/`Unmap` e outras; seção 3.1). A convivência com outros mods que fazem o mesmo, como o ReShade, não foi testada.
- O snowymoon é o único mod com compatibilidade exigida e validada. Se aparecer um defeito de imagem só com outro mod gráfico instalado, isole a causa nesta ordem: `[Glass] UseGameGlass=false`, depois o outro mod removido, depois o plugin removido. Reporte com a lista de `Loaded module: ...` do log.

### 10.3 snowymoon e a tecla End

- A tecla **End** abre e fecha o menu do **snowymoon**. Ela não tem função no Realistic Rain, cujo painel abre com `ALT+R` (padrão). Não configure `END` como `MenuHotkey`: o código aceita, mas a tecla já é do snowymoon.
- O plugin carrega no ETS2 1.61.1.9 junto com o proxy `dxgi.dll` do snowymoon, e a água é composta antes da HUD (VALIDADO NO JOGO). No log, a presença do proxy aparece como `A dxgi.dll proxy is present in the game folder (snowymoon or similar); hooks target the system DXGI code`: os hooks são instalados no `dxgi.dll` do sistema, que o proxy acaba chamando.
- O snowymoon é um pacote gráfico (TAA/DLSS, SSAO, iluminação, tonemap) com configuração em `<ETS2>\bin\win_x64\snowymoon.io_lighting_v1_0_0.cfg`.
- Quando presentes, outros módulos aparecem no log como `Loaded module: ...` (`RTSSHooks64.dll`, `gameoverlayrenderer64.dll`, `nvngx_dlss.dll`, `core_ets2mp.dll`, `ReShade64.dll`), mas a convivência com eles não foi testada.
- Abrir o menu do snowymoon e o painel do Realistic Rain ao mesmo tempo não foi testado. Feche um antes de usar o outro.

### 10.4 ReShade junto com o snowymoon

Testado em 2026-11-15 e 16, com e sem o Smooth Motion da NVIDIA (sessões e412 a e422 de os testes).

- **O arranjo que funcionou (e422): o ReShade como `bin\win_x64\dxgi.dll` e o SnowyMoon renomeado `dxgi2.dll`, carregado pelo ReShade.** É o arranjo dos jogadores dos relatos 3 e 4. O jogo rodou, os efeitos do ReShade apareceram, o SnowyMoon continuou ativo e o Realistic Rain funcionou como sem o ReShade: água antes da HUD, aviso de falha, painel, e o mesmo fps e o mesmo custo. Os efeitos do ReShade ficam por cima da água. Para montar:
  1. Renomeie o `dxgi.dll` do SnowyMoon (em `bin\win_x64`) para `dxgi2.dll`.
  2. Instale o ReShade escolhendo "DirectX 10/11/12". Sem o `dxgi.dll` na pasta, ele grava o dele normalmente.
  3. No `ReShade.ini`, na seção `[PROXY]`, ponha `EnableProxyLibrary=1` e `ProxyLibrary=dxgi2.dll`.

  Para desfazer: apague o `dxgi.dll` do ReShade e devolva o nome `dxgi.dll` ao do SnowyMoon. Validado com ReShade 6.8.0 e o SnowyMoon de 01/11/2026, a 1920x1080, com um dispositivo só (Smooth Motion desligado). Com o Smooth Motion ligado esse arranjo não foi rodado. Os efeitos usados foram os de teste, não um preset real.

  Nesse arranjo o ReShade não achou um depth utilizável (o depth que ele entrega aos efeitos veio vazio, mesmo com "copiar o depth antes das limpezas"), e veio igual com e sem o Realistic Rain (e423, e424). Efeitos que dependem do depth (DOF, AO, neblina) não terão o que usar. Isso não é causado pelo plugin.

- **Resumo das quedas nos outros arranjos:** com o ReShade 6.8.0 na pasta, o ETS2 cai ao abrir em todos os arranjos testados, com ou sem o Realistic Rain, e com ou sem o Smooth Motion. A única exceção é o `d3d11.dll` com o Smooth Motion ligado, em que o ReShade não chega a agir. A falha é sempre a mesma, no `d3d11.dll` do Windows (`0001:0005AB8B`), com o overlay da Steam (`gameoverlayrenderer64.dll`) na pilha. Quem o chama é o `NvPresent64.dll` com o Smooth Motion, ou o plugin `westplay.dll` sem ele. Além do jogo, do SnowyMoon e do ReShade, estavam no processo o RivaTuner (`RTSSHooks64.dll`), o `0SnowyDLSS5.dll` e o `westplay.dll`; nenhum deles foi variado. Desligar o overlay da Steam nas propriedades do jogo não resolve: a Steam continua carregando o `gameoverlayrenderer64.dll`, e a queda se repete (e421).

- **ReShade 6.8.0 na pasta `bin\win_x64\reshade\` + SnowyMoon: o jogo cai ao abrir, com ou sem o Realistic Rain, com ou sem o Smooth Motion.** A queda vem logo depois do aviso dos plugins do SDK. É uma violação de acesso no `d3d11.dll` do Windows (`0001:0005AB8B`), dentro do overlay da Steam (`gameoverlayrenderer64.dll`), e aparece igual sem o plugin na pasta. O `game.crash.txt` do jogo (em `Documentos\Euro Truck Simulator 2`) mostra essa pilha. Se um jogador relatar queda ao abrir com esse conjunto, a causa não é o plugin. Vale lembrar que o site do SnowyMoon já diz não suportar o ReShade 6.5 e mais novos.
- **ReShade como `bin\win_x64\d3d11.dll` + SnowyMoon + Smooth Motion: o jogo roda e o plugin funciona como sem o ReShade** (água antes da HUD, mesmo ponto do quadro, mesmo depth, aviso de falha). Mas os efeitos do ReShade não aparecem: o log dele não tem nenhuma criação de cadeia de troca, e por isso ele não liga os efeitos. **Sem o Smooth Motion, esse arranjo também cai**, igual aos outros.

O que se sabe além disso:

- **O instalador do ReShade pode apagar o snowymoon.** O `dxgi.dll` do snowymoon não tem informação de versão (nome de produto vazio, medido no arquivo de 01/11/2026). O instalador do ReShade só recusa sobrescrever um `dxgi.dll` que tenha nome de produto e não seja dele (`setup/MainWindow.xaml.cs` da versão 6.8.0, lido no código). Escolhendo "DirectX 10/11/12" na pasta `bin\win_x64`, ele grava o ReShade por cima do `dxgi.dll` do snowymoon sem perguntar. A opção "Uninstall" do instalador apaga o `dxgi.dll` que estiver lá. Lido no código, não executado.
- **O arranjo que o site do snowymoon indica:** o `dxgi.dll` do snowymoon fica em `bin\win_x64`, e todos os arquivos do ReShade vão para uma pasta `bin\win_x64\reshade\`, que o snowymoon carrega. O mesmo site diz que o ReShade 6.5 e mais novos não são suportados.
- **Arranjos vistos nos logs dos jogadores** (seção 2 de as notas de desenho): ReShade 6.8.0 como `dxgi.dll` com o snowymoon renomeado para `dxgi2.dll`; ReShade 6.5 como `d3d11.dll` ao lado do `dxgi.dll` do snowymoon.
- No log do plugin, a linha `ReShade loaded: <arquivo> (version ...)` diz qual arranjo o jogador usa. As linhas `ReShade settings:` e `ReShade preset:` trazem as opções de depth e os efeitos ligados.
- Os efeitos do ReShade são desenhados no `Present`, depois da água e da HUD, então ficam por cima da água. Na e422 isso foi visto no jogo: a captura do próprio ReShade já tem as gotas, e os efeitos de teste ficaram por cima delas. Um efeito de profundidade (DOF, AO) trataria as gotas como parte da cena; isso não foi testado com um preset real.

## 11. Desinstalar

**Com o repositório:**

1. Feche o jogo. Com `eurotrucks2.exe` aberto, o script recusa com `Close the game first.`
2. Rode:

   ```
   powershell -ExecutionPolicy Bypass -File tools\uninstall.ps1
   ```

   - `-KeepConfig` mantém o `RealisticRainPlugin.cfg`.
   - `-GameDir "<pasta do ETS2>"` informa a pasta do jogo. Sem esse parâmetro, o script só procura `steamapps\common\Euro Truck Simulator 2` nas bibliotecas da Steam; se não achar, para com `Euro Truck Simulator 2 was not found. Pass -GameDir.`
3. O script apaga, em `<ETS2>\bin\win_x64\plugins\`, todos os arquivos `RealisticRainPlugin*` (DLL, PDB, `.cfg`, logs, `frames.txt`, arquivos do test harness) e a pasta `RealisticRainCaptures\`. Ele só remove a pasta `plugins` se ela ficar vazia e não toca em outros plugins do SDK nem no snowymoon (`<ETS2>\bin\win_x64\dxgi.dll`). Ao terminar, mostra `Done. The game itself was not modified.`

**Sem o repositório:** com o jogo fechado, apague à mão os mesmos arquivos e a mesma pasta.

**Em qualquer caso:** se o plugin usou a pasta de reserva (seção 1), apague também os arquivos `RealisticRainPlugin*` e, se existir, a pasta `RealisticRainCaptures\` em `Documentos\Euro Truck Simulator 2\`. O `uninstall.ps1` não procura nessa pasta. Não apague mais nada dela: os perfis e as configurações do jogo também ficam ali.

## 12. Índice de mensagens do log

| Começo da mensagem | Nível | Seção |
|---|---|---|
| `Exception 0x... during initialisation; plugin disabled` | ERROR | 3.1, 8.1 |
| `Telemetry registration failed; plugin disabled`, `register_for_event(...) failed` | ERROR | 3.1 |
| `Game id is '...', not 'eut2'` | WARN | 3 |
| `Telemetry game version is newer than this SDK knows`, `Unexpected telemetry game version` | WARN | 3 |
| `Channel '...' unavailable` | WARN | 3 |
| `MinHook initialisation failed`, `Hook '...' not installed`, `MH_CreateHook(...) failed`, `MH_EnableHook(...) failed` | ERROR | 3.1 |
| `Could not create a dummy swapchain`, `DXGI hooks unavailable` | ERROR | 3.1, 4 |
| `The swapchain is not driven by Direct3D 11` | ERROR | 3 |
| `Overlay unavailable`, `ImGui Win32 backend init failed`, `ImGui DX11 backend init failed` | ERROR | 4 |
| `No DirectInput hook installed` | WARN | 4 |
| `Config: ...` | WARN | 1.1 |
| `Configuration file missing; recreating it with current values` | WARN | 1.1 |
| `Could not create ...`, `Saving configuration failed` | ERROR | 1.1 |
| `Some context hooks failed; before-HUD injection may fall back to Present` | WARN | 5 |
| `Water that should be on the glass is not drawn (<motivo>; ...)` | WARN | 5 (tabela dos motivos) |
| `Water drawn again: ...`, `Water notice shown to the player (...)` | INFO | 5 |
| `Shader hook in ...`, `The game's shaders known by their content: ...`, `The game's raindrops shader learnt from the frame's structure: DXBC digest ...`, `A shader known to be the game's (...) was made on device ...`, `Game shaders: ...` (a cada minuto) | INFO | a arquitetura 27.2 |
| `The system's D3D11CreateDevice was not found ...`, `No probe device for the shader hook ...` | WARN | a arquitetura 27.2 (o plugin funciona como antes, sem a âncora) |
| `The game's raindrops shader, shown by the frame's structure, has no identity: ...` | INFO | a arquitetura 27.2 (limites) |
| `The game draws on another device ...: its raindrop shader, known by its content, is bound on that device's context ...` | INFO | 5, a arquitetura 27.3 |
| `The game's frames on another device: their hand-over was not recognised again (attempt N) ...` | WARN | 5, a arquitetura 27.1 |
| `Game memory scan: ...` | INFO | 3, 5 |
| `... - weather reading disabled`, `Vehicle rain signature: ...` | WARN | 5 |
| `Camera type signatures: ...` | WARN | 5 |
| `Console executor signature: ...`, `Console command '...' not executed (console bridge unavailable)` | WARN | 5 |
| `TruckersMP detected: ...` | WARN | 5 |
| `Rain renderer initialisation failed` e as falhas de criação que a precedem | ERROR | 5 |
| `Window simulation unavailable (...): out of GPU memory?` | WARN | 6.2 |
| `Windshield calibration unavailable`, `Game glass calibration unavailable` | WARN | 6.1 |
| `Cover detection from the depth buffer unavailable` | WARN | 5 |
| `Windshield calibration ...` | INFO | 6.1 |
| `Window calibration (...) ...`, `Window (...): mirrored from the ... until seen` | INFO | 6.2 |
| `Water remapped (...)` | INFO | 6.1 |
| `Side window (...): glass lowered` ou `glass closed` | INFO | 6.5 |
| `Camera projection: ...`, `Projection candidates ...`, `Cabin glass: ...` | INFO | 6.7 |
| `Game glass draws bind pixel constants as a range (...): restored with the range` | INFO | 10.1 |
| `Dynamic quality: ...` | INFO | 7.3 |
| `Frame diagnostics: writing the render-pass structure ...` | INFO | 8.3 |
| `Exception 0x... in the rain renderer`, `Exception 0x... in Present handler` | ERROR | 8.1 |
| `Render thread has not presented for ...` | INFO | 8.2, 9 |
| `Some hooks were still executing after 2 s`, `Another module subclassed the game window ...` | WARN | 9 |
| `ResizeBuffers failed (0x...)` | WARN | 8.4 |
| `Resize: the frame tracker's reference to the back buffer was dropped`, `Swap chain resized` | INFO | 8.4 |
