# Configuração do Realistic Rain (`RealisticRainPlugin.cfg`)

Referência do arquivo de configuração do plugin Realistic Rain para Euro Truck Simulator 2: onde o arquivo fica, como é
criado, lido, gravado e recarregado, a sintaxe da tecla do painel e as 61 chaves das 8 seções do commit `7e7e645`, mais a
seção `[Climate]` (8 chaves, seção 8.6.1, desde 2026-11-09; `AcIntensity` desde 2026-11-17). Outras chaves acrescentadas depois desse commit podem não estar aqui.

Fonte: o código do commit `7e7e645` (branch `rainreal/sky-wiper-six-panes`, 2026-10-28).

- `src/config/config.h`: a struct `Config`, com os valores padrão.
- `src/config/config.cpp`: a tabela `Schema()`. Para cada chave ela define a seção, o nome, o comentário gravado no
  arquivo, a validação e o intervalo. A mesma tabela lê, valida, grava e comenta o arquivo, por isso o arquivo gerado e
  este documento listam as mesmas chaves, na mesma ordem.
- `src/config/ini.cpp` (leitor INI) e `src/config/hotkey.cpp` (atalhos de teclado).
- Os pontos de uso citados em cada chave, principalmente `src/core/plugin.cpp`, `src/graphics/rain_system.cpp`,
  `src/ui/panel.cpp` e `shaders/composite.hlsl`.

Trabalho em andamento depois desse commit: o rastreamento das palhetas reais do jogo está sendo ligado à simulação. No
commit `7e7e645` o módulo `src/simulation/wiper_tracking.*` está TESTADO por testes unitários, mas ainda não está
conectado à simulação e não tem chave de configuração (seção 8.5). Se `Schema()` divergir deste texto, vale o código.

Convenções: valores entre crases estão escritos como no arquivo (ponto decimal); no texto corrido os números usam vírgula
decimal. Padrões, intervalos e constantes citados são valores do código, não medições. As medições estão reunidas na
seção 1.2, com a data e a sessão de teste; quando uma chave cita uma medição, remete a ela.

Conteúdo:

1. Estado
2. Onde o arquivo fica
3. Criação na primeira execução
4. Formato e regras de leitura
5. Quando o plugin grava o arquivo
6. Hot reload
7. Tecla do painel (`MenuHotkey`)
8. Referência das chaves
9. Configurações só para teste e diagnóstico
10. Exemplos de arquivo
11. Como conferir o que está valendo

## 1. Estado

### 1.1 Níveis

| Nível | Significado |
|---|---|
| IMPLEMENTADO | existe no código |
| COMPILADO | compilou |
| TESTADO | coberto por testes unitários ou pelo banco offline `rain_lab` (jogo fechado) |
| VALIDADO NO JOGO | verificado no ETS2 |

Ambiente das verificações no jogo: ETS2 1.61.1.9 em DirectX 11, Windows 11, NVIDIA GeForce RTX 5070, 1920x1080,
`Visual.Quality=Ultra`, caminhão DAF XF Euro 6 no perfil de teste RainTest, com o proxy `dxgi.dll` do snowymoon,
2026-10-27/28. As sessões de teste 9, 10 e 11 são de 2026-10-28; os números delas estão na seção 1.2.

O commit `7e7e645` compila e passa nos 84 testes unitários de `tests/*.cpp` (`tools/build.ps1 -Test` ou
`build/relwithdebinfo/rr_tests.exe`). Tudo o que está no código desse commit é, portanto, ao menos IMPLEMENTADO e
COMPILADO.

| Item | Chaves envolvidas | Estado |
|---|---|---|
| Leitura, validação, limitação de intervalo e gravação do `.cfg`; sintaxe dos atalhos | todas | TESTADO: `tests/test_config.cpp` (8 testes), `tests/test_ini.cpp` (7) e `tests/test_hotkey.cpp` (6), dentro dos 84 testes unitários, todos passando |
| O plugin carrega no ETS2 1.61.1.9 junto com o proxy `dxgi.dll` do snowymoon | (padrões) | VALIDADO NO JOGO |
| Água composta antes do HUD | `Advanced.InjectionPoint=Auto` | VALIDADO NO JOGO |
| Água só no vidro real do caminhão (draws de vidro do jogo reproduzidos num buffer próprio) | `Glass.UseGameGlass=true` | VALIDADO NO JOGO (DAF XF Euro 6) |
| Céu da vista principal intacto enquanto os draws de vidro são reproduzidos, com o snowymoon (binds por `gfx::BindTargets`; constant buffers restaurados como faixas) | `Glass.UseGameGlass=true` | VALIDADO NO JOGO (sessão 11). Antes dessa correção, o céu atrás do para-brisa ficava preto sempre que a reprodução rodava |
| Geometria do para-brisa e das janelas das portas medida no vidro do jogo | `Glass.AutoCalibrate=true` | VALIDADO NO JOGO (DAF XF Euro 6) |
| Para-brisa e as duas janelas das portas simulados, com custo medido | `Glass.SideWindows=true` | VALIDADO NO JOGO |
| Separação do vidro do jogo em seis posições (para-brisa, janelas das portas, vidro de teto, janelas inferiores das portas), com as laterais separadas pela altura | `Glass.SideWindows`, `Glass.OtherWindows` | TESTADO: `tests/test_calibration.cpp`, entre eles `Calibration_RoofGlassIsAPaneOfItsOwn` e `Calibration_LowerDoorWindowIsAPaneOfItsOwn` |
| Simulação e desenho do vidro de teto e das janelas inferiores | `Glass.OtherWindows` | IMPLEMENTADO e COMPILADO; não validado no jogo (o DAF XF Euro 6 dos testes não tem esses vidros); custo não medido |
| Janela da porta abaixada: a água acompanha o vidro e a borracha da porta a limpa | `Glass.SideWindows` | IMPLEMENTADO, COMPILADO e TESTADO (testes unitários e `rain_lab`, sem o visual); desde 2026-11-09 a água segue o vidro quadro a quadro (`sim::WindowMotion`, a arquitetura 7.8). **Não validado no jogo**: o build novo não rodou em nenhum jogo; a detecção do vidro abaixado, pelo método antigo, respondeu no jogo (sessão 10), mas o comportamento da água nunca foi validado |
| Água que sai pela borda lateral do para-brisa passa para a janela da porta (forma simplificada da água soprada em volta da coluna A) | `Glass.SideWindows` (a janela da porta precisa estar ativa) | IMPLEMENTADO e COMPILADO; não validado no jogo. O escoamento em volta da coluna A não é modelado |
| Palheta simulada: toda gota varrida é carregada à frente da lâmina e recolhe a película (onda de proa) | `[Wipers]` | IMPLEMENTADO e COMPILADO; não validado no jogo |
| Modo do limpador lido da memória do jogo | `Wipers.Source=Telemetry` | VALIDADO NO JOGO (sessões 10 e 11: modo 2 do jogo lido e palhetas simuladas em `slow`) |
| Palhetas simuladas na posição e no ritmo das palhetas reais do jogo | nenhuma | pendente. Em andamento: o módulo de rastreamento `src/simulation/wiper_tracking.*` está TESTADO (3 testes unitários), mas ainda não está ligado à simulação |
| Visualização do que fica de 0 a 12 cm além do vidro | `Debug.View=Contact` | VALIDADO NO JOGO (sessão 11: com o motor ligado, as duas palhetas do jogo aparecem como faixas radiais) |
| Interface de automação por arquivos | `Debug.TestHarness=true` | VALIDADO NO JOGO: usada nas sessões 9, 10 e 11 (`screenshot`, `record`, `console`, `override`, `set`) |
| Cobertura pela profundidade da cena (pontes, túneis, marquises) e, com o clima do jogo, pelo valor "rain at vehicle" | `Advanced.CoverDetection`, `Advanced.CoverSensitivity` | IMPLEMENTADO e COMPILADO; não validado no jogo (observações da sessão 9 em 8.7) |
| Qualidade dinâmica | `Visual.DynamicQuality`, `Visual.GpuBudgetMs` | IMPLEMENTADO e COMPILADO; não validado no jogo |
| Janelas dos passageiros dos ônibus ligáveis; desligadas (o padrão), sem custo de GPU e com as gotas do próprio jogo nelas | `Visual.BusPassengerWindows` | IMPLEMENTADO, COMPILADO e TESTADO (`tests/test_salon_drops.cpp`); não validado no jogo (2026-11-13) |
| Escolha entre a água nova (a água de referência: a nova versão do visual de referência, a arquitetura 26.6) e a clássica (a de até a 0.2.0) | `Visual.WaterLook` | IMPLEMENTADO, COMPILADO e TESTADO (`tests/test_config.cpp`, `tests/test_fxw_rules.cpp`); rodado no ETS2 (sessões e427, e428), veredito do usuário pendente (2026-11-16) |
| Sobreposição de vetores | `Debug.ShowVectors` | IMPLEMENTADO e COMPILADO; não validado no jogo |
| Leitura da projeção da câmera a cada 4 quadros (FOV do jogo, sempre) | nenhuma | IMPLEMENTADO e COMPILADO; a varredura encontrou a projeção da câmera principal no jogo (seção 1.2), sem outra validação registrada |
| Efeito das demais chaves: `[Rain]`, `[Visual]` (fora o custo de `Quality=Ultra`), `[Weather]`, `Wipers.Speed`, `Wipers.Residue`, `Wipers.Source=Manual`/`Off`, atalho e "Change Hotkey" no jogo, hot reload no jogo, `InjectionPoint` `BeforeUI`/`Present`, `Debug.View` (fora `Contact`), `FrameDiagnostics` | vários | IMPLEMENTADO e COMPILADO; nenhuma validação no jogo registrada |

### 1.2 Medições de referência

| Medição | Resultado | Origem |
|---|---|---|
| `rain_lab` com o jogo fechado, cenário `parked`, 1080p, `Quality=Ultra`, só para-brisa | GPU: simulação 0,176 ms, composição 0,110 ms, total 0,286 ms (médias); CPU 0,030 ms por quadro | `rain_lab` (TESTADO) |
| Jogo com para-brisa e as duas janelas das portas (3 vidros), 6 capturas olhando para a frente, a esquerda e a direita | GPU total de 0,52 a 0,59 ms (simulação 0,37 a 0,40 ms, composição 0,13 a 0,20 ms); CPU do plugin de 0,17 a 0,20 ms por quadro; jogo de 107 a 160 FPS conforme a vista | jogo, 2026-10-27/28 |
| Jogo, 3 vidros, 19 cenários com chuva imposta pelo harness (`override`): parado, de 20 a 130 km/h, frenagem, aceleração, curva, vento lateral, túnel, fim da chuva, limpadores, chuva extrema, noite, câmera externa | GPU total de 0,396 a 0,750 ms; CPU do plugin de 0,107 a 0,667 ms por quadro; jogo de 162 a 199 FPS. Num 20.º cenário, com a chuva do jogo (intensidade lida 0,01): GPU 0,064 ms, CPU 0,085 ms, 395 FPS | jogo, sessão 9 (build do dia, anterior ao commit `7e7e645`) |
| Jogo, 3 vidros ativos, parado, olhando para a frente e 60° à esquerda e à direita, com e sem o limpador do jogo | GPU total de 0,376 a 0,525 ms; jogo de 128 a 208 FPS. Sessão 11, olhando para a frente: simulação 0,303 ms, composição 0,121 ms, total 0,424 ms; CPU do plugin 0,253 ms; varredura da projeção 0,047 ms de CPU por quadro | jogo, sessões 10 e 11 |
| Geometria medida no DAF XF Euro 6 | Medição de 2026-10-27/28: para-brisa a 1,01 m do olho, inclinação de 12,2 a 12,6°, largura de pelo menos 2,25 m; plano da janela esquerda a 1,222 m e da direita a 1,224 m do centro da cabine (cabine simétrica); janela da porta direita com 1,14 × 0,77 m quando inteira na vista. Sessões 10 e 11 (linha "Windshield:"): para-brisa a 1,01 m do olho, inclinação de 11,1°, largura de 2,26 a 2,35 m, altura de 0,77 m, borda inferior 0,54 m abaixo do olho, centro 0,77 a 0,78 m à direita do olho; planos das janelas a 1,226 m (esquerda) e 1,224 m (direita) do centro da cabine; janelas das portas de 1,11 a 1,20 m × 0,76 a 0,80 m, com bordas cortadas pela vista | jogo |
| Projeções | a cabine é desenhada com projeção própria e faixa de profundidade do viewport [0,9, 1,0]: profundidade de projeção × profundidade de visão = 0,0935 (10 a 90%: 0,0927 a 0,0968; sessão 10), ou seja, near de cerca de 0,094 m; a câmera principal usa near 0,2 m, Z invertido e FOV vertical de 59,84° nas configurações padrão; o mundo usa a faixa [0,01, 0,9] e o céu [0, 0,009]. Na sessão 9 o log registrou o candidato de projeção `46.83 deg near 0.20 rev`; a causa da diferença em relação aos 59,84° não está registrada | jogo |
| Memória do jogo | `Game memory scan: console=true environment=true rainAtVehicle=true camera=true wiper=true (766 ms)` | jogo, sessão 9 |
| Constant buffers dos draws de vidro | o jogo liga o CB0 do pixel shader como faixa de um ring buffer: 16 constantes a partir de 4368 (`Game glass draws bind pixel constants as a range (16 constants at 4368): restored with the range`) | jogo, sessões 10 e 11 |
| Limpador do jogo | as palhetas do jogo só se movem com o motor ligado; com a alavanca no modo 2, o plugin leu `game wiper mode 2` e as palhetas simuladas passaram a `slow` | jogo, sessões 10 e 11 |
| Visualização `Contact` | com o motor ligado, as duas palhetas do jogo aparecem como faixas radiais, de 0 a 12 cm além do vidro | jogo, sessão 11 |

Não medidos: as qualidades `Low`, `Medium`, `High` e `Experimental`; o vidro de teto e as janelas inferiores
(`OtherWindows`), que o caminhão de teste não tem; outros caminhões; a passagem da água do para-brisa para as janelas
das portas; a física nova da palheta (gotas carregadas); a qualidade dinâmica.

## 2. Onde o arquivo fica

`Plugin::Init` (`src/core/plugin.cpp`) escolhe a pasta:

1. A pasta da própria DLL. Com `tools/install.ps1`, que copia a DLL para `<pasta do ETS2>\bin\win_x64\plugins\`, o arquivo
   é `<pasta do ETS2>\bin\win_x64\plugins\RealisticRainPlugin.cfg`.
2. Se essa pasta não aceitar escrita (o plugin tenta criar `RealisticRainPlugin.write_test`, apagado ao ser fechado), a
   pasta `Euro Truck Simulator 2` dentro de Documentos do Windows (`FOLDERID_Documents`).

O painel mostra o caminho em uso na aba General, em cinza, abaixo dos botões "Save Config" e "Reload Config".

Arquivos do plugin na mesma pasta:

| Arquivo | Conteúdo |
|---|---|
| `RealisticRainPlugin.cfg` | a configuração |
| `RealisticRainPlugin.cfg.tmp` | temporário de cada gravação; substitui o `.cfg` logo em seguida |
| `RealisticRainPlugin.log`, `RealisticRainPlugin.log.old` | log da sessão atual e da anterior; acima de 4 MB o log é rotacionado para `.old` |
| `RealisticRainPlugin.frames.txt` | estrutura dos passes de renderização (`Debug.FrameDiagnostics`, botão da aba Debug ou harness) |
| `RealisticRainPlugin.commands`, `RealisticRainPlugin.status.json`, pasta `RealisticRainCaptures\` | interface de automação (`Debug.TestHarness`) |

`tools/install.ps1` copia só a DLL e o PDB: um `.cfg` existente nunca é sobrescrito. `tools/uninstall.ps1` apaga
`RealisticRainPlugin.*` (inclusive o `.cfg`, a menos que se passe `-KeepConfig`) e `RealisticRainCaptures\` em
`bin\win_x64\plugins`; ele não procura na pasta de Documentos.

## 3. Criação na primeira execução

O arquivo é lido em `Plugin::Init`, chamado quando o SDK de telemetria inicializa o plugin. Segundo
o estudo de viabilidade (seção 4), a cada início o jogo pede a confirmação dos recursos avançados do SDK e só
inicializa o plugin depois dela.

- Arquivo ausente: o plugin grava os valores padrão e registra `Created default configuration <caminho>`. Se a gravação
  falhar, registra `Could not create <caminho>: <erro>` e continua com os padrões em memória.
- Arquivo presente: o plugin lê, registra cada problema como `Config: <aviso>` e depois `Loaded configuration <caminho>`.
- O arquivo gerado tem três linhas de cabeçalho e, antes de cada chave, um comentário com a descrição e o intervalo ou
  as opções aceitas, tirados de `Schema()` (exemplo completo na seção 10).
- Arquivo de uma versão anterior continua valendo. Chaves novas ficam com o valor padrão e só aparecem no arquivo quando
  o plugin o gravar (seção 5). Chaves que deixaram de existir geram o aviso `unknown setting [...] ... ignored` e somem
  na gravação seguinte.

## 4. Formato e regras de leitura

Leitor: `IniDocument::Parse` (`src/config/ini.cpp`) e `ParseConfigText` (`src/config/config.cpp`).

- Linhas `[Seção]` e `Chave=Valor`. Seções e chaves não diferenciam maiúsculas de minúsculas; espaços em volta são
  ignorados.
- Comentários: linha que começa com `;` ou `#`, ou trecho no fim do valor iniciado por `;` ou `#` precedido de espaço
  (`Intensity=0.3 ; fraca`). Sem o espaço antes, o caractere faz parte do valor.
- Aspas duplas em volta do valor são removidas. BOM UTF-8 e fim de linha CRLF ou LF são aceitos; o plugin grava com LF,
  sem BOM.
- Chave repetida na mesma seção: vale a última, com o aviso `duplicate key`. Seção repetida: as chaves se somam à
  primeira ocorrência.
- Linha sem `=` ou cabeçalho sem `]`: aviso; o restante do arquivo é lido normalmente.
- Chave desconhecida, ou escrita antes de qualquer seção: aviso `unknown setting [Seção] Chave (line N) ignored`. É
  assim que erros de digitação aparecem.
- Nomes iguais em seções diferentes são chaves diferentes: `[General] Enabled` e `[Debug] Enabled`.

Tipos de valor:

| Tipo | Aceita | Gravado como |
|---|---|---|
| bool | `true`/`false`, `1`/`0`, `yes`/`no`, `on`/`off`, em qualquer caixa | `true` ou `false` |
| float | ponto decimal; uma vírgula decimal é aceita quando não há ponto (`0,75`); sinal `+`; notação científica (`2.5e-1`). Recusa separador de milhar, `nan` e `inf` | forma mais curta, até 4 casas, com ponto |
| enum | um dos nomes listados, em qualquer caixa | o nome como listado |
| hotkey | ver seção 7 | `CTRL+SHIFT+ALT+TECLA`, só com os modificadores usados |
| uint32 | inteiro de 0 a 4294967295 | inteiro |
| texto | `LogLevel` e `RandomSeed`; ver as chaves | como digitado |

Validação de cada chave:

- Número fora do intervalo: é limitado ao intervalo (clamp), com o aviso
  `<valor> is outside <min>..<max>, clamped to <limite>`.
- Valor inválido (por exemplo `Intensity=lots`, `Quality=Insane`, `MenuHotkey=ALT+`): a chave fica com o valor padrão e o
  log recebe um aviso (`expected a number`, `expected true/false`, `unknown option`, `invalid value`,
  `invalid key combination (examples: ALT+R, CTRL+SHIFT+R, F10)` ou `expected an unsigned integer`). No comando `set` do
  test harness, que aplica o texto sobre a configuração atual, fica o valor atual.
- Chave ausente: valor padrão.

Os avisos vão para `RealisticRainPlugin.log` no nível WARN, com o prefixo `Config:`. Mensagens WARN e ERROR também são
repassadas ao log do SDK da SCS (segundo `src/utils/log.h`, aparecem no `game.log.txt` do jogo). Os avisos de uma
recarga são registrados antes de o novo `LogLevel` valer: com `LogLevel=ERROR` em vigor, eles não aparecem.

## 5. Quando o plugin grava o arquivo

`Plugin::SaveConfig` grava nestes casos:

- primeira execução (arquivo ausente);
- fim de uma edição no painel: slider solto, checkbox alterada, opção escolhida num combo, Enter no campo "Random seed";
- botão "Save Config" (aba General);
- "Change Hotkey", assim que a nova combinação é capturada;
- botões de preset da aba Environment, exceto com `ControlGameWeather=true` e o TruckersMP carregado (nesse caso nada é
  enviado nem gravado);
- "Reload Config" com o arquivo apagado: o arquivo é recriado com os valores em memória e o log recebe o aviso
  `Configuration file missing; recreating it with current values` (o hot reload ignora um arquivo ausente, seção 6);
- comando `save` do test harness.

Como grava (`rr::SaveConfig`, `src/config/config.cpp`): o texto inteiro é regenerado de `Schema()` (cabeçalho,
comentários, ordem fixa), escrito em `RealisticRainPlugin.cfg.tmp` e renomeado por cima do `.cfg`. Se a renomeação
falhar (arquivo aberto por outro processo), o temporário é copiado por cima e apagado. Uma falha é registrada como
`Saving configuration failed: <erro>` e aparece em "Last error" na aba Debug. Depois de gravar, o plugin aplica a
configuração (nível de log e `RainSystem::ApplyConfig`).

Consequência: comentários próprios, linhas extras, a ordem das chaves e as chaves desconhecidas se perdem na gravação
seguinte, e os valores voltam ao formato canônico (`0,75` vira `0.75`).

## 6. Hot reload

Com `Advanced.HotReload=true` (padrão; checkbox "Hot reload" na aba General), `Plugin::PollConfigFile` compara a data de
modificação do arquivo com a última conhecida cerca de uma vez por segundo (o tempo é contado entre os `Present` do
jogo). Se mudou, registra `Configuration file changed on disk; reloading` e chama `Plugin::ReloadConfig`, que:

1. lê o arquivo para uma configuração nova, partindo dos padrões, e substitui a atual inteira: uma chave apagada do
   arquivo volta ao padrão, não ao valor que estava em memória;
2. registra os avisos (`Config: ...`);
3. aplica a configuração: nível de log e `RainSystem::ApplyConfig`;
4. registra `Configuration reloaded`.

Detalhes:

- As gravações do próprio plugin atualizam a data guardada e não disparam recarga.
- O botão "Reload Config" (aba General) recarrega na hora, com ou sem `HotReload`.
- Arquivo apagado com o jogo aberto: a verificação automática não faz nada; "Reload Config" ou qualquer gravação o recria
  com os valores em memória.
- Com `HotReload=false` nada é verificado; mudar para `true` no editor também não é percebido. Use a checkbox ou
  "Reload Config".
- Editor e painel ao mesmo tempo: vale quem gravar por último, e uma edição no painel reescreve o arquivo inteiro.

Quando cada chave passa a valer depois de uma recarga ou gravação:

| Chaves | Quando valem |
|---|---|
| a maioria (lidas a cada quadro) | no quadro seguinte |
| `Weather.WindSpeed`, `Weather.WindDirection`, `Weather.Gustiness`, `Weather.WindFollowsRain`, `Weather.StormWind` | no quadro seguinte (o vento é recalculado a cada quadro com a chuva) |
| `Visual.Quality`, `Visual.DynamicQuality` | na hora; uma mudança da qualidade efetiva recria os buffers da simulação e a água recomeça do zero |
| `Glass.Distance`, `Rake`, `Width`, `Height`, `Bottom`, `CenterX` | com `AutoCalibrate=false`, na hora; com `AutoCalibrate=true`, só enquanto o caminhão atual ainda não foi calibrado, ou na próxima troca de caminhão |
| `Glass.SideWindows`, `Glass.OtherWindows` | no quadro seguinte; um vidro desligado perde a água e volta limpo quando religado |
| `Visual.BusPassengerWindows` | na hora (`RainSystem::ApplyConfig`) e a cada quadro: desligada, os recursos das janelas dos passageiros são liberados e as gotas do jogo voltam nelas; religada, os recursos são criados de novo e a água começa limpa |
| `Visual.WaterLook` | na hora: troca a simulação e o material (`RainSystem::Impl::LookOf`, `RunFx`); a água do vidro recomeça seca na troca |
| `Glass.UseGameGlass` | a reprodução dos draws de vidro liga ou desliga em `RainSystem::ApplyConfig` (na recarga, na gravação ou no `set` do harness); a composição e a calibração leem a chave a cada quadro |
| `Rain.RandomSeed`, `Debug.FixedSeed`, `Debug.DebugSeed` | só na próxima vez que o jogo for iniciado: a semente é resolvida uma vez, em `RainSystem::Init` |
| `Debug.FrameDiagnostics` | uma captura por sessão; desligar e ligar de novo permite outra |
| `Climate.AcIntensity` | no passo seguinte do embaçado (20 por segundo; os jatos são refeitos só quando o valor muda); o ventilador passa à velocidade nova em cerca de 1,5 s |

Estado: a leitura do arquivo está TESTADO (testes unitários); a recarga dentro do jogo está IMPLEMENTADO e COMPILADO,
sem validação registrada. A aplicação de chaves com o jogo aberto pelo `set` do harness, que usa o mesmo leitor e
`RainSystem::ApplyConfig`, foi usada nas sessões de teste (seção 8.8).

## 7. Tecla do painel (`MenuHotkey`)

### 7.1 Sintaxe

Implementada em `ParseHotkey` (`src/config/hotkey.cpp`).

- Partes separadas por `+`, sem diferenciar maiúsculas; espaços são ignorados (`ctrl + shift + r` equivale a
  `CTRL+SHIFT+R`).
- Modificadores opcionais: `CTRL` (ou `CONTROL`), `SHIFT`, `ALT` (ou `MENU`). Não existe modificador para a tecla
  Windows, e os lados esquerdo e direito são equivalentes.
- Exatamente uma tecla principal:
  - letras `A` a `Z` e dígitos `0` a `9` da fileira superior;
  - `F1` a `F24`;
  - nomes: `BACKSPACE`, `TAB`, `ENTER`, `PAUSE`, `CAPSLOCK`, `ESC`, `SPACE`, `PAGEUP`, `PAGEDOWN`, `END`, `HOME`,
    `LEFT`, `UP`, `RIGHT`, `DOWN`, `PRINTSCREEN`, `INSERT`, `DELETE`, `NUMPAD0` a `NUMPAD9`, `MULTIPLY`, `ADD`,
    `SUBTRACT`, `DECIMAL`, `DIVIDE`, `NUMLOCK`, `SCROLLLOCK`, `PLUS`, `COMMA`, `MINUS`, `PERIOD`, `OEM1` a `OEM7`,
    `OEM102`, `ABNT_C1` e `ABNT_C2` (teclas extras do teclado ABNT2);
  - sinônimos: `RETURN`, `ESCAPE`, `DEL`, `INS`, `PGUP`, `PGDN`, `CAPS`, `PRTSC`, `BREAK`;
  - `VKxx`: código virtual-key do Windows em dois dígitos hexadecimais (por exemplo `VK7B`), exceto `00` e os códigos de
    modificadores.
- O plugin grava na ordem `CTRL+SHIFT+ALT+TECLA`; teclas sem nome na lista são gravadas como `VKxx`.

| Válidos | Inválidos (vale `ALT+R`, com aviso) |
|---|---|
| `ALT+R`, `CTRL+SHIFT+R`, `F10`, `SHIFT+F7`, `ALT+F9`, `Control+Numpad5`, `ALT+PAGEUP`, `F24` | vazio, `ALT` (só modificador), `CTRL+SHIFT`, `ALT+R+T` (duas teclas principais), `F25`, `ALT++` (a tecla `+` se escreve `PLUS`), `HYPER+R`, `NONE` |

Não há como desligar o atalho principal pelo arquivo: `NONE` é inválido no `MenuHotkey`. O atalho secundário
(`MenuHotkey2`, padrão `CTRL+SHIFT+R`) aceita `NONE`, que o desliga.

### 7.2 Comportamento no jogo

Código: `Plugin::PollHotkey` e `Plugin::OnWndProc` (`src/core/plugin.cpp`).

- O atalho é verificado a cada quadro, e só com a janela do jogo em primeiro plano.
- Os modificadores precisam ser exatamente os do atalho: `ALT+R` não dispara com `CTRL+ALT+R`, e `F10` não dispara com
  `SHIFT+F10`.
- Ao disparar, o painel abre ou fecha, e a tecla principal fica escondida do jogo (DirectInput) até ser solta, para que
  `ALT+R` não acione também o comando do jogo associado a `R`.
- Combinações com ALT chegam ao Windows como `WM_SYSKEYDOWN`; quando são o atalho, o plugin as consome para evitar o bipe
  e o menu da janela.
- Com o painel aberto, o teclado e o mouse do jogo ficam bloqueados.
- O menu do snowymoon abre e fecha com `End`: não use `END` como atalho junto com o snowymoon.

### 7.3 Trocar pelo painel ("Change Hotkey")

1. Abra o painel com o atalho atual (padrão `ALT+R`).
2. Na aba General, ao lado de "Menu hotkey: ...", clique em "Change Hotkey".
3. Aparece "Press new key combination...  (Esc cancels)".
4. Segure os modificadores desejados e pressione a tecla principal. A primeira tecla que não é modificador define o
   atalho, com os modificadores pressionados naquele momento. Modificadores sozinhos e as teclas Windows são ignorados,
   e a captura continua. Todas as teclas pressionadas durante a captura são consumidas pelo plugin.
5. `Esc` cancela; por isso `ESC` só pode ser definido editando o arquivo.
6. O novo atalho vale na hora, é gravado no `.cfg` e registrado no log como `Menu hotkey changed to <atalho>`. O toque que
   definiu o atalho não abre nem fecha o painel.

Estado: sintaxe TESTADO (`tests/test_hotkey.cpp`); comportamento e captura no jogo IMPLEMENTADO e COMPILADO, sem
validação registrada.

## 8. Referência das chaves

Cada seção tem uma tabela (chave, tipo, valores aceitos, padrão, controle do painel) e, em seguida, o que cada chave faz e
onde é usada. "Painel" indica a aba e o rótulo do controle; "só no arquivo" indica chave sem controle no painel.

### 8.1 `[General]`

| Chave | Tipo | Valores | Padrão | Painel |
|---|---|---|---|---|
| `Enabled` | bool | `true`/`false` | `true` | chave MOD no topo; SISTEMA: "Mod ligado" |
| `RainSimulation` | bool | `true`/`false` | `true` | CHUVA: "Água no vidro" |
| `MenuHotkey` | hotkey | seção 7 | `ALT+R` | SISTEMA: "Atalho do painel" |
| `MenuHotkey2` | hotkey ou `NONE` | seção 7 | `CTRL+SHIFT+R` | SISTEMA: "Atalho secundário" |
| `LogLevel` | texto | `ERROR`, `WARN`, `INFO`, `DEBUG`, `TRACE` | `INFO` | SISTEMA: "Nível" |
| `Language` | texto | `pt-BR`, `en`, `ru`, `zh`, `ja`, `es`, `pl`, `de`, `tr` ou vazio | vazio | escolha no primeiro Alt+R; SISTEMA: "Idioma" |
| `DefaultTabs` | lista | `rain`, `look`, `water`, `wind`, `wipers`, `glass`, separados por vírgula, ou vazio | vazio | menu PADRÕES ao lado das abas |
| `ExpertPanel` | bool | `true`/`false` | `false` | nenhum: **reservada, sem efeito nesta versão** (um painel simples foi começado em 10/11/2026 e deixado de lado) |

**`Enabled`**: chave geral do plugin. Com `false`, `Plugin::OnPresent` deixa de chamar o sistema de chuva, e os eventos no
meio do quadro (captura da profundidade da cena e composição antes do HUD) retornam sem fazer nada: nada é simulado nem
desenhado. Os hooks continuam instalados; o painel, o atalho, o hot reload e o test harness continuam funcionando.
Desde 2026-11-10, com `false` o plugin também **não repete os draws de vidro do jogo** (`ReplayGlassDraw`, ver
`Glass.UseGameGlass`) e **não lê as constantes do jogo** (`RainSystem::OnGameConstantData`); antes dessa data a repetição
de vidro não consultava esta chave (a arquitetura seção 6.2). Status: IMPLEMENTADO, COMPILADO; o comportamento com
`Enabled=false` foi medido no jogo só como o estado "plugin desligado" da sessão 142w (frame rate, sem diferença
distinguível da variação entre execuções).

**`RainSimulation`**: com `false`, a intensidade alvo da chuva passa a 0 e a visibilidade da água vai a 0 (constante de
tempo de 0,12 s), então a composição deixa de desenhar. A simulação na GPU continua rodando nos vidros ativos; para
eliminar esse custo, use `Enabled=false`. Uso: `RainSystem::OnPresent`.

**`MenuHotkey`**: atalho que abre e fecha o painel (seção 7). Lido a cada quadro.

**`MenuHotkey2`** (desde 2026-11-16, pedido do usuário): um segundo atalho que também abre e fecha o painel, padrão
`CTRL+SHIFT+R`, com a mesma sintaxe da seção 7; `NONE` (ou vazio) o desliga, e o painel então só abre com o `MenuHotkey`.
Pode ser trocado pela aba Sistema ("Atalho secundário"). Uma combinação que já é do `MenuHotkey` ou do `AcHotkey` é recusada
na captura (aviso `Hotkey <atalho> refused: the ... hotkey already uses it` no log); num `.cfg` editado à mão com os dois
atalhos iguais, o painel abre uma vez só. Status: IMPLEMENTADO, COMPILADO, TESTADO por teste unitário (`Config_SecondMenuHotkey...`);
no jogo, não testado ainda.

**`Language`**: idioma do painel: português do Brasil (`pt-BR`), inglês (`en`), russo (`ru`), chinês simplificado (`zh`),
japonês (`ja`), espanhol (`es`), polonês (`pl`), alemão (`de`, escrito "Deutsch" na lista), turco (`tr`, escrito "Türkçe",
desde 2026-11-14), coreano (`ko`, escrito "한국어", desde 2026-11-16; o texto vem da fonte Malgun Gothic do Windows, e uma linha
nova ainda sem coreano aparece em inglês) ou italiano (`it`, escrito "Italiano", desde 2026-11-18; uma linha nova ainda sem italiano
aparece em inglês). Vazio, a primeira abertura do painel mostra a escolha de idioma antes de
qualquer outra coisa: uma lista com os onze idiomas, cada um escrito no próprio idioma, já marcada no idioma do Windows
quando ele é um dos onze (senão em inglês), e um botão para confirmar; em SISTEMA, a linha "Idioma" abre a mesma lista. O
idioma vale para os textos e para os números (vírgula decimal em português, espanhol, alemão, turco, italiano, russo e polonês, com ponto final nos
milhares só em português, espanhol, alemão, turco e italiano e espaço em russo e polonês; ponto decimal em inglês, chinês, japonês e coreano); o arquivo `.cfg`
continua usando ponto decimal. Um valor que não seja um dos onze é ignorado, com aviso no log. O chinês, o japonês e o coreano usam as
fontes do próprio Windows (`msyh.ttc`, `Deng.ttf`, `simhei.ttf` ou `simsun.ttc` para o chinês; `YuGothM.ttc`, `YuGothR.ttc`,
`meiryo.ttc` ou `msgothic.ttc` para o japonês; `malgun.ttf`, `gulim.ttc` ou `batang.ttc` para o coreano), lidas da pasta Fonts do sistema; sem uma fonte que tenha os caracteres, o idioma
não aparece na lista (o log diz qual) e um valor `zh`, `ja` ou `ko` já gravado mostra o painel em inglês. Os textos do painel vêm da
tabela `src/ui/i18n_table.cpp`, indexada pelo texto em inglês; `tools/i18n_check.py` confere que todo texto tem as nove
traduções (russo, chinês, japonês, espanhol, polonês, alemão, turco, coreano e italiano; as colunas do coreano e do italiano, as últimas, podem faltar, e então o painel mostra o inglês: o script só avisa `NO-KO` / `NO-IT`) com os mesmos campos (`%s`, `%d`...); uma variável do
Windows escrita entre sinais de porcentagem (`%USERPROFILE%`, no texto do pacote de diagnóstico) é texto, não campo. O alemão tem
textos longos: os rótulos das linhas, as frases da barra lateral, as linhas de status e o texto à direita do título
de um cartão diminuem a fonte (até cerca de 85 %) antes de serem cortados com reticências, e o texto de
salvo/recarregado do cabeçalho se ajusta ao espaço entre o botão PADRÕES e a chave MOD (`TxtShrink`,
`DrawStatusRight` em `src/ui/panel.cpp`); os idiomas que já cabiam não mudam.

**`DefaultTabs`**: abas do painel cujos ajustes ficam guardados mas deixam de valer: a simulação usa os valores padrão
dessas abas, que acompanham o jogo, até a aba sair da lista. Os valores escritos no arquivo não são alterados. Vale para
CHUVA (`rain`), GRÁFICOS (`look`: o id antigo da aba APARÊNCIA continua valendo), ÁGUA (`water`), VENTO E AR (`wind`), LIMPADORES (`wipers`) e VIDROS (`glass`); a chave
`Enabled`, o atalho e o clima pedido ao jogo (`WeatherPreset`) nunca entram. Uso: `Plugin::ActiveConfig` e
`ui::ApplyDefaultTabs`.

**Menu GRÁFICOS** (aba do painel, 2026-11-16; antiga APARÊNCIA): reúne tudo o que é gráfico ou controle de gráficos, em três
sub-abas. **CHUVA**: a aparência da água (Newest ou Legacy, `[Visual] WaterLook`), a óptica das gotas (`Refraction`,
`Distortion`, `Reflection`, `Specular`, `LensBlur`) e a superfície, borda e foco (`WaterSmoothness`, `EdgeSoftness`,
`NightGlare`, `FocusBlur`). **QUALIDADE**: `Quality` (Ultra e Experimental dão preferência à aparência sobre o desempenho, o
Experimental ainda mais; desde 2026-11-17, na água nova, Low, Medium e High desenham a água numa imagem menor quando a saída passa de 1080p, 1440p e 2880x1620: em 4K, 50 %, 67 % e 75 % por lado - a arquitetura 21.2), `DynamicQuality`, `GpuBudgetMs` e a composição (`Advanced.InjectionPoint`). **JANELAS**: as chaves que
ligam ou desligam janelas (`Glass.SideWindows`, `Glass.OtherWindows`, `Visual.BusPassengerWindows`) e o vidro do jogo
(`Glass.UseGameGlass`, `Glass.GameDrops`, `Glass.CabinDepth`); o para-brisa não tem chave, sempre recebe água. Nenhuma chave
nova: as que estavam nas abas ÁGUA, VIDROS e SISTEMA mudaram de lugar no painel, nada muda no arquivo. A sub-aba aberta vale só
na sessão; o ponto de "alterado" aparece na aba e na sub-aba; "Redefinir esta aba" restaura a aba GRÁFICOS inteira. A aba
VIDROS fica com a calibração e a geometria do para-brisa (e um atalho para GRÁFICOS > JANELAS).

**`LogLevel`**: verbosidade de `RealisticRainPlugin.log`; cada nível inclui os anteriores (ERROR, WARN, INFO, DEBUG,
TRACE). Vale depois da leitura inicial (antes dela o nível é INFO) e a cada gravação ou recarga
(`Plugin::ApplyConfigSideEffects`). No arquivo aceita qualquer caixa; `WARNING` não é aceito (aviso, fica INFO). O combo
"Log level" compara o texto exato em maiúsculas: escrito em minúsculas, o nível vale, mas o combo mostra INFO. O log
começa vazio a cada sessão e o anterior fica em `RealisticRainPlugin.log.old`.

### 8.2 `[Rain]`

| Chave | Tipo | Valores | Padrão | Painel (aba Rain) |
|---|---|---|---|---|
| `Intensity` | float | 0 a 1 | `0.65` | "Rain Intensity" |
| `DropDensity` | float | 0 a 3 | `1` | "Drop Density" |
| `DropSize` | float | 0.25 a 3 | `1` | "Drop Size" |
| `SmallDroplets` | float | 0 a 2 | `1` | "Small Droplets" |
| `ImpactMarks` | float | 0 a 1 | `1` | ÁGUA: "Marca do impacto" |
| `TrailDroplets` | float | 0 a 1 | `1` | ÁGUA: "Gotículas do rastro" |
| `TrafficSpray` | float | 0 a 2 | `1` | (sem linha no painel desde 2026-11-17; estacionado) |
| `Gravity` | float | 0 a 2 | `1` | "Gravity Influence" |
| `WindInfluence` | float | 0 a 3 | `1` | "Wind Influence" |
| `SpeedInfluence` | float | 0 a 3 | `1` | "Vehicle Speed Influence" |
| `Adhesion` | float | 0.05 a 2 | `0.75` | "Water Adhesion" |
| `SurfaceTension` | float | 0.2 a 1.5 | `0.8` | "Surface Tension" |
| `TrailLifetime` | float (s) | 1 a 120 | `12` | "Trail Lifetime" |
| `Evaporation` | float | 0 a 1 | `0.15` | "Evaporation" |
| `WaterAccumulation` | float | 0 a 3 | `1` | "Water Accumulation" |
| `RandomSeed` | texto | `Auto` ou inteiro de 0 a 4294967295 | `Auto` | "Random seed" |

As chaves de `[Rain]` são lidas a cada quadro em `RainSystem::OnPresent` (`src/graphics/rain_system.cpp`), exceto
`RandomSeed`.

**`Intensity`**: intensidade manual, de 0 (sem chuva) a 1 (tempestade). É usada quando `Weather.RainSource=Manual` e
também quando `RainSource=Game` mas a intensidade do clima do jogo não pode ser lida da memória
(`GameMemory::WeatherRainIntensity()` sem valor: assinatura não encontrada, por exemplo depois de uma atualização do
jogo, ou ponteiros inválidos em menus e carregamentos). Nesse caso o vidro recebe esta intensidade seja qual for o clima
do jogo, e a aba Debug mostra `source manual`. A intensidade em uso, manual ou do jogo, vira taxa de chuva em
`sim::RainRateFromIntensity` (`src/simulation/rain_model.cpp`), com interpolação logarítmica entre os pontos abaixo e
queda linear até 0 abaixo de 0,1. O painel mostra o rótulo e a taxa em mm/h ao lado do controle.

| Intensidade | 0,1 | 0,3 | 0,5 | 0,75 | 1,0 |
|---|---|---|---|---|---|
| Taxa na tabela do modelo (mm/h) | 0,5 | 2,5 | 7,5 | 20 | 60 |

**`DropDensity`**: multiplica o número esperado de impactos de gotas por segundo e o depósito de microgotas
(`sim::GenerateImpacts`, `src/simulation/spawner.cpp`). As gotas criadas por segundo são limitadas pelo orçamento de
impactos da qualidade (tabela em `Visual.Quality`); a água dos impactos acima do orçamento vai para o campo de filme, na
proporção de `WaterAccumulation`. 0 desliga os impactos de gotas.

**`DropSize`**: escala linear do diâmetro das gotas depositadas; o volume é multiplicado por `DropSize` ao cubo.

**`SmallDroplets`**: quantidade da camada de microgotas (névoa de respingos, embaçado).
- Escala só a névoa que pousa: o depósito no gerador de impactos e as microgotas que uma película deixa ao secar.
- Até 2026-11-04 também multiplicava a cobertura na composição, e 2 deixava o vidro quatro vezes mais branco, não duas.
- Em qualquer valor, a cobertura fica em no máximo 55 %. Acima disso as microgotas se juntam em gotas que escorrem.
- Numa película acima de 4 µm, as microgotas se dissolvem nela até sumir em 12 µm, como as gotículas do rastro.
- Na água nova (`Visual.WaterLook = Reference`), desde a rodada 11, as mesmas regras num mapa próprio de cada vidro: ver
  `WaterLook` (seção 8.3). Dica do painel: "Quantidade de gotículas finas da chuva e dos respingos, que se acumulam onde pouca água
  escorre."

**`TrailDroplets`**: gotículas que uma gota deixa para trás ao escorrer. Elas têm de 0,2 a 0,8 mm, caem em lugares próprios de
cada gota e encolhem até sumir, uma a uma, no ritmo de `TrailLifetime`. Outra gota que passe as recolhe e deixa as suas, a palheta
as limpa, e só aparecem em vidro quase seco: acima de 4 µm de película elas se dissolvem nela. Água carregada ou recém-largada pela
palheta não deixa gotículas. Em 0, não há gotículas.

**`TrafficSpray`** (desde 2026-11-05): a água que um veículo na contramão joga no vidro na chuva.
- **Desativado nesta versão, desde 2026-11-09.** Com `kOncomingSprayParked` em `src/config/config.h`, o plugin trata o
  valor como 0 enquanto o recurso é refeito: dirigindo, a detecção confundia o cenário da beira da estrada com veículos. A chave
  continua no cfg e no painel, que mostra "desativado nesta versão". Ver as notas de desenho, "Situação".
- O plugin acha os veículos pela profundidade da cena e calcula a água que eles levantam da pista: mais de um caminhão, quanto
  mais rápido e mais perto ele passa, e quanto mais água há na pista.
- Essa água vira uma lâmina d'água simulada no para-brisa (e, pela borda, no vidro da porta do lado dele): ela escorre com o vento
  e a gravidade, se parte em gotas e em filetes, distorce a vista por refração e tira a visão até a palheta limpar. As gotas de
  chuva que caem sobre ela entram nela. Não há névoa nem véu: a vista só muda pela superfície da água simulada.
- Depois da passagem a lâmina se rompe em contas e filetes em poucos segundos (num caminhão a 80 km/h, a metade do vidro do lado
  dele está seca de novo cerca de 5 s depois) e o vidro volta a ficar como só com chuva; a chuva que cai sobre a lâmina entra nela.
  O que a passagem tira da visão é a refração da água simulada e desfoca a cena; nada de névoa.
- Em 0, desligado: nem a sonda de tráfego roda. Em 2, o dobro.
- É a única chave desta funcionalidade; o resto (ganho da dose, tempos, tamanhos) são constantes do código
  (a arquitetura 10.7). O custo e a aparência foram medidos só no `rain_lab` (298 testes e a matriz de 176 execuções de 2026-11-09, os testes 2.7); nada disso foi visto no jogo.
- Estudo e números: as notas de desenho.

**`ImpactMarks`**: quanto cada gota guarda do impacto. Em 1, ela se espalha ao bater, em uma lâmina fina que recua em 100 ms,
e fica com ângulo de contato próprio, mais achatada quanto mais forte foi o impacto. No para-brisa quase vertical de um
caminhão parado, a chuva bate de raspão e a marca sai alongada ao longo do vidro; em velocidade, ela bate de frente e o
contorno fica recortado. A forma dura enquanto a linha de contato não se mexe: some quando a gota escorre, se funde ou é
levada pela palheta. Os 100 ms são estilização: o espalhamento real dura menos que um quadro.

Em velocidade, o impacto de frente deixa uma **lâmina** em vez de gota, de forma gradual entre cerca de 30 e 50 km/h numa
gota de 2 mm: uma camada fina e irregular, de milímetros a alguns centímetros de raio, que abre em um ou dois quadros,
escorre devagar com o ar e a gravidade, se rompe a partir da metade de seus 0,9 s de vida e é levada pela palheta. O contorno
é decidido por um ruído preso ao vidro, então muda enquanto ela se espalha. A água dela vai para a película. A altura
desenhada é maior que a física, porque uma camada real de micrômetros quase não desvia a luz. A palheta corta a lâmina na
própria linha enquanto passa e leva uma gota com a água dela na frente, junto com o resto do que empurra.

Corpos de água acima de 6 µL são desenhados mais achatados, com o contorno preso aos defeitos do vidro: mudam de forma enquanto
andam e deixam de parecer uma lente grossa. Em 0, as gotas nascem como antes, redondas e iguais, nas mesmas posições, sem
lâminas. Física: as notas de desenho.

**`Gravity`**: escala a gravidade aplicada à água (`MotionInputs::gravityScale`, `src/simulation/environment.cpp`). 0 =
a água não escorre por gravidade.

**`WindInfluence`**: escala o vento ambiente (`[Weather] WindSpeed`, `WindDirection`, `Gustiness`) no ar relativo ao
caminhão e no termo de turbulência dos impactos. Muda o escoamento de ar sobre o vidro e também o ângulo e a taxa com que
a chuva atinge cada vidro.

**`SpeedInfluence`**: escala a contribuição da velocidade do caminhão no ar relativo
(`ar relativo = vento × WindInfluence − velocidade × SpeedInfluence`). 0 = andar não cria vento sobre o vidro nem inclina
a chuva.

**`Adhesion`**: retenção da água no vidro. A força de retenção da física é multiplicada por `Adhesion / 0,75`, então 0,75
é a referência (fator 1). Menor = a água escorre antes, como num vidro com tratamento repelente. O comentário do arquivo
chama 0,75 de "clean glass" e a dica do painel de "weathered glass"; no código o efeito é o mesmo.

**`SurfaceTension`**: tensão superficial relativa à da água (0,8 = água). O coeficiente usado é
0,0728 N/m × `SurfaceTension / 0,8`, e o ângulo de contato cresce com o valor. Maior = gotas mais redondas e altas.

**`TrailLifetime`**: segundos que um rastro típico continua molhado. A evaporação do filme é proporcional a
`2 / TrailLifetime` e também depende da umidade e do ar sobre o vidro.

**`Evaporation`**: velocidade de secagem. A evaporação das gotas e da camada de microgotas é multiplicada por
`1 + 40 × Evaporation`. A umidade do modelo fica alta enquanto chove e cai depois que a chuva para, então a secagem
acelera com o tempo.

**Visibilidade.** A película engrossa com a água que chega ao vidro antes de virar gota: 12 µm mais 1,2 µm por µm/s de água. Borrão e véu só começam acima de 6 µm, e o borrão é definido em minutos de arco, igual em qualquer resolução. Assim a garoa fica limpa, e a chuva forte tira a visão, muito mais sem palheta. A velocidade pesa: num para-brisa quase vertical, chega cerca de 20 vezes mais água a 90 km/h do que parado. Medições: as notas de desenho.
- **Depois de cada passada (desde 2026-11-04):** o borrão da película cresce de zero até o valor normal em `kSheetJoin` = 1,5 s (`shaders/composite.hlsl`). A água que cai no vidro recém-limpo ainda são gotas soltas; só a lâmina contínua desfoca.
  - É uma escolha visual: a palheta no rápido volta em cerca de 1 s.
  - Onde a palheta não passa, ou com o limpador desligado, o borrão continua como antes.
  - Motivo: numa tempestade a 80 km/h, a película passava de 6 µm em cerca de 0,2 s depois da passada, e o vidro ficava borrado mesmo com o limpador no mais rápido.
- **`DropSize` e a película:** a água das lâminas dos respingos que vai para a película agora é a da chuva, sem o fator `DropSize`³. Com `DropSize=3`, ela entrava 27 vezes maior.
- **Medido no `rain_lab`** (cenário `storm`, `Experimental`, 1080p, `tools/vis_metric.py`), detalhe de 10′ que sobrevive, em média:

  | Configuração | Antes | Depois |
  |---|---|---|
  | do usuário (`DropDensity=3`, `DropSize=3`) | 29,9 % | 40,0 % |
  | tamanho e densidade padrão | 45,3 % | 47,3 % |

**`WaterAccumulation`**: multiplica o depósito de filme (a água acima do orçamento de gotas e parte do fluxo de
microgotas). 0 = sem formação de filme.

**`RandomSeed`**: `Auto` ou um inteiro de 0 a 4294967295. Resolvida uma única vez, quando o renderizador da chuva é
criado (`RainSystem::Init`, no primeiro `Present` da janela do jogo), por `ResolveSeed`: com `Debug.FixedSeed=true` vale
`Debug.DebugSeed`; senão, o inteiro de `RandomSeed`; senão (`Auto`), uma semente tirada do relógio. A semente em uso
aparece no log (`Rain random seed <n>`). Alimenta o gerador de impactos e as rajadas de vento. Mudanças só valem na
próxima vez que o jogo for iniciado. O campo "Random seed" do painel (confirmar com Enter) não valida o texto: um texto
inválido é gravado e, na leitura seguinte, gera aviso e volta a `Auto`.

### 8.3 `[Visual]`

| Chave | Tipo | Valores | Padrão | Painel (aba Visual) |
|---|---|---|---|---|
| `Refraction` | float | 0 a 2 | `1` | "Refraction Strength" (aba GRÁFICOS > CHUVA) |
| `Distortion` | float | 0 a 2 | `0.5` | "Distortion" (aba GRÁFICOS > CHUVA) |
| `Reflection` | float | 0 a 2 | `0.5` | "Reflection" (aba GRÁFICOS > CHUVA) |
| `Specular` | float | 0 a 2 | `0.7` | "Specular" (aba GRÁFICOS > CHUVA) |
| `WetGlass` | — | **aposentada desde 2026-11-09** | — | removida do painel (pt e en) |
| `NightGlare` | float | 0 a 2 | `0.5` | "Night Glare" (aba GRÁFICOS > CHUVA) |
| `LensBlur` | float | -3 a 2 | `-1` | "Desfoque na gota" (aba GRÁFICOS > CHUVA) |
| `WaterSmoothness` | float | 0 a 1,5 | `0.5` | "Suavidade da água" (aba GRÁFICOS > CHUVA) |
| `EdgeSoftness` | float | 0 a 1 | `0.5` | "Borda das gotas" (aba GRÁFICOS > CHUVA) |
| `FocusBlur` | float | 0 a 1 | `0.1` | "Focus Blur" (aba GRÁFICOS > CHUVA) |
| `VehicleSpray` | float | 0 a 2 | `0` | "Spray de outros veículos" (aba GRÁFICOS > CHUVA) |
| `Quality` | enum | `Low`, `Medium`, `High`, `Ultra`, `Experimental` | `Ultra` | "Quality" (aba GRÁFICOS > QUALIDADE) |
| `DynamicQuality` | bool | `true`/`false` | `false` | "Dynamic Quality" (aba GRÁFICOS > QUALIDADE) |
| `GpuBudgetMs` | float (ms) | 0.25 a 10 | `1` | "GPU budget" (só aparece com "Dynamic Quality" ligado) (aba GRÁFICOS > QUALIDADE) |
| `BusPassengerWindows` | bool | `true`/`false` | `false` | "Janelas dos passageiros" / "Passenger windows" (aba GRÁFICOS > JANELAS, cartão JANELAS COM ÁGUA) |
| `WaterLook` | enum | `Reference`, `Classic` | `Reference` | "Aparência da água" / "Water look": **Newest** (`Reference`, a água nova) / **Legacy** (`Classic`, a água antiga); os dois nomes são iguais em todos os idiomas (aba GRÁFICOS > CHUVA, primeiro controle) |

As seis primeiras chaves ativas (da tabela, sem a aposentada `WetGlass`; eram sete até 2026-11-09) são lidas a cada quadro em `RainSystem::Impl::Compose` e passadas a `shaders/composite.hlsl`.

**`Refraction`**: força do efeito de lente das gotas; escala o deslocamento da imagem vista através de cada gota
(refração de Snell com n = 1,333, calculada no shader). Pela dica do painel, 1 = refração física; o padrão 0,75 a
atenua.

**`Distortion`**: escala o desvio, como de um prisma, causado pelas variações de espessura do filme e dos rastros.

**`Reflection`**: peso da reflexão de Fresnel da cabine (escura) na superfície das gotas.

**`Specular`**: brilho de luzes fortes vistas através das gotas.

**`WetGlass` (aposentada desde 2026-11-09)**: era o embaçado do vidro coberto por filme de água (o desfoque crescia com a
espessura do filme multiplicada por `WetGlass`). Decisão do usuário em 2026-11-09: "somente as gotas devem ser suficiente
para reduzir a visibilidade". O véu da película de fora não existe mais: em `RainSystem::Impl::Compose`, `k.optics2.x = 0`,
então `filmVeil` é falso em `shaders/composite.hlsl` (sem desfoque da película, sem prisma, sem gotículas de película,
sem espalhamento). A chave é lida e ignorada, como `Glass.InteriorFov` (`kRetired` = `{{"Glass","InteriorFov"},
{"Visual","WetGlass"}}` em `src/config/config.cpp`): um `.cfg` antigo que a tenha carrega sem aviso e sem efeito, e o próximo
salvamento a retira. `Visual.SmallDroplets` (microgotículas) não mudou. Status: COMPILADO; rodou no jogo nas sessões 142n
a 142w sem verificação sobre isso, e o aspecto nunca foi julgado em imagens.

**`NightGlare`**: halo em volta de fontes de luz fortes vistas pelo vidro molhado. Usa o brilho da própria imagem do jogo;
não acrescenta luz.
- Só age com a cena escura: inteiro abaixo de luminância média 0,02 (linear), nada acima de 0,05.
- De dia o céu inteiro passava do limiar, e o halo somava um véu branco à névoa: +0,026 de clareamento no `rain_lab`, `vis_50_90_off`.

**`FocusBlur`**: desfoque da água quando os olhos estão focados na estrada. O raio do disco de desfoque no vidro é
`FocusBlur × 2,5 mm`. 0 = gotas nítidas, como numa câmera; 1 = disco do tamanho aproximado da pupila (comentário do
código). O padrão do código é 0,1 (`src/config/config.h`).

**`VehicleSpray`** (desde 2026-11-17): a água que o veículo à frente levanta da pista e joga no vidro, conforme o tamanho
dele (mais de caminhões e ônibus), a velocidade e a proximidade. Está na aba GRÁFICOS > CHUVA, no cartão "SPRAY DOS VEÍCULOS".
- Padrão `0` = desligado: nada disso roda. `1` é o nível físico estimado e `2` o dobro.
- Só vale na aparência NOVA da chuva (`WaterLook=Reference`); na antiga o painel mostra "só na aparência nova da chuva".
- A detecção do veículo à frente ainda não existe nesta versão: por enquanto só o veículo de teste do harness (`override lead`).
- A linha de `TrafficSpray` saiu do painel (a antiga página CHUVA); a chave continua no cfg e o spray da contramão continua
  estacionado (`kOncomingSprayParked`).

**`Quality`**: tamanho da simulação e número de amostras da composição. Valores de `PresetFor()`
(`src/graphics/rain_system.cpp`) para o para-brisa:

| `Quality` | Gotas (capacidade) | Campo de filme e microgotas | Mapa de altura | Orçamento de impactos/s | Subpassos máx. por quadro | Amostras por pixel molhado |
|---|---|---|---|---|---|---|
| `Low` | 8192 | 512 × 256 | 1024 × 512 | 900 | 2 | 3 |
| `Medium` | 16384 | 768 × 384 | 1536 × 768 | 1500 | 3 | 5 |
| `High` | 32768 | 1024 × 512 | 2048 × 1024 | 2200 | 3 | 6 |
| `Ultra` | 65536 | 1024 × 512 | 2560 × 1280 | 3000 | 4 | 8 |
| `Experimental` | 131072 | 1536 × 768 | 3072 × 1536 | 4500 | 4 | 12 |

As janelas das portas usam metade das gotas e do orçamento de impactos, com mapas mais grossos (em `Ultra`: 32768
gotas, campo 512 × 384, mapa de altura 1280 × 960); vidro de teto e janelas inferiores usam um quarto (em `Ultra`: 16384
gotas, campo 256 × 256, mapa de altura 640 × 640, como registrou o log da sessão 10)
(`RainSystem::Impl::CreateSimResources`). Os recursos de GPU dos seis vidros são criados juntos, com qualquer valor de
`Glass.SideWindows` e `Glass.OtherWindows`; um vidro inativo só deixa de ser simulado e desenhado. Mudar a qualidade
recria os buffers de todos os vidros e a água recomeça do zero. Custo medido só com `Ultra` (seção 1.2); as demais
qualidades não foram medidas.

**`DynamicQuality`** (IMPLEMENTADO e COMPILADO; não validado no jogo): com `true`, `RainSystem::OnPresent` compara o
tempo total de GPU do plugin (simulação mais composição) com `GpuBudgetMs` enquanto a água está visível. Acima de
1,2 × o orçamento por 5 s seguidos, desce um nível; abaixo de 0,6 × o orçamento por 60 s seguidos, sobe um nível, nunca
acima de `Quality`. Cada mudança recria a simulação (a água recomeça) e é registrada no log como
`Dynamic quality: GPU <x> ms for a <y> ms budget -> quality <nível>`. Desligar volta para `Quality`.

**`GpuBudgetMs`**: orçamento, em ms por quadro, usado só por `DynamicQuality`. Referência medida em `Ultra` (seção
1.2): 0,286 ms no `rain_lab` com o para-brisa; no jogo com 3 vidros, de 0,52 a 0,59 ms (2026-10-27/28), de 0,396 a
0,750 ms (sessão 9) e de 0,376 a 0,525 ms (sessões 10 e 11). Com o padrão de 1 ms, nenhuma dessas medições passaria do
limite de descida (1,2 ms).

**`BusPassengerWindows`** (desde 2026-11-13; IMPLEMENTADO, COMPILADO e TESTADO nos testes unitários, não validado no jogo):
com `true`, as janelas dos passageiros de um ônibus (o painel de salão de cada lado, `sim::kLeftSalonWindow` e
`kRightSalonWindow`, montado com os painéis de chuva do próprio jogo naquele lado, seção 14.28 de a arquitetura)
recebem a água simulada do plugin. Isso custa tempo de GPU: cerca de 1 ms de simulação no MAN Lion's Coach olhando para o
salão. O padrão é `false` (pedido do usuário em 2026-11-13: o jogador escolhe ativar). Também exige `Glass.OtherWindows=true`;
com `OtherWindows=false` o salão não é simulado mesmo com esta chave ligada (o painel avisa).

Com o salão não simulado:

- os recursos de GPU dos dois painéis de salão não existem (liberados na hora quando a chave é desligada, em
  `RainSystem::ApplyConfig` e em `OnPresent`, por `ReleaseSalonResources`); nenhuma simulação nem composição roda neles;
- as gotas do próprio jogo aparecem nesses vidros em vez de deixá-los secos. Com `Glass.GameDrops=Hide` o plugin deixa de
  fora todos os draws de gotas do jogo na cabine; agora um draw que carrega a textura de estado de gotas de um painel do
  salão fica (`FrameTracker::keepGameDrop` → `RainSystem::KeepGameDropDraw`). Cada painel do jogo tem as suas três texturas
  128 × 128 de estado das gotas no vertex shader do draw; a leitura de volta das constantes de cada draw diz que painel ele
  desenhou, e as texturas daquele draw são anotadas como do salão ou não (`src/simulation/salon_drops.h`). Os painéis do salão
  são os que o formam atrás do motorista e, à frente dele, os que ficam fora do retângulo da janela da porta (menos de 10 %
  da área sobre ele), como a janelinha acima da porta do MAN;
- o salão continua sendo localizado (`UpdateSalonPanes`), então o corte do vidro deslizante da janela da porta do motorista
  fica igual ao de antes; para-brisa, janelas das portas e caminhões não mudam.

Limites conhecidos: só os 10 primeiros draws de gotas de cada quadro têm as constantes lidas (`kGameSlots`); um painel do
salão que nunca aparece entre eles fica sem as gotas do jogo (seco). Como a identificação é pela textura, um painel visto uma
vez entre os 10 primeiros continua reconhecido depois em qualquer posição. Se o jogo trocar uma textura de painel (um pool),
a próxima leitura corrige em poucos quadros e o log registra a troca. O log mostra `Bus passenger windows: ...` a cada mudança
da chave e `Salon windows not simulated: the game's own drops shown on its pane ...` para cada painel do salão reconhecido.

**`WaterLook`** (desde 2026-11-16; IMPLEMENTADO, COMPILADO, TESTADO e rodado no ETS2 em sessões A/B, e427 e e428; o veredito do
usuário sobre a segunda rodada está pendente): qual água o vidro recebe. `Reference` ("NOVA" no painel, o padrão) é a **água de
referência** (a arquitetura 26.6): a simulação e o material do visual de referência refeitos em código nosso - gotas
que grudam, soltam e deixam rastro que seca em manchas, contas escuras contra o claro e faíscas na cor das lâmpadas à noite, água
grossa em chuva forte. É outra simulação, não só outra pintura: na troca a água do vidro recomeça. `Classic` ("CLÁSSICA") é a
aparência de até a 0.2.0, com a simulação própria de cada vidro. Pedido do usuário (2026-11-16): "ter como escolher entre a nova
e a antiga".

Na `Reference` as chaves de `[Rain]` agem assim: `Intensity`, `Gravity`, `WindInfluence` e `SpeedInfluence` como sempre (são as
forças e a chuva; desde a rodada 11 a intensidade também decide os tamanhos com que as gotas nascem: garoa quase só gotas finas, a
tempestade acrescenta gotas grandes); `DropDensity` e `DropSize` de forma suave nas gotas (raiz cúbica e raiz quadrada); `Adhesion`
segura as gotas no lugar; `TrailLifetime` é o tempo do rastro; `Evaporation` encurta a vida da gota.
- **`SmallDroplets`** (desde a rodada 11, a arquitetura 26.6): as **microgotas de verdade** num mapa próprio de cada vidro - as
  gotas da chuva pequenas demais para serem gotas (abaixo de 0,7 mm) e as gotículas dos respingos pousam onde não há água, ficam e
  se acumulam onde pouca chuva bate e pouca água escorre, as gotas que escorrem e a palheta as levam, e secam (as finas primeiro).
  O valor multiplica o que pousa, em linha reta como na clássica (2 = o dobro); 0 = nenhuma da chuva. Até a rodada 10 era a
  densidade de um padrão fixo aceso em todo vidro seco (as "estéticas"). `DropDensity` também multiplica o que pousa, em linha reta
  (as gotas continuam com a raiz cúbica).
- **`TrailDroplets`**: um rastro que seca fino vira gotículas (de 0,45 mm × o valor); 0 = nenhuma.
- **`Evaporation`**: a secagem das microgotas também durante a chuva (com a umidade alta, devagar: cerca de 90 s no padrão).
`SurfaceTension` não age (não há fusão de gotas nessa simulação). `Visual.Quality` define o tamanho do mapa de água e quantas
gotas cabem. As estatísticas de gotas e mililitros do painel ficam em zero. Nas sessões de teste, `override look 0|1|2` passa por
cima desta chave (1 = a pintura da referência sobre a nossa água, só para testes).

### 8.4 `[Weather]`

| Chave | Tipo | Valores | Padrão | Painel (aba Environment) |
|---|---|---|---|---|
| `RainSource` | enum | `Game`, `Manual` | `Game` | "Rain source" |
| `ControlGameWeather` | bool | `true`/`false` | `false` | "Control game weather" |
| `WeatherPreset` | enum | `Auto`, `Clear`, `Cloudy`, `Rain`, `Storm`, `Custom` | `Auto` | botões Rain, Clear, Cloudy, Storm, Custom e Auto |
| `WindSpeed` | float (m/s) | 0 a 30 | `3` | "Wind speed" |
| `WindDirection` | float (graus) | 0 a 360 | `225` | "Wind direction" |
| `Gustiness` | float | 0 a 1 | `0.35` | "Gustiness" |
| `WindFollowsRain` | bool | `true`/`false` | `true` | "Acompanhar a chuva" (VENTO E AR) |
| `StormWind` | float (m/s) | 0 a 20 | `8` | "Vento na tempestade" (VENTO E AR) |
| `RainTransition` | float (s) | 0 a 300 | `25` | "Rain transition" |

**`WindFollowsRain`** e **`StormWind`**: com `WindFollowsRain`, o vento ambiente acompanha a chuva sem ajuste manual.
Em chuva fraca e moderada (intensidade até 0,6) nada muda: o vento é a base. Acima disso, a velocidade média passa a
ser `WindSpeed + StormWind × s`, com `s = ((intensidade − 0,6) / 0,4)²`: com `StormWind` 8, isso dá +1,1 m/s em chuva
forte (0,75), +3,9 a 0,88 e +8 numa tempestade (1). A intensidade é a da chuva em uso, suavizada por `RainTransition`.
As rajadas sobem de `Gustiness` até a metade do caminho para 1 na tempestade, na mesma proporção `s`. Na chuva forte
também vêm lufadas lentas, que sobem e baixam até ±35 % × `s` ao longo de cerca de um minuto. A direção continua sendo
`WindDirection`. Desligado, o vento é só `WindSpeed`, `WindDirection` e `Gustiness`.

**`RainSource`**: `Game` usa a intensidade do clima do jogo lida da memória (`GameMemory::WeatherRainIntensity`), porque o
SDK de telemetria não tem canal de clima; as posições na memória são localizadas por assinaturas de bytes no
`eurotrucks2.exe`, numa thread de fundo, ao iniciar. Sem essa leitura, vale `Rain.Intensity` (ver essa chave). `Manual`
usa sempre `Rain.Intensity`. A aba Debug mostra a fonte em uso: `game`, `manual` ou `override` (este último vem do test
harness). Na sessão 9 as leituras da memória foram encontradas (`environment=true rainAtVehicle=true`, seção 1.2) e,
cerca de 40 s depois de `g_set_weather 1 i` enviado pelo console do harness, a fonte era `game` com intensidade 0,01. A
resposta da água a uma chuva do jogo já estabelecida não foi medida.

**Clima no painel, desde 2026-11-17** (pedido do usuário: "Remove esse game weather e só coloca as opções Clear, Cloudy, Rain e
Storm"). O cartão CLIMA da página CHUVA tem só quatro botões, e cada clique (`Plugin::ApplyWeatherPreset`):
- põe `RainSource=Manual` e `Intensity` no valor do preset: `Clear` e `Cloudy` 0, `Rain` 0,50, `Storm` 1,00;
- manda ao jogo o céu: `Clear` e `Cloudy` com `uset g_bad_weather_factor 0`, `g_set_weather 0` e `g_set_skybox` 0 ou 5;
  `Rain` e `Storm` com `uset g_bad_weather_factor 1`, `g_set_weather 1` e um `g_set_skybox` sorteado entre 0 e 9 a cada clique
  (nunca o mesmo duas vezes seguidas). Os índices de céu de cada conjunto de tempo do jogo não foram lidos: dez foi escolhido
  porque os presets antigos usavam 3 e 9 e o save do usuário aceitou 20 (HYP para outros climas).

Mexer na barra de intensidade depois grava `WeatherPreset=Custom`, e o cartão mostra PERSONALIZADO. Em multiplayer nenhum
comando vai ao jogo; o preset só ajusta a água do plugin. Em `g_set_weather`, número par = tempo bom e ímpar = tempo ruim;
`g_bad_weather_factor` evita que o jogo sorteie o outro estado logo em seguida.

Com `RainSource=Manual` (a arquitetura seção 15):
- a chuva do jogo fica **na intensidade de `Intensity`**, 0 incluído, de modo que `Clear` e `Cloudy` mantêm o jogo seco mesmo se
  ele sortear tempo ruim. No log: `Weather: the game's rain follows the manual intensity (...)`;
- a partir de 0,05 (e até cair abaixo de 0,03) o plugin pede tempo ruim e o mantém com `g_bad_weather_factor 1`. Se em 6 s de
  jogo não chover (região cujo clima não tem chuva), pede o clima padrão (`g_set_climate default`). Se a chuva parar, pede de novo;
- abaixo de 0,03 pede tempo bom e devolve a chance padrão (0,07), ou 0 com `Clear` e `Cloudy`.

**`ControlGameWeather`** (`[Weather]`): saiu do painel em 2026-11-17 e não é mais lido para nada; a chave pode ficar no arquivo.
**`WeatherPreset`**: o último preset clicado (`Clear`, `Cloudy`, `Rain`, `Storm`) ou `Custom`; `Auto` de arquivos antigos conta
como nenhum.

**`WindSpeed`**, **`WindDirection`**, **`Gustiness`**: vento ambiente do próprio plugin (`sim::WindModel`,
`src/simulation/wind_model.cpp`); o SDK não informa vento. `WindSpeed` em m/s. `WindDirection` é a direção de onde o
vento sopra, na convenção meteorológica (0 = norte, 90 = leste), no referencial do mundo do jogo. `Gustiness` cria
rajadas por ruído suave (períodos de cerca de 6 s e 1,5 s, segundo o comentário do código) que aumentam a velocidade mais
do que a reduzem e fazem a direção oscilar até ±18° × `Gustiness`. O vento entra no ar relativo multiplicado por
`Rain.WindInfluence`. As três chaves são aplicadas em `RainSystem::ApplyConfig`: na inicialização, em cada gravação pelo
painel (ao soltar o slider) e em cada recarga.

**`RainTransition`**: suaviza as mudanças de intensidade, de qualquer fonte. A constante de tempo é `RainTransition / 3`
(mínimo de 0,05 s), então depois de `RainTransition` segundos cerca de 95% da mudança aconteceu. Com o jogo pausado a
transição não avança.

### 8.4.1 A agenda de chuva: `RealisticRainSchedule.cfg` (desde 2026-11-16)

A agenda diz em que horários e dias chove, de que tipo e com que força, com uma variação para mais e para menos
(a arquitetura seção 28; plano em `research/CONTROLE_CLIMA_PLANO.md`). Ela fica num **arquivo próprio**,
`RealisticRainSchedule.cfg`, na mesma pasta do `RealisticRainPlugin.cfg`.

- **Por que um arquivo à parte:** uma versão antiga do plugin que grave o `.cfg` apagaria uma seção que não conhece; o
  arquivo da agenda ela nunca toca.
- **Sem o arquivo**, a agenda está desligada e nada muda. O instalador nunca distribui nem sobrescreve esse arquivo.
- O arquivo é relido sozinho quando muda no disco (com `HotReload`), gravado de forma atômica, e reescrito uma vez quando
  `Seed=Auto`, para guardar a semente sorteada.
- Uma chave desconhecida vira aviso no log. Um valor ilegível desliga só aquela chuva, com a linha no aviso. Um número
  fora da faixa é limitado.

`[Schedule]`:

| Chave | Valores | Padrão | O que faz |
|---|---|---|---|
| `Version` | 1 | 1 | Versão do formato. |
| `Enabled` | true/false | false | Liga a agenda. Ligada, ela comanda o clima do jogo (só um jogador; nunca com TruckersMP nem no Convoy), sem depender de `ControlGameWeather`. |
| `Clock` | `Game` / `PC` | `Game` | `Game`: o relógio do jogo, o da tela dele (dormir, balsa e trem andam com ele; 1 h de jogo ≈ 3 min reais na estrada e ≈ 20 min parado ou na cidade). `PC`: o relógio do computador (minutos reais; não acompanha o dia e a noite do jogo). |
| `OutsideSlots` | `Dry` / `Game` | `Dry` | Fora dos horários: `Dry` mantém seco (tempo bom e a chuva do jogo segurada em 0; a escolha do usuário em 2026-11-16); `Game` deixa o clima do próprio jogo decidir. |
| `Seed` | número ou `Auto` | `Auto` | Semente da variação. `Auto` sorteia uma e grava no arquivo, para a semana não mudar ao reiniciar o jogo. |

Uma seção `[Slot.N]` por chuva (até 32):

| Chave | Valores | Padrão | O que faz |
|---|---|---|---|
| `Id` | 1 a 16 dígitos hex | feito do nome da seção | Identidade estável: a variação sorteada segue o `Id`, não a posição na lista. |
| `Name` | texto | vazio | Nome opcional. O painel não tem campo de texto: ele nomeia a chuva pelo conteúdo. |
| `Enabled` | true/false | true | Liga esta chuva. |
| `Days` | `Mon,Tue,...`, `All`, `Weekdays`, `Weekend` | `All` | Dias da semana em que ela começa. Aceita também abreviações em português (`seg,ter,...`). |
| `Start`, `End` | `HH:MM` | 17:00, 19:00 | Início e fim previstos. Um `End` que não seja depois do `Start` termina no dia seguinte (a chuva pertence ao dia em que começa). |
| `Type` | `Drizzle`, `Steady`, `Shower`, `Storm` | `Steady` | Garoa, contínua, pancada, tempestade: a forma da chuva (quanto o céu fecha antes, quão rápido sobe, onde fica o pico, quanto oscila). |
| `Intensity` | 0 a 1 | 0.4 | Nível no pico, na escala do plugin: 0,10 garoa, 0,30 fraca, 0,50 moderada, 0,75 forte, 1 tempestade. A oscilação vai para cima e para baixo dele. |
| `StartJitter` | 0 a 180 | 30 | ± minutos que o início pode variar (distribuição triangular: mais provável perto da hora marcada). |
| `DurationJitter` | 0 a 180 | 0 | ± minutos que a duração pode variar (nunca abaixo de max(10 min; 30 % da duração)). |
| `IntensityJitter` | 0 a 0,5 | 0 | ± fração do nível. |
| `Chance` | 1 a 100 | 100 | Em quantos por cento dos dias marcados ela acontece. |

A variação de cada dia é sorteada de (semente, `Id`, dia): o mesmo dia sempre dá a mesma chuva, recarregar o save não
muda nada, e mexer numa chuva não muda o sorteio das outras.

Exemplo:

```ini
[Schedule]
Version=1
Enabled=true
Clock=Game
OutsideSlots=Dry
Seed=1849203377

[Slot.1]
Id=a7f3
Enabled=true
Days=Weekdays
Start=17:30
End=19:00
Type=Shower
Intensity=0.7
StartJitter=30
DurationJitter=20
IntensityJitter=0.15
Chance=100
```

O painel edita esse arquivo na página **AGENDA** (a arquitetura seção 28): a chave geral, o relógio, a lista de chuvas e
o editor de cada uma. Tudo é feito com o mouse, e a agenda é gravada no fim de cada edição.

Status: IMPLEMENTADO. A lógica é COMPILADA e TESTADA (testes unitários). **Nada validado no jogo.**

### 8.5 `[Wipers]`

| Chave | Tipo | Valores | Padrão | Painel (aba Wipers) |
|---|---|---|---|---|
| `Source` | enum | `Telemetry`, `Manual`, `Off` | `Telemetry` | fora do painel desde 2026-11-17 (depuração) |
| `Speed` | enum | `Intermittent`, `Slow`, `Fast` | `Slow` | fora do painel desde 2026-11-17 (depuração) |
| `ResidueSource` | enum | `Game`, `Manual` | `Game` | "Blade residue" (desde 2026-11-17) |
| `Residue` | float | 0 a 1 | `0.5` | "Residue" (com `ResidueSource=Manual`) |
| `BladeWearSource` | enum | `Game`, `Manual` | `Game` | "Blade wear" |
| `BladeWear` | float | 0 a 1 | `0.5` | "Wear" |

Os limpadores são do próprio plugin: varrem a água simulada no para-brisa (só ele tem limpador). A geometria é um
layout genérico em tandem, ajustado ao tamanho do para-brisa (`sim::DefaultTandemLayout`,
`src/simulation/wiper_model.h`), com ritmo próprio, e não a das palhetas do caminhão: as palhetas simuladas não
coincidem com as do jogo, e fazê-las coincidir está pendente. Uso: `RainSystem::OnPresent`.

Em andamento: o rastreamento das palhetas reais do jogo. O módulo `src/simulation/wiper_tracking.*` acha as faixas das
palhetas em cada quadro (RANSAC) e, ao longo de uma varredura, o pivô, o alcance e o curso de cada braço. Ele está
TESTADO (3 testes em `tests/test_wiper_tracking.cpp`), mas no commit `7e7e645` ainda não está ligado à simulação e não
tem chave de configuração. Medido no jogo: as palhetas do jogo só se movem com o motor ligado, e a visualização
`Debug.View=Contact` as mostra (seção 1.2).

Física da palheta simulada (`shaders/sim.hlsl`; IMPLEMENTADO e COMPILADO, não validado no jogo): toda gota que a palheta
varre é carregada logo à frente da lâmina (raio de contato mais 3 mm), com a velocidade da própria palheta, e nenhuma
passa por baixo dela. Enquanto é carregada (flag `kDropCarried`), a gota recolhe a película do caminho, formando uma onda
de proa, e não se divide nem solta gotículas. Ela fica para trás quando a palheta inverte o curso ou quando escorrega
para fora da ponta da palheta. Atrás da palheta resta só a película residual (`shaders/fields.hlsl`, ver `Residue`).

**`Source`**: `Telemetry` usa o modo do limpador lido da memória do jogo quando disponível (posição da alavanca de 0 a 4:
desligado, intermitente, lento, rápido, mais rápido; o SDK só informa ligado ou desligado). Sem essa leitura, usa o
booleano `truck.wipers` do SDK com a velocidade de `Speed`. `Manual`: as palhetas simuladas varrem o tempo todo, na
velocidade de `Speed`, independentemente das palhetas do jogo. `Off`: nunca varrem. A aba Wipers mostra
"Telemetry wipers: on/off   game wiper mode: <n>". A leitura do modo está VALIDADO NO JOGO: nas sessões 10 e 11, com o
motor ligado e a alavanca do jogo no modo 2, o plugin leu o modo 2 e as palhetas simuladas passaram a `slow`.

**`Speed`**: usada só quando o modo não pode ser lido (`Source=Telemetry`) ou com `Source=Manual`. A posição "mais
rápido" só vem da leitura da memória.

**`Residue`**: película residual e desgaste das palhetas (`RainSystem::OnPresent`, `shaders/fields.hlsl` e
`shaders/common/streaks.hlsli`).
- Na faixa varrida a película fica limitada a 0,3 + 1,2 × `Residue` µm, e a camada de microgotas cai a 3%.
- **Desgaste:** cada palheta tem defeitos na borracha a cada 4 mm.
  - Cortes ficam fixos por caminhão.
  - Sujeira dura de 2 a 6 passadas.
  - Metade dos cortes só deixa risco num sentido.
- `Residue` é a parte dos pontos gastos. Mais desgaste acrescenta riscos sem mover os que já existem.
- **Teste unitário `Streaks_LinesPerPassFollowWear`:** média de 200 caminhões, numa palheta de 135 pontos (0,54 m).
  - Em 0, até 1 risco por passada.
  - Em 0,5, de 3 a 6.
  - Em 1, mais que o dobro de 0,5.
- **Como a composição desenha:** cada risco é uma linha de água ao longo do arco que o defeito percorre. Ela vira renda de
  gotículas depois de 0,3 a 1,5 s.
- **Quando o risco some:**
  - quando seca;
  - quando a película volta a cobri-lo (de 4 a 12 µm);
  - quando uma gota escorre por cima.
- **Dano da cabine (desde 2026-11-05):** `Residue` passou a ser a idade das palhetas, o que um caminhão consertado mantém.
  O desgaste da cabine que o jogo informa (`truck.wear.cabin`) se soma a ele, até o conserto
  (`src/simulation/blade_wear.h`, estudo em as notas de desenho). Com d = 1 − (1 − desgaste)²:
  - mais riscos: desgaste das linhas `Residue` + (1 − `Residue`) × d;
  - película residual de 0,3 + 1,2 × `Residue` + 5 × d^1,5 µm, e mais 10 × d^1,5 µm onde a borda empurrou água;
  - mancha: cristas finas dessa película ao longo do arco, que borram a vista na direção radial;
  - a partir de d ≈ 0,45, a ponta da palheta sai do vidro: até 1,5 cm parado e 5 cm a 90 km/h;
  - trepidação no vidro quase seco (garoa): faixas sem limpar paralelas à palheta;
  - vidro picado: gotinhas presas depois de cada passada.
  - Com desgaste 0 tudo volta ao que só `Residue` dá. Para testes, a aba Chuva da janela de testes (seção 9.1) e o comando
    `override cabinwear` do harness escolhem outro valor, que vale antes das chaves abaixo.

**`BladeWearSource` e `BladeWear` (desde 2026-11-11)**: o desgaste das palhetas como escolha do jogador, pedido por quem
quer o visual da palheta gasta sem danificar o caminhão (`sim::WearInUse`, `src/simulation/blade_wear.h`).
- `BladeWearSource=Game` (padrão): o desgaste é o dano da cabine que o jogo informa, como antes.
- `BladeWearSource=Manual`: vale `BladeWear` (0 palheta nova, 1 gasta ao máximo), qualquer que seja o estado do caminhão. O
  valor entra no lugar do dano da cabine nas fórmulas acima, então 0,6 dá o mesmo que uma cabine com 60 % de dano. Também
  serve para o contrário: um caminhão danificado com as palhetas em 0.
- Só a aparência muda: nada é escrito no jogo, e o dano do caminhão continua o que era.
- No painel, com `Game`, o controle "Wear" fica inativo e mostra o dano da cabine lido do jogo.
- Como toda chave de uma aba, não tem efeito enquanto a aba Wipers estiver em `General.DefaultTabs` (a aba "usando os
  padrões").
- Status: VALIDADO NO JOGO no ETS2 (sessão 158b, 5 PASS: com `Game` e cabine sem dano, dano das palhetas 0; com `Manual` em
  1, dano 1,000, desgaste das linhas 1,000 e película de 5,90 µm; em 0, dano 0; de volta a `Game`, 0). O visual de cada
  valor intermediário não foi julgado.
- A água de cada risco vem do registro da passada (`Debug.View=Wipe`).
- A chave não afeta as gotas: toda gota varrida é carregada, qualquer que seja o valor.

**O desgaste na água nova (`[Visual] WaterLook=Reference`, desde 2026-11-16, rodada 10, parte B; a arquitetura 26.6):** as
mesmas chaves (`Residue`, `BladeWearSource`, `BladeWear`, e `override cabinwear` nos testes), nenhuma chave nova, mas nada é
desenhado como risco: a palheta gasta remove menos onde a borracha falha e deixa água, que se comporta como água
(`shaders/common/fxw_wear.hlsli`).
- uma película que fica atrás da palheta onde ela passou por água (vidro seco não ganha película; mais grossa em faixas ao
  longo dela, entre as garras e no curso em que a borracha assentada para um lado empurra errado), limpa em segundos, cada
  faixa vira gotículas ao afinar, as finas primeiro; à noite estica as lâmpadas num risco de brilho ao longo da palheta e as
  gotículas fazem um halo (mais com `NightGlare`);
- filetes nos defeitos da borracha, que viram fileiras de contas em décimos de segundo e somem em 2 a 6 s (ou quando uma gota
  escorre por cima);
- trepidação no vidro quase seco (garoa, intermitente): faixas da água que já estava lá, paralelas à palheta;
- a ponta que sai do vidro (mais em velocidade, numa parte da varredura);
- pela qualidade (bom desempenho em todos os presets): em Low e Medium os filetes viram mais microgotas, sem fileiras de
  contas desenhadas; de High para cima as fileiras; só em Ultra e Experimental as faixas da película dobram um pouco a vista;
- com desgaste alto, um pedaço rasgado: uma faixa de 5 a 25 mm que a palheta não limpa.
- `Residue` 0 com desgaste 0: a palheta não deixa nada. Desde 2026-11-17 o padrão (`ResidueSource=Game`, cabine sem dano) também
  não deixa nada.
- Status: IMPLEMENTADO, COMPILADO, TESTADO (testes de unidade, bancada); não validado no jogo.

**`ResidueSource` e o resíduo como borrão (desde 2026-11-17)**. O usuário: "O blade residue (a mancha que fica para trás ...) tá
muito fraca mesmo no 1.00, quero que realmente fique umas marcas de borrado conforme vai desgastando (e coloca ela pra seguir o
dano da cabine também, ai o Blade residue também ganha opção de game ou manual)". Medido na conta: em 1,00 o resíduo dava 1,2 µm
de película (3,6 µm no curso torto), e a água nova só mostra a mancha acima de 2,5 µm.
- `ResidueSource=Game` (padrão): o resíduo segue o dano da cabine do jogo, com a mesma curva do desgaste (r = 1 − (1 − dano)²: 10 %
  de dano dá 0,19, 50 % dá 0,75); caminhão consertado, resíduo 0. `Manual`: vale `Residue`. No painel, com `Game`, o controle
  "Residue" fica inativo e mostra o resíduo em uso (`sim::ResidueInUse`, `src/simulation/blade_wear.h`).
- **Na água nova** o resíduo é só o rastro branco, a película do borrão (R1); as falhas são do desgaste (segunda rodada, mesmo dia: "Pq
  a opção Residue deixa falhas pra trás ao invés de deixar só aquele rastro branco que já deixa? As falhas são no Wear não? Mesmo com
  Wear em manual no 0 ainda tem falhas no Residue"). Com desgaste 0 o resíduo não deixa filetes nos defeitos da borracha
  (`BladeCondition::defectWear` = só o dano), não assenta a borracha (`setStrength` só pelo dano) e a película some sem virar
  gotículas (`smearBeads`, a parte da película que vem do desgaste, passada ao `FxTracesStep` como `beads`). A água clássica mantém as
  linhas do resíduo (`streakWear`).
- **Faixas de intensidade natural, sem cortes** (terceira e quarta rodadas, mesmo dia). O usuário primeiro: "com o Residue no Max e o
  Wear no 0, aquela faixa branca que fica para trás fica com uns pedaços faltando pelo dano da borracha"; depois de uma faixa uniforme:
  "quero aquelas faixas com diferentes intensidades de forma natural também, só pedi pra tirar aqueles cortes". A película do resíduo
  fica em faixas suaves de três tamanhos ao longo da palheta (`FxResidueBands`: uns 6 mm que mudam aos poucos a cada curso, 25 e 80 mm
  fixas para o caminhão), com espessura ±20 % (`FxSmearEven`: as faixas finas somem um pouco antes) e força de 0,35 a 1 do que a
  película mostra (`FxSmearShade`): faixas fortes e fracas em qualquer valor do controle, inclusive no 1, e nenhuma some. As faixas
  irregulares da borracha danificada (trechos quase sem película e outros com três vezes a média, `FxSmearProfile`) são do desgaste e
  entram na proporção da película que vem dele (`FxSmearProfileMix`, `FxSmearShadeMix`, `K.fxWear2.z` = `smearBeads`). Teste
  `FxwWear_TheResiduesBandsVaryWithoutGaps` (todo trecho visível em 0,5 e 1, diferença entre a faixa mais forte e a mais fraca acima
  de 0,5, nenhum salto acima de 0,2 de um milímetro para o outro).
- **Depositado sobre todo o vidro molhado** (mesma rodada): a película do resíduo era posta só onde a borda da palheta encontrava água,
  lida numa grade de uns 15 mm; na chuva moderada isso dava placas com buracos entre elas (bancada `wipers_blobs`, 1AD657E7 contra
  FFBAA51D). Agora a parte do resíduo cobre todo o vidro que a chuva molha (`FxSmearLaid`, `g_fpWear3.y` = `glassWet`: chuva a
  partir de 0,1 e fora da cobertura); a do desgaste continua seguindo a água na borda. Vidro seco (sem chuva chegando e sem água na
  borda) continua sem película. Teste `FxwWear_TheResiduesFilmCoversTheWetGlass`.
- **A força do rastro** (pedido: "pode aumentar ainda mais a intensidade do residue no 1.0 para deixar mais evidente o rastro
  branco"): em média, nos dois cursos e com o vidro molhado, 2,5 × smoothstep(0; 0,05; r) + 6 × r + 7,5 × r^8 µm sobre a de uma
  palheta boa (cerca de 3 µm em 0,1, 4 em 0,25, 5,5 em 0,5, 7,7 em 0,75 e 16 em 1, o máximo que o mapa guarda), somados aos 5 e
  10 × d^1,5 µm do dano da cabine (`smearUm`, `smearWetUm`; o curso torto da borracha assentada é descontado da média). Como a faixa
  aparece de 2,5 a 8,5 µm, a parte visível logo depois da passada (média das faixas) vai de 0,07 / 0,17 / 0,35 / 0,59 / 0,67 em 0,1 /
  0,25 / 0,5 / 0,75 / 1, com as faixas mais fortes inteiras no 1 (medido nas regras da passada, parado na garoa, sem desgaste),
  visível por 0,55 / 0,95 / 1,55 / 2,25 / 3,9 s. A luz leitosa também sobe com o resíduo (`kSmearHazeDefault` 0,4 × (1 + 0,5 × r): 0,6 em 1; `override wearhaze` ainda fixa
  o valor). Escalas anteriores do mesmo dia: 10 × r^0,7 (0,83 já em 0,5), 3 × r^0,25 + 11,5 × r^1,6 (0,67 em 1) e 4 × r^0,3 + 16 ×
  r^1,5 nas faixas da borracha (0,89 em 1, com buracos). Antes de tudo, em 1,00: 1,2 µm, abaixo do limiar.
- **Na água clássica** nada muda além da fonte: a película residual continua 0,3 + 1,2 × resíduo µm.
- Na água clássica o resíduo continua sendo a base do desgaste das linhas; na água nova, não (acima).
- Testes: `BladeWear_TheResidueFollowsTheCabinOrThePlayer`, `BladeWear_TheResidueIsTheSmear`, `BladeWear_TheResidueLeavesNoFailures`,
  `FxwWear_TheResidueShowsByItsNumber`, `FxwWear_TheResidueLeavesOnlyTheSmear`, `FxwWear_TheResiduesBandsVaryWithoutGaps`.
  Harness: `override residue <0..1>` / `override residue_config`.
- Status: IMPLEMENTADO, COMPILADO, TESTADO (testes de unidade); o visual não foi julgado no jogo.

### 8.6 `[Glass]`

| Chave | Tipo | Valores | Padrão | Painel (aba Glass) |
|---|---|---|---|---|
| `AutoCalibrate` | bool | `true`/`false` | `true` | "Auto calibrate" |
| `Distance` | float (m) | 0.4 a 2.5 | `1` | "Distance" |
| `Rake` | float (graus) | 0 a 60 | `12` | "Rake" |
| `Width` | float (m) | 0.8 a 3.5 | `2.3` | "Width" |
| `Height` | float (m) | 0.4 a 2 | `1.05` | "Height" |
| `Bottom` | float (m) | -1.5 a 0.5 | `-0.45` | "Bottom edge" |
| `CenterX` | float (m) | -1.5 a 1.5 | `0.55` | "Centre offset" |
| `CabinDepth` | float (m) | 0 a 5 | `1.6` | aba GRÁFICOS > JANELAS |
| `SideWindows` | bool | `true`/`false` | `true` | "Side windows" (aba GRÁFICOS > JANELAS) |
| `OtherWindows` | bool | `true`/`false` | `true` | "Roof and lower windows" (aba GRÁFICOS > JANELAS) |
| `UseGameGlass` | bool | `true`/`false` | `true` | aba GRÁFICOS > JANELAS |

Vidros simulados. O plugin tem seis posições de vidro (`sim::PaneSlot`): para-brisa, janelas das portas esquerda e
direita, vidro de teto e janelas inferiores das portas esquerda e direita. Cada vidro tem a sua própria simulação (gotas,
película, microgotas, impactos) e a sua física no próprio plano; no vidro de teto, quase horizontal, as gotas não têm
direção de descida. As janelas das portas dependem de `SideWindows`; o vidro de teto e as janelas inferiores, de
`OtherWindows`.

Como a geometria é usada. Cada vidro é um retângulo plano (`sim::GlassPlane`). O do para-brisa é definido por seis
valores: o plano cruza a altura dos olhos `Distance` metros à frente da posição padrão da cabeça do motorista (atributo
`head_position` da configuração do SDK), com o topo inclinado para trás `Rake` graus a partir da vertical; `Width` e
`Height` (medida ao longo do vidro) dão o tamanho; `Bottom` é a altura da borda inferior em relação aos olhos (negativo =
abaixo); `CenterX` é o deslocamento lateral do centro do vidro (+ = para a direita). Esses seis valores vêm das chaves
até a calibração medir o vidro (ver `AutoCalibrate`). As outras cinco posições são planos medidos no vidro do jogo; não
há chaves de geometria para elas. Na composição, cada pixel da tela é levado ao ponto correspondente do plano por uma
homografia (`sim::ScreenToGlass`, `src/simulation/glass_mapping.cpp`), e o buffer de vidro do jogo (`UseGameGlass`)
decide onde a água pode aparecer e a qual vidro cada pixel pertence. Nenhuma chave controla curvatura: no commit
`7e7e645`, cada vidro é simulado e desenhado como um plano.

**`AutoCalibrate`**: com `true`, a geometria é medida por caminhão. A calibração recomeça a cada nova configuração de
caminhão informada pelo SDK (troca de caminhão, carregamento), o que também zera as janelas medidas e limpa a água. Ela é
pedida a cada 0,5 s até 5 calibrações bem-sucedidas e depois a cada 3 s, só enquanto a água está visível e a
profundidade da cena é válida.

- Com o vidro do jogo (`UseGameGlass=true`): o buffer de vidro é reduzido a uma grade e separado em painéis planos
  (`sim::FindGlassPanes`, RANSAC seguido de mínimos quadrados, `src/simulation/glass_calibration.cpp`), classificados
  pela normal: voltado para a frente, para a esquerda, para a direita ou para cima. O maior painel voltado para a frente
  dá o para-brisa (`sim::FitWindshield`). `sim::MeasurePane` mede as outras posições, escolhidas por
  `SelectMainPanes`:
  - janela da porta: o maior painel lateral daquele lado cujo topo (percentil 90 da altura) fica a menos de 0,6 m
    abaixo do olho;
  - janela inferior da porta: outro painel lateral do mesmo lado, com o topo abaixo da base da janela da porta
    (percentil 10) mais 5 cm, e a até 0,3 m do plano dela; sem janela da porta na vista, com o topo a mais de 0,6 m
    abaixo do olho;
  - vidro de teto: o maior painel voltado para cima, a no máximo 1,5 m do olho.

  Os painéis laterais são separados pela altura em relação ao olho (a janela da porta chega perto da altura dos olhos),
  não pelo tamanho na tela. Todo vidro medido precisa estar entre 0,15 e 2,8 m do olho e ter de 0,15 a 3 m de
  comprimento e de 0,1 a 2 m de altura. Enquanto um lado não foi visto, a janela dele (da porta ou inferior) é o espelho
  da do outro lado (cabine simétrica em relação ao centro); o vidro de teto, centrado, não tem espelho. Estado:
  VALIDADO NO JOGO para o para-brisa e as janelas das portas (DAF XF Euro 6; valores na seção 1.2); vidro de teto e
  janelas inferiores TESTADO (testes unitários), sem validação no jogo.
- Sem o vidro do jogo: o método de reserva é a abertura na profundidade da cabine (`sim::CalibrateWindshield`). Ele mede
  só a extensão do para-brisa; o plano usa `Distance` e `Rake` do arquivo, porque a profundidade da cabine do ETS2 não é
  métrica (seção 1.2).
- Com o vidro do jogo, as bordas só crescem (desde a versão 0.1.2, também nas primeiras medições depois da primeira: uma
  borda escondida atrás do painel ou de uma coluna não encolhe mais o vidro). Exceção: a primeira vez que uma borda do
  para-brisa aparece no vidro do jogo, ela substitui a borda assumida ou espelhada do outro lado, mesmo para dentro (o
  para-brisa pode estreitar ao olhar para aquele lado), sem passar do vidro já visto; depois disso ela só cresce. A
  reserva pela abertura na profundidade ainda faz a média das medições. Depois de algumas medições o plano só se move diante de uma mudança clara, e só
  com o caminhão parado; com o caminhão andando, uma vista ainda pode aumentar as bordas, se o plano dela concordar com o
  medido e a câmera do jogo estiver alinhada com a modelada (isso exige as gotas do próprio jogo na tela). Quando a geometria muda, a água é remapeada para continuar
  no mesmo lugar do vidro.
- A linha "Windshield:" da aba Debug mostra a origem (`game glass`, `depth opening` ou `default`), as dimensões do
  para-brisa e as janelas conhecidas, cada uma `measured` ou `mirrored`.

Com `false`, a geometria das chaves vale a cada quadro e nenhuma janela é medida: janelas das portas, vidro de teto e
janelas inferiores ficam desligados, mesmo com `SideWindows=true` ou `OtherWindows=true`.

**`Distance`**, **`Rake`**, **`Width`**, **`Height`**, **`Bottom`**, **`CenterX`**: a geometria do para-brisa descrita
acima. Com `AutoCalibrate=true` são só a geometria inicial de cada caminhão, até a primeira calibração, e `Distance` e
`Rake` são o plano assumido pelo método de reserva; editá-las depois que o caminhão foi calibrado não tem efeito visível
até a próxima troca de caminhão. Com `AutoCalibrate=false` elas definem o para-brisa. Para comparação, o DAF XF Euro 6
mediu 1,01 m em todas as medições registradas, inclinação de 12,2 a 12,6° numa medição de 2026-10-27/28 e de 11,1° nas
sessões 10 e 11, e largura de pelo menos 2,25 m (de 2,26 a 2,35 m nas sessões 10 e 11; seção 1.2). `Distance` e `Rake`
também são lidas a cada calibração pelo método de reserva.

**Campo de visão (sem chave desde 2026-11-04)**: a água usa sempre o FOV da câmera do jogo. Ele vem da projeção lida
dos constant buffers do jogo (`sim::FindProjection`, um quadro examinado a cada 4, e desde 2026-11-10 a cada 16 enquanto a
"primeira vista" do jogo é confiável; IMPLEMENTADO e COMPILADO; a varredura encontrou a projeção no jogo, seção 1.2) e é
seguido quando o jogador o muda no jogo, o zoom interno incluído (desde 2026-11-10 o FOV de cada quadro é o da primeira
vista que o jogo escreve no começo das constantes; VALIDADO NO JOGO na sessão 142w, Volvo FH16 2012, ETS2 1.62.1; outros
caminhões e o ATS não foram vistos; a arquitetura seção 12). Medido no jogo: FOV
vertical da câmera principal de 59,84° nas configurações padrão. A aba Vidros mostra o valor em uso, só para leitura,
desde 2026-11-04 na convenção do menu do jogo: "Campo de visão: 100° no jogo (83,6° vertical)". O FOV do menu do banco é o
horizontal de uma imagem 4:3 (`2·atan(tan(v/2)·4/3)` a partir do vertical `v`): 100° no menu dão 83,6° vertical, e os 75° padrão
dão 59,84°. Antes o painel mostrava só o vertical, e o usuário via 84,4° com 100° no jogo. A primeira versão dessa linha mostrava o dobro (240° para os 120° do menu; conversão de radianos com 360/π em vez de 180/π), corrigida no mesmo dia. O `tools/panel_preview` aceita `--fov <graus verticais>`: com 104,8 mostra 120°, e com 59,84 mostra 75°. Com `projection unknown`, desde a versão 0.1.1 a água não é desenhada
(TROUBLESHOOTING, seção 6.8).
- Até 2026-11-04 havia `[Glass] InteriorFov`: acima de 1, esse valor substituía o FOV do jogo.
- O log de um tester tinha `InteriorFov=85` enquanto o jogo usava 38,96° e, depois, 83,6 a 83,9°. Com isso a água era desenhada com a câmera errada e escorregava em relação ao vidro e às palhetas.
- A chave virou "aposentada": um `.cfg` antigo que a tenha carrega sem aviso e sem efeito, e o próximo salvamento a retira (`kRetired` em `src/config/config.cpp`).

**`CabinDepth`** (só no arquivo): na composição, quando o teste por pixel com o vidro do jogo não está ativo
(`UseGameGlass=false`, vidro do jogo ausente no quadro, ou para-brisa ainda não ajustado ao vidro do jogo), um pixel só
recebe água se a superfície visível estiver atrás do plano do vidro e além de `CabinDepth` metros, com a profundidade
decodificada pela projeção da câmera principal. 0 desliga esse limite. No método de reserva da calibração é o limiar
"perto = cabine" (o código usa no mínimo 0,5 m). Como a cabine do ETS2 é desenhada com projeção e faixa de profundidade
próprias (seção 1.2), a profundidade decodificada dos pixels da cabine não é a distância real: a chave funciona como um
limiar entre cabine e mundo.

**`SideWindows`**: com `true`, as janelas das portas esquerda e direita são simuladas assim que a geometria delas é
conhecida (medida ou espelhada). Exige `AutoCalibrate=true` e `UseGameGlass=true`: a geometria das janelas só vem do
vidro do jogo, e a composição só desenha vidros além do para-brisa com o vidro do jogo. Cada janela da porta usa metade
das gotas e do orçamento de impactos do para-brisa, com mapas mais grossos (seção 8.3).

A água chega às janelas das portas por impactos diretos, por turbulência, pela esteira da cabine quando a janela está a
sotavento (gotas pequenas que o ar lento atrás da cabine traz de volta, a arquitetura 10.3) e, em forma simplificada, pelo para-brisa
(IMPLEMENTADO e COMPILADO; não validado no jogo). As gotas que o ar leva para fora pela borda lateral do para-brisa são
contadas na GPU (`shaders/sim.hlsl`). Alguns quadros depois, `RainSystem::OnPresent` as recria na borda dianteira da
janela da porta daquele lado, na altura em que saíram, já escorrendo para trás a 0,5 m/s: até 64 por lado e por quadro,
com o volume médio ±30%. O escoamento em volta da coluna A não é modelado. Com a janela da porta inativa, essa água se
perde.

Janela abaixada (a composição detecta onde o vidro termina, a água acompanha o vidro e a borracha da porta a limpa):
IMPLEMENTADO e COMPILADO. Na sessão 10 a detecção registrou `Side window (left window): glass lowered (0.34 m down)`, com
a janela esquerda abaixada no save de teste; o comportamento da água nessa janela não foi validado. Só as janelas das
portas abrem; o vidro de teto e as janelas inferiores não.

Com `false`, as janelas das portas não são simuladas nem desenhadas; o vidro de teto e as janelas inferiores dependem só
de `OtherWindows`. A água de uma janela desativada é descartada, e ela volta limpa quando reativada. Custo medido com 3
vidros na seção 1.2.

**`OtherWindows`**: com `true`, também simula o vidro de teto e as janelas inferiores das portas quando a calibração os
encontra no vidro do jogo (critérios em `AutoCalibrate`), ou seja, quando o caminhão os tem. Tem as mesmas exigências de
`SideWindows` (`AutoCalibrate=true` e `UseGameGlass=true`), mas não depende dela. Cada um desses vidros usa um quarto das
gotas e do orçamento de impactos do para-brisa, com mapas menores (seção 8.3). Eles não abrem e não recebem a água que
sai do para-brisa. Com `false`, não são simulados nem desenhados, e a água deles é descartada. Os recursos de GPU dos seis
vidros são criados na inicialização com qualquer valor desta chave. Painel: "Roof and lower windows" (aba Glass). Estado:
a classificação desses vidros está TESTADO (testes unitários de calibração); a simulação e o desenho estão IMPLEMENTADO e
COMPILADO, sem validação no jogo, porque o DAF XF Euro 6 dos testes não tem esses vidros; custo não medido.
- **Primeira vista (desde 2026-11-04):** um vidro só passa a ser simulado depois que a calibração o mede numa vista parada, e a água começava do zero. O usuário viu o vidro de teto demorar a mostrar gotas.
  - Agora todo vidro que começa a ser simulado com chuva já nasce com os impactos de 4 s de chuva (`kWarmStartSeconds` em `RainSystem::OnPresent`). Vale também para o para-brisa ao carregar o caminhão na chuva.
  - No `rain_lab` (`parked_lee`, chuva já cheia no início): 281 gotas aos 0,1 s, contra praticamente nenhuma antes.
  - Desde a mesma data, as medições do caminhão ficam em `RealisticRainGlass.txt`. Da segunda sessão em diante, o teto já começa medido.

**`UseGameGlass`** (só no arquivo): com `true`, os draws de vidro do próprio jogo são reproduzidos num buffer de vidro do
plugin que guarda 1/clip-w, a profundidade de visão métrica (`RainSystem::Impl::ReplayGlassDraw`, `shaders/glass.hlsl`).
No código, o draw é reconhecido pelo estado de blend que tinge a cena atrás do vidro (`RainSystem::Impl::IsGlassState`),
com teste de profundidade estrito ligado e escrita de profundidade desligada:
- até a 1.61, o jogo desenha o vidro em duas passadas, e a primeira multiplica a cena pela cor do vidro (blend
  `DEST_COLOR` / `ZERO`);
- a partir da 1.62, o vidro sai numa passada só, com blend de duas fontes (`ONE` / `SRC1_COLOR`): o reflexo é somado e a
  cena atrás é tingida pela segunda saída do shader. Os decalques que a 1.62 multiplica sobre as superfícies também usam
  `DEST_COLOR` / `ZERO`, mas com teste "maior ou igual", e por isso ficam de fora.

O log registra uma vez cada forma encontrada: `Game glass identified: ...`. Os dois textos não citam jogo nem versão: o ATS 1.62 mostrou as duas formas na mesma sessão (a de blend de duas fontes e, minutos depois, a de multiplicação), então o filtro aceita as duas e as repete no buffer de vidro. A divisão "até a 1.61 / a partir da 1.62" acima vale para o ETS2; no ATS 1.62 não vale. O ATS só rodou com o build `e8617cc`, uma vez; o build novo não rodou em nenhum jogo.

A composição desenha água só onde o vidro do caminhão é a superfície visível (vidro a menos de 3 m; mais longe é de
outros veículos ou prédios) e, depois do ajuste, atribui cada pixel ao plano de vidro mais próximo, a até 0,25 m. O mesmo buffer alimenta `AutoCalibrate` e as visualizações `GameGlass` e `Contact`. VALIDADO NO
JOGO (DAF XF Euro 6).

A reprodução acontece no meio do quadro do jogo. Para não perturbar o jogo nem o snowymoon:

- os binds de render target do sistema de chuva, inclusive os do meio do quadro, passam por `gfx::BindTargets`
  (`OMSetRenderTargetsAndUnorderedAccessViews`, direto no D3D11), e não por `OMSetRenderTargets`, que o proxy
  `dxgi.dll` do snowymoon intercepta. Antes dessa
  correção, o céu da vista principal ficava preto sempre que a reprodução rodava. Correção VALIDADO NO JOGO (sessão 11,
  DAF XF Euro 6 com o snowymoon);
- o estado do jogo é salvo e restaurado com as faixas de constant buffers (`*SetConstantBuffers1`), porque o jogo liga o
  CB0 do pixel shader como faixa de um ring buffer (medido: 16 constantes a partir de 4368, seção 1.2).

Com `false`, não há reprodução: a máscara vem da profundidade da cena e de `CabinDepth`, só o para-brisa é desenhado, a
calibração usa o método de reserva e as visualizações `GameGlass` e `Contact` ficam sem conteúdo.

### 8.6.1 `[Climate]` (desde 2026-11-09)

| Chave | Tipo | Valores | Padrão | Painel (aba Clima) |
|---|---|---|---|---|
| `InteriorFog` | bool | `true`, `false` | `false` | "Embaçado interno" |
| `FogStrength` | float | 0 a 2 | `1.0` | "Espessura do embaçado" |
| `FogSpeed` | float | 0,25 a 4 | `1.0` | "Velocidade do embaçado" |
| `AcHotkey` | atalho | a sintaxe da seção 7.1 | `ALT+C` | "Atalho do ar" (captura de combinação); a chave do ar-condicionado tem a linha "Ar-condicionado" |
| `AcStartsOn` | bool | `true`, `false` | `false` | "Ar ligado ao iniciar" |
| `AcIntensity` | float | 0,25 a 1 | `1.0` | "Intensidade do ar" (desde 2026-11-17) |
| `AcVolume` | float | 0 a 1 | `0.25` | "Volume do ar" |
| `FogHint` | bool | `true`, `false` | `true` | "Aviso do embaçado" |

**O recurso é opcional e vem desligado** (`InteriorFog=false`): para usá-lo, marque "Embaçado interno" na aba Clima do
painel ou ponha `InteriorFog=true` no `.cfg`. O usuário pediu assim (2026-11-09): desligado, o ar-condicionado nem tem como
ligar, como se não existisse.

O jogo não tem ar-condicionado: este é o do plugin. Na chuva, com o ar-condicionado desligado, o lado de dentro do vidro
embaça aos poucos; ligado, o ar das saídas desembaça o vidro, primeiro junto às saídas e depois em toda parte, à medida
que o ar da cabine seca. Uma janela de porta aberta também desembaça: devagar com o caminhão parado, mais depressa quanto
maior a velocidade. Todo o vidro da cabine embaça, também o que o jogo desenha além do retângulo de cada painel. A água de
fora, as gotas e as palhetas não mexem nesse embaçado, e ele só existe na chuva. Modelo,
parâmetros internos e medições: a arquitetura 11.4.1. Uso: `RainSystem::Impl::StepCabinFog`, `shaders/composite.hlsl`,
`Plugin::PollHotkey`, `src/audio/air_sound.cpp`.

**`InteriorFog`**: liga o embaçado interno e o ar-condicionado do plugin. Padrão `false`. Desligado: nenhuma umidade e
nenhuma condensação; o ar-condicionado não existe. O atalho `AcHotkey` não é tomado do jogo (não é lido, e as mensagens
ALT+tecla dele não são engolidas); ligar o ar (atalho, painel ou harness) é recusado com uma linha no log; o ventilador nunca
gira, então não há som; o aviso não aparece. Na aba Clima só aparecem a chave `InteriorFog` e um texto curto; as outras
linhas e o segundo cartão não são desenhados. Ao desligar com o recurso em uso, o modelo e a textura são zerados uma vez.

**`FogStrength`**: quanto o embaçado cobre a vista, de 0 (não se vê) a 2. Escala a espessura do véu desenhado no composite;
não muda o modelo nem o tempo de formação. Um painel sem condensação não gasta nada. Com 1 (padrão) e a quantidade cheia, o
meio de um painel fica entre cerca de 0,43 e 0,82 da vista e a borda chega a cerca de 0,89 (calculado pela fórmula do
véu da terceira versão, a arquitetura 11.4.1, não medido): o usuário achou a segunda versão forte e uniforme demais.

**`FogSpeed`**: o relógio do ar da cabine e da condensação: com 2, o vidro embaça e desembaça duas vezes mais depressa. Não
escala a partida do ventilador (cerca de 1,5 s).

**`AcHotkey`**: liga e desliga o ar-condicionado, com a mesma sintaxe e as mesmas regras de `MenuHotkey` (seção 7). Pode
ser trocado pela aba Clima do painel. Não pode ser a mesma combinação do `MenuHotkey`: ao capturar uma combinação já
usada pelo outro atalho, ela é recusada com um aviso no log; num arquivo editado à mão com as duas iguais, o painel fica
com a combinação. Valor inválido mantém o padrão `ALT+C`, com aviso.

**`AcStartsOn`**: a sessão começa com o ar-condicionado ligado. **A chave do ar-condicionado em si (atalho ou painel) não
é gravada**: vale só para a sessão; o que passa de uma sessão para a outra é esta chave.

**`AcIntensity`** (desde 2026-11-17, pedido do usuário: "controlar intensidade do ar condicionado, com o volume seguindo de
acordo com a intensidade, e a velocidade que desembaça também, (o controle de volume geral mantém)"): a força do ventilador do
ar-condicionado, como fração da velocidade máxima, de 0,25 (a mais baixa) a 1. **O padrão 1 é o ar-condicionado como sempre
foi** (ventilador no máximo): quem não mexe na chave não vê nem ouve diferença nenhuma (conferido bit a bit contra o código
anterior, `tests/test_cabin_fog.cpp`). Com o ar ligado, o ventilador se assenta nessa velocidade (e passa de uma para outra em
cerca de 1,5 s, como ao ligar); ela muda três coisas (`sim::CabinFog::SetFanLevel`, a arquitetura 11.4.1):

- **o som**: é a velocidade do ventilador que a voz recebe, então o som é o de um ventilador mais lento: mais baixo e mais
  grave (o zumbido das pás desce de 1292 Hz a 1,00 para 1037, 782 e 527 Hz a 0,75, 0,5 e 0,25). Medido nas amostras (volume 1,
  `tests/test_air_voice.cpp`): −4,1 dB a 0,75, −9,9 dB a 0,5 e −19,3 dB a 0,25 em relação ao ventilador no máximo, como o ruído
  de um ventilador cai com a rotação.
  `AcVolume` continua sendo o volume geral, por cima;
- **o alcance dos jatos**: o ar sai seco das saídas em qualquer velocidade (o pé de cada saída sempre desembaça), mas um jato
  mais lento sobe menos pelo vidro: o alcance (`jetReach`, 1,1 m no máximo) é proporcional à intensidade (0,55 m a 0,5;
  0,28 m a 0,25: com o ventilador no mínimo o vidro limpa primeiro em manchas junto às saídas);
- **a rapidez**: a evaporação dentro dos jatos e a secagem do ar da cabine (`dampFallAcS`, 16 s no máximo) seguem a vazão à
  potência 0,8 (0,57 vez a 0,5; 0,33 vez a 0,25: o ar da cabine seca em cerca de 28 s e 48 s).

Resultado no modelo (`tests/test_cabin_fog.cpp`, para-brisa embaçado por chuva de 0,8 que continua, ar ligado, até a média do
para-brisa ficar abaixo de 0,05): 28,3 s a 1, 33,0 s a 0,75, 41,8 s a 0,5 e 65,7 s a 0,25. Com o ar desligado a chave não muda
nada (nem o embaçado, nem o som); uma janela aberta desembaça como antes. Fora da faixa: limitado a 0,25 ou 1, com aviso no
log. O atalho do ar continua só ligando e desligando (nenhum atalho novo).

**`AcVolume`**: volume do som do ventilador (gerado na hora, sem arquivo, em estéreo: a corrente de ar e o zumbido de um
ventilador que parte e para; a arquitetura 11.4.1). Com 1, o RMS é 0,056 (−25 dBFS) a toda a velocidade; o padrão 0,25
toca 12 dB abaixo. Em 0, silêncio. Multiplica o som em qualquer `AcIntensity`. O
som não passa pelo áudio do jogo e não segue o volume dele; o plugin só o cala com o jogo pausado ou fora de foco. O
dispositivo de áudio só é aberto quando o ventilador gira.

**`FogHint`**: a primeira vez em cada sessão que o para-brisa embaça (média acima de 0,3) com o ar desligado, uma linha na
tela mostra o atalho por 10 s. Não aparece se o jogador já usou a chave do ar-condicionado na sessão, nem com
`InteriorFog=false` (o padrão).

Estado de `AcIntensity` (2026-11-17): IMPLEMENTADO e TESTADO (`tests/test_cabin_fog.cpp`: `CabinFog_DefaultFanLevelIsTheModelAsItWas`
e `CabinFog_FanLevelSetsHowFastItClears`; `tests/test_air_voice.cpp`: `AirVoice_FollowsTheAcIntensity`; `tests/test_config.cpp`
e `tests/test_panel_fields.cpp`); compilado só em arquivos avulsos, fora do build do projeto; **não validado no jogo** (nem o som,
nem o desembaçar, nem a linha do painel). Para ouvir sem o jogo: `rain_lab --air-wav arquivo.wav --air-intensity 0.5`.

Estado: o modelo (`FogStrength`, `FogSpeed`, `InteriorFog`) TESTADO (`tests/test_cabin_fog.cpp`, 5 testes, e o `rain_lab`).
No jogo (ETS2, perfil RainTest, parado, chuva 0,6, 2026-11-09, sessões s142g, s142h e s142j; o harness liga `InteriorFog`
nas sessões, porque o padrão é desligado): VALIDADO NO JOGO em parte. Com a opção desligada, `fog 1`, `ac on` e ALT+C deixam
a chave do ar falsa, o ventilador em 0,00, a umidade em 0,00 e o embaçado em 0,000 (s142j). Com o ar
desligado e `FogSpeed` 4 o vidro embaça sozinho (média do para-brisa 0,35 em 20 s e 0,73 em 40 s); ALT+C liga o ar (linha
`Air conditioning on (ALT+C)` no log) e a média do para-brisa cai de 0,97 para 0,007 em 50 s; o aviso aparece pelo comando
`fog_hint` do harness. Não validado: o aspecto do véu instalado (terceira versão), que o usuário não julgou; o aviso
disparado sozinho; o som da versão 2, que ninguém ouviu; dirigindo de verdade. A aba Clima foi vista só no `panel_preview`. O detalhe está em a arquitetura 11.4.1.

### 8.7 `[Advanced]`

| Chave | Tipo | Valores | Padrão | Painel |
|---|---|---|---|---|
| `InjectionPoint` | enum | `Auto`, `BeforeUI`, `Present` | `Auto` | aba GRÁFICOS > QUALIDADE |
| `CoverDetection` | bool | `true`/`false` | `true` | só no arquivo |
| `CoverSensitivity` | float | 0 a 1 | `0.5` | só no arquivo |
| `HotReload` | bool | `true`/`false` | `true` | General: "Hot reload" |

**`InjectionPoint`**: onde a água é composta na imagem (`RainSystem::CompositeBeforeHud` e `RainSystem::OnPresent`).

| Valor | Comportamento |
|---|---|
| `Auto` | Dentro do quadro, logo antes do passe que amplia a cena e desenha o HUD (`FrameTracker::onBeforeFinalPass`). Se isso não aconteceu no quadro, compõe no `Present`. VALIDADO NO JOGO (antes do HUD). |
| `BeforeUI` | Só antes do HUD, sem alternativa: se o passe não for encontrado, a água não aparece. |
| `Present` | Sempre no `Present`, sobre a imagem pronta: a água fica por cima do HUD. Com o jogo pausado a água é escondida, para não cobrir o menu de pausa. |

A aba Debug mostra o ponto usado no quadro ("injection: before HUD" ou "injection: present").

**`CoverDetection`** (IMPLEMENTADO e COMPILADO; não validado no jogo): com `true`, o fator de cobertura é o maior de dois
valores:

1. Sonda na profundidade da cena (`shaders/cover.hlsl`): 8 × 8 amostras em volta da direção de onde a chuva chega,
   relativa à cabine, ou, se essa direção estiver fora da tela, na parte de cima da área do para-brisa. Amostras da cabine
   (a menos de 1 m) são ignoradas. Com pelo menos 16 amostras do mundo, a maioria mais perto que o limiar de
   `CoverSensitivity` significa coberto; com menos, vale a decisão anterior.
2. Com o clima do jogo legível e chuva do jogo acima de 0,05: `1 − rain_at_vehicle / chuva_do_jogo` (0 com céu aberto,
   1 em túneis e áreas sem clima).

O fator é suavizado (constante de tempo de 0,35 s) e reduz na mesma proporção os impactos novos e os depósitos de filme e
de microgotas; a água que já está no vidro continua. A aba Debug mostra `cover` e a fonte: `none`, `depth: covered`,
`depth: open sky`, `depth: no view`, `game area` ou `override`. Com `false` não há cobertura nenhuma; com
`RainSource=Game`, a intensidade lida do jogo não considera cobertura, então a chuva continua caindo no vidro em túneis.

Observado na sessão 9: a sonda informou `depth: open sky` na maioria dos cenários, `depth: no view` na frenagem e na
curva, e `depth: covered` (cobertura 1,00, 0 impactos/s) em dois cenários que não previam cobertura (`t09_crosswind` e
`t14_wipers_fast`). Não está registrado o que havia acima do caminhão nesses momentos, então não se sabe se foram falsos
positivos. A detecção continua não validada.

**`CoverSensitivity`** (IMPLEMENTADO e COMPILADO; não validado no jogo): limiar de distância da sonda,
`4 + 12 × CoverSensitivity` metros (4 m com 0, 16 m com 1, 10 m no padrão), com a profundidade decodificada pela projeção
da câmera principal. Maior = estruturas mais distantes contam como cobertura. No código o campo se chama
`coverDepthThreshold`.

**`HotReload`**: recarga automática do arquivo (seção 6).

### 8.8 `[Debug]`

| Chave | Tipo | Valores | Padrão | Painel |
|---|---|---|---|---|
| `Enabled` | bool | `true`/`false` | `false` | General: "Debug Mode" |
| `ShowStats` | bool | `true`/`false` | `true` | Debug: "Show statistics HUD" |
| `ShowVectors` | bool | `true`/`false` | `false` | Debug: "Show vectors" |
| `View` | enum | `None`, `Height`, `Film`, `Micro`, `Mask`, `GlassUV`, `Depth`, `Cover`, `GameGlass`, `Contact`, `Refraction`, `Droplets`, `Wipe`, `Sheet`, `Offset`, `Footprint`, `Fog`, `Lip`, `Water` | `None` | Debug: "Debug view" |
| `FixedSeed` | bool | `true`/`false` | `false` | Debug: "Fixed seed" |
| `DebugSeed` | uint32 | 0 a 4294967295 | `1337` | só no arquivo |
| `TestHarness` | bool | `true`/`false` | `false` | Debug: "Test harness" |
| `FrameDiagnostics` | bool | `true`/`false` | `false` | só no arquivo (o botão "Capture frame structure (2 frames)" da aba Debug faz o mesmo sob demanda) |

**`Enabled`**: modo debug. Habilita `View` (sem ele a composição ignora `View`), a janela compacta de estatísticas com o
painel fechado (`ShowStats`) e a sobreposição de vetores (`ShowVectors`). Não altera o log: o comentário do arquivo fala
em "logging", mas o nível é `General.LogLevel`. Não confundir com `[General] Enabled`.

**`ShowStats`**: com `Debug.Enabled=true` e o painel fechado, mostra uma janela compacta no canto superior esquerdo: FPS,
CPU e GPU do plugin, gotas ativas, intensidade, cobertura, câmera e ponto de injeção. As estatísticas completas da aba
Debug aparecem sempre, independentemente desta chave (o comentário do arquivo diz "in the panel", mas é isso que o código
faz).

**`ShowVectors`** (IMPLEMENTADO e COMPILADO; não validado no jogo): com `Debug.Enabled=true`, desenha na borda esquerda
da tela, centralizado na vertical (longe do velocímetro do jogo, no canto inferior esquerdo), com o painel aberto ou
fechado, o para-brisa visto de dentro com a gravidade, a inércia, o ar sobre o centro do vidro, a velocidade que uma gota
de 20 µL parada no centro atinge (a física da própria simulação, executada passo a passo na CPU) e as palhetas
simuladas; e uma vista de cima com a velocidade do caminhão, o vento, o ar relativo e o ângulo de chegada da chuva.

**`View`**: visualização de depuração em `shaders/composite.hlsl`. Só vale com `Debug.Enabled=true` e só aparece quando a
água seria desenhada (câmera interna, caminhão carregado, `RainSimulation=true`).

| Valor | O que mostra |
|---|---|
| `None` | imagem normal |
| `Height` | mapa de altura das gotas, com a cobertura |
| `Film` | espessura do filme de água, em escala de cor |
| `Micro` | cobertura de microgotas, em cinza |
| `Mask` | onde a água pode aparecer (vermelho) e onde é mascarada (verde) |
| `GlassUV` | xadrez nas coordenadas do vidro, em células de 10 cm, para conferir o mapeamento no plano |
| `Depth` | tela inteira, em metros: vermelho = profundidade da cena, verde = vidro do jogo (ambos sobre 4 m, numa view sRGB), azul = tampa de tela ou de mostrador (cena a menos de 5 cm atrás do vidro); desde 2026-11-04 |
| `Cover` | apesar do nome, pinta o vidro com o fator de visibilidade da água (vermelho = visível, azul = oculta); o fator de cobertura aparece em `cover` na aba Debug |
| `GameGlass` | tela inteira: vermelho = vidro do jogo, verde = profundidade dele (0 a 3 m), azul = a qual vidro simulado pertence (0 = nenhum; mais claro para as posições seguintes); preto onde não há vidro. Sem vermelho: azul puro = tampa de tela ou de mostrador (sem água de propósito), ciano = vidro além do retângulo medido do painel (sem água: o painel ficou pequeno ali) |
| `Contact` | tela inteira: o que fica logo além do vidro do jogo ao longo do raio de visão (palhetas, braços, moldura). Vermelho a amarelo = superfície de 0 a 12 cm além do vidro; tom verde = mais longe; azul = à frente do vidro; fora do vidro, a cena escurecida. VALIDADO NO JOGO (sessão 11: com o motor ligado, as duas palhetas do jogo aparecem como faixas radiais) |
| `Wipe` | para-brisa: o registro da passada. Vermelho = quão recente é a última passada (some em 3 s); verde = água na borda da borracha naquela passada; azul = três vezes a cobertura dos riscos e da renda. Preto onde nenhuma palheta passou ou onde uma gota escorreu depois. Só no `rain_lab` até agora |
| `Sheet` | a lâmina d'água (spray de veículos na contramão, `TrafficSpray`), no plano do vidro. Vermelho = profundidade da lâmina sobre 0,3 mm; verde = a cobertura da lâmina como foi desenhada (a linha de contato onde cruza 0,5); azul = turbidez (o ar que os impactos põem na água nova). Desde 2026-11-05; só no `rain_lab` até agora |
| `Offset` | para medir a aparência da lâmina. Vermelho = o desvio que a refração da água dá ali, em px, sobre 50 px (a reflexão interna total lê 50); verde = a profundidade da lâmina sobre 1 mm; azul = a parte da água ali que é de gotas, não da lâmina. Desde 2026-11-06 (a escala atual, de 50 px e 1 mm, desde 2026-11-08); só no `rain_lab` até agora, onde `tools/rain_lab/scripts/sheet_offset.py` a lê (os testes 3.5) |

`GameGlass` e `Contact` são desenhadas na passada do para-brisa e precisam do buffer de vidro do jogo
(`Glass.UseGameGlass=true` e vidro desenhado no quadro). `Contact` precisa também da profundidade da cena e converte a
profundidade das duas projeções (cabine e mundo) em distância métrica. Sem o buffer de vidro, `GameGlass` fica preta e
`Contact` mostra só a cena escurecida. As palhetas do jogo só se movem com o motor ligado.

**`FixedSeed`** e **`DebugSeed`**: com `FixedSeed=true`, a semente aleatória é sempre `DebugSeed` (ver
`Rain.RandomSeed`; vale a partir do próximo início do jogo). Servem para testes repetíveis. No jogo, a mesma semente não
torna duas sessões idênticas, porque o passo de tempo de cada quadro e a telemetria variam.

**`TestHarness`**: interface de automação por arquivos usada pelos scripts de teste (`src/debug/test_harness.h`). Com
`true`, a cada cerca de 0,25 s o plugin lê `RealisticRainPlugin.commands`, executa cada linha e apaga o arquivo, e
reescreve `RealisticRainPlugin.status.json` duas vezes por segundo (FPS, tempos de CPU e GPU, gotas, chuva, cobertura,
limpador, câmera, profundidade, geometria do vidro, telemetria). Comandos, um por linha (`#` inicia comentário):

| Comando | Efeito |
|---|---|
| `panel open` ou `panel close` | abre ou fecha o painel |
| `screenshot <nome>` | grava `RealisticRainCaptures\<nome>.png` |
| `record <nome> <segundos> <fps>` | grava uma sequência `<nome>_NNNN.png` (analisada por `tools/analyze_rain.py`) |
| `dump <nome>` | grava as gotas do para-brisa em `<nome>.csv` |
| `dump_calib <nome>` | grava as grades da última calibração em `<nome>.txt` |
| `capture_frames <n>` | grava a estrutura de passes de `n` quadros em `RealisticRainPlugin.frames.txt` |
| `enable_cheat` | registra o comando `cheat` do jogo (troca de caminhão do `tools/truck_matrix`); só com a `RealisticRainDev.dll`; ver BUILDING |
| `probe_depth <x> <y> ...`, `probe_depth_dump <nome> <draw> ...` | diagnóstico da profundidade da cena e do vidro em pixels / gravada crua; ver BUILDING |
| `look <dx> <dy>`, `mouse_wheel`, `mouse_button` | movimento, rodinha e botões do mouse dados ao jogo (cabeça e zoom na cabine); só com a `RealisticRainDev.dll`; ver BUILDING |
| `reset` | recomeça a água |
| `highlight <passe> <primeiro> <quantidade>` ou `highlight off` | repinta draws de um passe em cores sólidas, para identificar geometria |
| `set <Seção>.<Chave>=<valor>` | aplica uma chave pelo mesmo leitor do arquivo (validação e avisos incluídos), sem gravar |
| `save` | grava o arquivo |
| `console <linha de comando>` | envia um comando ao console do jogo |
| `override speed\|lateral\|longitudinal\|wind\|rain\|cover\|wipers\|interior <valores>` ou `override clear` | substitui entradas da simulação (velocidade em km/h, acelerações em m/s², vento em m/s e direção, chuva e cobertura de 0 a 1, limpador de 0 a 4, câmera interna 0 ou 1) |

As capturas (`screenshot`, `record`) são feitas depois da interface do plugin, então mostram o painel e as sobreposições
como o jogador as vê. Estado: VALIDADO NO JOGO, usada nas sessões 9, 10 e 11. O `set` aplicou, com o jogo aberto,
`Advanced.InjectionPoint`, `Glass.UseGameGlass` e `Debug.View=Contact`.

Enquanto `TestHarness=true`, qualquer programa que consiga escrever na pasta do plugin pode comandar o plugin, inclusive
enviar comandos ao console do jogo e alterar e gravar a configuração. Mantenha `false` fora dos testes.

**`FrameDiagnostics`**: com `true`, uma vez por sessão, depois de 600 quadros, grava em `RealisticRainPlugin.frames.txt`
a estrutura de passes de renderização de 2 quadros (render targets, buffers de profundidade, draws) e registra
`Frame diagnostics: writing the render-pass structure of two frames to RealisticRainPlugin.frames.txt`. Para
diagnóstico de compatibilidade (por exemplo, uma atualização do jogo que mude os passes).

## 9. Configurações só para teste e diagnóstico

| Chave | Para quê | Valor para uso normal |
|---|---|---|
| `Debug.TestHarness` | automação por arquivos (scripts de teste no jogo) | `false` |
| `Debug.FixedSeed`, `Debug.DebugSeed` | sequência aleatória repetível | `FixedSeed=false` (`DebugSeed` é ignorada) |
| `Debug.FrameDiagnostics` | estrutura de passes no arquivo `.frames.txt` | `false` |
| `Debug.Enabled`, `Debug.View`, `Debug.ShowStats`, `Debug.ShowVectors` | inspeção visual da simulação | `Debug.Enabled=false` |
| `General.LogLevel` com `DEBUG` ou `TRACE` | log detalhado | `INFO` |
| `Rain.RandomSeed` com um inteiro | chuva repetível entre sessões | `Auto` |

### 9.1 Janela "Testes" (painel, aba DIAGNÓSTICO)

Desde 2026-11-04, com a `RealisticRainDev.dll` na pasta de plugins (só na máquina do desenvolvedor; instale com `tools\build.ps1 -Install -Dev`), a linha **Testes** da aba DIAGNÓSTICO tem o botão **Testes: vidro e chuva** (antes "Caminhões e vistas"). A versão do jogador não tem nem o botão nem a janela (a arquitetura, seção 4.7). A janela abre ao lado do painel e fica visível enquanto ele está aberto.

Desde 2026-11-05 ela separa os dois tipos de teste em abas:
- **Vidro**: onde está o vidro. Tem a troca de caminhão, a volta ao caminhão do save, as vistas `Mask`, `GlassUV`, `Depth`, `GameGlass` e `Contact`, e o relato.
  - **Sem ler a memória do jogo (como em outra versão)** (desde 2026-11-15): desliga a leitura dos vidros e das palhetas direto da engine, para dirigir como numa versão do jogo que o leitor não conhece. O veículo recomeça, o modo fica escrito na tela, e o que for medido vai para arquivos próprios (`*.nomemory.txt`), não para os do jogador. Com ela ligada o vidro demora alguns segundos para aparecer depois de carregar um veículo (o para-brisa 2 a 4 s, as outras janelas mais): é o esperado nesse modo. A linha "Para-brisa agora" diz de onde ele vem. Desmarque para voltar ao normal (a arquitetura, seção 25.22).
- **Chuva**: o que a água faz. Tem os itens abaixo.
  - **Vistas da água**: `Height`, `Film`, `Micro`, `Droplets`, `Wipe`, `Refraction` e `Cover`.
  - **Dano da cabine (palhetas e vidro)**: marcado "Dano do jogo", vale o `truck.wear.cabin` do jogo. Desmarcado, vale um controle deslizante de 0 a 100 %, com botões 0/10/25/50/100 %. Abaixo aparece o que as palhetas sentem: dano, desgaste das linhas, película, ponta sem contato, trepidação e vidro picado (as notas de desenho).
  - **Chuva**: a do clima, ou uma intensidade escolhida (seco, garoa 0,15, moderada 0,45, forte 0,85).
  - **Velocidade**: a do caminhão, ou uma escolhida de 0 a 150 km/h. Ela muda o ar no vidro e o levantar da ponta da palheta.
  - **Limpador**: mostra o estado. O limpador é ligado pelo jogo, porque as palhetas do jogo é que limpam.
  - **Tudo como no jogo**: volta os três valores ao jogo.
  - **Veículo na contramão**: botões Carro, Van, Ônibus e Caminhão mandam um veículo de teste 120 m à frente, na faixa ao lado, na velocidade e no lado escolhidos; a seção mostra a água na pista, o que a profundidade vê e a última passagem (as notas de desenho).
  - Esses valores são os overrides do harness (`override cabinwear`, `rain`, `speed`, `vehicle`): valem só na sessão e não mudam o save.

Os itens da aba Vidro:

- **Caminhões**: os 69 pares de modelo e cabine das configurações prontas do jogo (`/def/vehicle/truck_company`), agrupados por marca (lista gerada de `tools/truck_matrix/trucks.tsv` por `tools/truck_matrix/make_catalog.py`). Um clique troca o caminhão do jogador com o comando de console `cheat load_truck <arquivo> -k`, que o plugin registra (o ETS2 1.61.1.9 o traz sem registro). Na primeira troca de cada sessão, o caminhão que o jogador dirige é exportado antes (`cheat export_truck`, `/home/exported_truck.sii`). Em azul: os caminhões do mesmo modelo do atual.
- **Voltar ao caminhão do save**: carrega o caminhão exportado na primeira troca.
- **Vistas de depuração**: um botão por vista (`[Debug] View`); escolher uma liga `[Debug] Enabled`. A escolha é salva no `.cfg`, como no seletor do painel.
- **Salvar relato**: no quadro seguinte, grava a imagem do jogo **sem o painel** e um `.txt` com o estado em `RealisticRainCaptures\relatos\` (ao lado da DLL). O nome tem data, hora, caminhão e vista. O texto traz o caminhão, a vista, a cabeça, o FOV, o vidro medido, a profundidade, a câmera em relação ao vidro do jogo, os limpadores, a chuva e o FPS.
- A janela mostra o caminhão atual e a última linha `CHEAT` do `game.log.txt` do jogo (a resposta do comando).

Limites:

- **só no perfil de teste `RainTest`**: o jogo grava no save o caminhão em uso quando sai (o `-k` do comando não impede). Em 2026-11-04, uma troca feita pela janela substituiu o DAF XF Euro 6 do save do RainTest pelo DAF XF 2021. O perfil em uso é lido da última linha `Set profile finished: '<nome>'` do `game.log.txt`; em outro perfil a janela avisa e desliga a lista e o botão de volta. Antes de sair do jogo, use **Voltar ao caminhão do save**;
- só no modo um jogador: com o TruckersMP carregado (`core_ets2mp.dll` no ETS2, `core_atsmp.dll` no ATS), a lista e o botão de volta ficam desligados e nenhum comando é enviado;
- o comando `cheat` do jogo exige `g_developer` maior que 0 na configuração global do jogo (o `config.cfg` do ETS2 do desenvolvedor tem 1; o do ATS tem 0, e o plugin nunca escreve nesse arquivo: no ATS a troca de veículo não faz nada enquanto isso não for decidido; a janela avisa quando o arquivo diz 0, no máximo a cada 5 s);
- para olhar em volta, feche o painel (o painel aberto bloqueia o mouse e o teclado do jogo) e abra de novo para trocar de caminhão ou de vista.

Status: IMPLEMENTADO, COMPILADO; a janela foi conferida na prévia offline (`panel_preview --page diagnostics --trucks`), sem teste no jogo.

O `rain_lab` (`tools/rain_lab/main.cpp`) não lê `RealisticRainPlugin.cfg`. Ele parte dos padrões com
`Quality` de `--quality` (padrão `Ultra`), `FixedSeed=true`, `DebugSeed` de `--seed` (padrão 1337) e
`AutoCalibrate=false`, e aceita `--set Seção.Chave=valor` com o mesmo leitor do arquivo. `--debug-views` grava as vistas
`Height`, `Film`, `Micro`, `Mask` e `GlassUV`. `GameGlass` e `Contact` não têm conteúdo no `rain_lab`, que não reproduz
draws de vidro do jogo.

## 10. Exemplos de arquivo

### 10.1 Arquivo padrão completo

É o que o código atual grava na primeira execução (texto gerado por `SerializeConfig` a partir de `Schema()`):

```ini
; RealisticRainPlugin configuration - Euro Truck Simulator 2 windshield rain plugin
; Generated automatically on first run. Edit while the game runs: changes are hot-reloaded.
; Values outside their range are clamped; unknown keys are reported in RealisticRainPlugin.log.

[General]
; Master switch of the plugin (true/false)
Enabled=true
; Run the windshield water simulation (true/false)
RainSimulation=true
; Opens/closes the in-game panel (e.g. ALT+R, CTRL+SHIFT+R, F10)
MenuHotkey=ALT+R
; Log verbosity (ERROR/WARN/INFO/DEBUG/TRACE)
LogLevel=INFO

[Rain]
; Manual rain intensity: 0.1 drizzle, 0.3 light, 0.5 moderate, 0.75 heavy, 1 storm (0..1)
Intensity=0.65
; Multiplier on the number of drops hitting the glass (0..3)
DropDensity=1
; Multiplier on the size of deposited drops (0.25..3)
DropSize=1
; Amount of micro droplets (0..2)
SmallDroplets=1
; Droplets running drops leave behind (0: none) (0..1)
TrailDroplets=1
; Water vehicles passing the other way throw on the glass in rain (0: none) (0..2)
TrafficSpray=1
; How much each drop spreads and keeps the shape of its impact (0: all round and alike) (0..1)
ImpactMarks=1
; Gravity influence on the water (0..2)
Gravity=1
; Ambient wind influence (0..3)
WindInfluence=1
; Influence of the truck's airflow on the water (0..3)
SpeedInfluence=1
; Water adhesion to the glass (0.75 = clean glass) (0.05..2)
Adhesion=0.75
; Surface tension (0.8 = water); higher keeps drops rounder (0.2..1.5)
SurfaceTension=0.8
; Seconds a typical water trail stays wet (1..120)
TrailLifetime=12
; Drying speed (0..1)
Evaporation=0.15
; Build-up of water film in heavy rain (0..3)
WaterAccumulation=1
; Auto or an integer seed for reproducible rain
RandomSeed=Auto

[Visual]
; Strength of the lens effect of drops (0..2)
Refraction=1
; Distortion through water films and trails (0..2)
Distortion=0.5
; Reflection of the cabin/environment on the water (0..2)
Reflection=0.5
; Highlights of bright lights in the water (0..2)
Specular=0.7
; Glare halos of lights through wet glass at night (0..2)
NightGlare=0.5
; Detail of the world seen through a drop, in mip levels around what its lens resolves (negative = sharper) (-3..2)
LensBlur=-1
; Smoothness of the water surface (normals blurred over this x each drop's radius) (0..1.5)
WaterSmoothness=0.5
; 0 = hard contact line with its dark rim; 1 = only the drop's core shows the world (0..1)
EdgeSoftness=0.5
; Defocus of the water while the eyes focus on the road (0 = sharp like a camera, 1 = pupil-sized blur) (0..1)
FocusBlur=0.1
; Water the vehicle ahead throws from the road onto the glass (src/simulation/follow_spray.h; 0: off, nothing of it runs; 1: the physical level; 2: twice); the new water look only (0..2)
VehicleSpray=0
; Simulation/render quality (Low/Medium/High/Ultra/Experimental)
Quality=Ultra
; Lower the simulation resolution automatically when over budget (true/false)
DynamicQuality=false
; GPU budget for Dynamic Quality (0.25..10)
GpuBudgetMs=1
; Simulate water on a bus's passenger windows (costs GPU time; off: the game's own drops show there) (true/false)
BusPassengerWindows=false
WaterLook=Reference

[Weather]
; Where rain intensity comes from: the game's weather or the Intensity slider (Game/Manual)
RainSource=Game
; Let the plugin change the game's weather (console g_set_weather) (true/false)
ControlGameWeather=false
; Weather preset (Auto/Clear/Cloudy/Rain/Storm/Custom)
WeatherPreset=Auto
; Ambient wind speed in m/s (0..30)
WindSpeed=3
; Direction the wind blows FROM, degrees (0 = north) (0..360)
WindDirection=225
; Gust strength (0..1)
Gustiness=0.35
; Seconds for rain to start/stop (0..300)
RainTransition=25

[Wipers]
; Wiper state source (Telemetry/Manual/Off)
Source=Telemetry
; Wiper speed when the game only reports 'on' (Intermittent/Slow/Fast)
Speed=Slow
; Residual water and streaks left by the blades (0..1)
Residue=0.5

[Glass]
; Learn the windshield shape from the depth buffer (true/false)
AutoCalibrate=true
; Eye to windshield distance in metres (0.4..2.5)
Distance=1
; Windshield rake from vertical in degrees (0..60)
Rake=12
; Windshield width in metres (0.8..3.5)
Width=2.3
; Windshield height in metres (0.4..2)
Height=1.05
; Height of the windshield bottom edge relative to the eyes, metres (-1.5..0.5)
Bottom=-0.45
; Lateral offset of the windshield centre from the eyes, metres (-1.5..1.5)
CenterX=0.55
; Surfaces nearer than this many metres (dashboard, pillars, roof) never show water; 0 = off (0..5)
CabinDepth=1.6
; Simulate water on the side windows too (true/false)
SideWindows=true
; Simulate water on roof glass and lower door windows when the truck has them (true/false)
OtherWindows=true
; Put the water only on the truck's real glass, taken from the game's own glass rendering (true/false)
UseGameGlass=true

[Climate]
; The inside of the glass fogs up in rain until the air conditioning (the plugin's own, ALT+C) clears it; off: no fog and no air conditioning (true/false)
InteriorFog=false
; How thick the fog on the inside of the glass gets (0..2)
FogStrength=1
; How fast the glass fogs up and clears (1 = normal) (0.25..4)
FogSpeed=1
; Switches the cabin's air conditioning on/off (e.g. ALT+C, CTRL+SHIFT+C, F9)
AcHotkey=ALT+C
; Start with the air conditioning on (true/false)
AcStartsOn=false
; How hard the air conditioning's fan blows: its sound, how far its air reaches up the glass and how fast it clears it (1 = full speed) (0.25..1)
AcIntensity=1
; Volume of the blower's sound (0 = silent) (0..1)
AcVolume=0.25
; Show the air conditioning's hotkey on screen the first time the glass fogs up in a session (true/false)
FogHint=true

[Advanced]
; Where the water is composited (Auto/BeforeUI/Present)
InjectionPoint=Auto
; Stop new drops under bridges/tunnels (true/false)
CoverDetection=true
; Cover detection sensitivity (0..1)
CoverSensitivity=0.5
; Reload this file automatically when it changes on disk (true/false)
HotReload=true

[Debug]
; Debug mode (extra overlays and logging) (true/false)
Enabled=false
; Show performance/state statistics in the panel (true/false)
ShowStats=true
; Draw gravity/wind/airflow/rain vectors (true/false)
ShowVectors=false
; Debug visualisation (None/Height/Film/Micro/Mask/GlassUV/Depth/Cover/GameGlass/Contact/Refraction/Droplets/Wipe/Sheet/Offset/Footprint/Fog/Lip/Water)
View=None
; Use DebugSeed for every run (reproducible tests) (true/false)
FixedSeed=false
; Seed used when FixedSeed=true
DebugSeed=1337
; Enable the file-based automation interface used by the test scripts (true/false)
TestHarness=false
; Log the render-pass structure (for troubleshooting) (true/false)
FrameDiagnostics=false
```

### 10.2 Arquivo mínimo

O arquivo não precisa ter todas as chaves: as ausentes ficam com o padrão. Exemplo de chuva fixa, sem depender do clima
do jogo, com outro atalho e só o para-brisa:

```ini
[General]
MenuHotkey=CTRL+SHIFT+R

[Rain]
Intensity=0,3        ; chuva fraca; vírgula decimal aceita

[Weather]
RainSource=Manual

[Glass]
SideWindows=false
OtherWindows=false
```

Na primeira gravação feita pelo plugin (qualquer edição no painel, por exemplo) este arquivo é reescrito por completo,
com todas as chaves, os comentários do plugin e `Intensity=0.3`; os comentários próprios se perdem.

## 11. Como conferir o que está valendo

- Aba Debug do painel: FPS, CPU e GPU do plugin; "Rain:" com intensidade, taxa em mm/h, fonte (`game`, `manual`,
  `override`) e cobertura com a fonte; "Wiper:"; "injection:"; "Scene depth:" (resolução, near, far, Z invertido ou
  `projection unknown`); "Windshield:" (origem `game glass`, `depth opening` ou `default`, dimensões, janelas das portas
  medidas ou espelhadas e, quando conhecidos, `roof window`, `lower left window` e `lower right window`); "Camera:";
  "Game memory:" (quais leituras da memória do jogo foram encontradas); "Last error:".
- `RealisticRainPlugin.log` (textos do commit `7e7e645`):
  - configuração: `Loaded configuration`, `Created default configuration`, avisos `Config: ...`,
    `Configuration reloaded`, `Configuration file missing; recreating it with current values`,
    `Menu hotkey changed to ...`, `Initialisation complete (menu hotkey ...)`;
  - simulação: `Rain random seed <n>`, `Rain simulation resources (<vidro>): quality ...`,
    `Rain simulation (re)initialised (<vidro>)`, `Dynamic quality: ...`;
  - calibração: `Windshield calibration #<n> (<origem>): ...`, `Windshield calibration: no result (<motivo>) ...`,
    `Window calibration (<janela>) #<n>: plane ... m from the cabin's centre ...`,
    `Window calibration (<janela>): no result (<motivo>), <n> cells`,
    `Window (<janela>): mirrored from the <janela> until seen`, `Side window (<janela>): glass lowered|closed (<x> m down)`,
    `Water remapped (<vidro>): ...`;
  - vidro do jogo: `Game glass draws bind pixel constants as a range (<n> constants at <início>): restored with the range`.

  `<vidro>` é `windshield` ou uma `<janela>`; `<janela>` é `left window`, `right window`, `roof window`,
  `lower left window` ou `lower right window` (`Side window` só para as janelas das portas). Uma janela simplesmente fora
  da vista não gera `no result`; os motivos registrados são `too little glass of that window`, `implausible distance`,
  `implausible size`, `too far from its door window` e `roof glass too high above the eye`.
- Com `Debug.TestHarness=true`: `RealisticRainPlugin.status.json`, reescrito duas vezes por segundo.
