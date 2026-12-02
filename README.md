# Realistic Rain — chuva nos vidros do Euro Truck Simulator 2

Plugin nativo para o Euro Truck Simulator 2 (ETS2) que simula a água da chuva nos vidros do caminhão — para-brisa, janelas das portas e, quando o caminhão os tem, vidro de teto e janelas inferiores das portas — e a desenha sobre a imagem do próprio jogo, por baixo da HUD. As gotas são partículas com física própria (gravidade, inércia do caminhão, fluxo de ar, adesão, coalescência, evaporação), acompanhadas de trilhas, película e microgotículas, e os limpadores varrem tudo isso. A simulação roda na GPU, com compute shaders do Direct3D 11.

> **Estado em 2026-10-28 (commit `7e7e645`): em desenvolvimento.** As verificações no jogo foram feitas só no ETS2 1.61.1.9 (DirectX 11), Windows 11, NVIDIA GeForce RTX 5070, 1920x1080, qualidade Ultra, com o DAF XF Euro 6 e o snowymoon instalado. Nem tudo o que está implementado foi validado no jogo: veja [Status](#status) e [Limitações conhecidas](#limitações-conhecidas). Fazer os limpadores simulados seguirem as palhetas reais do jogo ainda está em andamento.

## O que é

`RealisticRainPlugin.dll` é um plugin do **SCS SDK**. O jogo carrega toda DLL que encontra em `bin\win_x64\plugins` e chama as funções exportadas `scs_telemetry_init` e `scs_telemetry_shutdown` (`src/core/plugin_main.cpp`, `src/core/RealisticRainPlugin.def`).

### Por que uma DLL do SDK, e não um mod `.scs`

- Um mod `.scs` é um pacote de dados: acrescenta ou substitui modelos, texturas, materiais e definições que o jogo já sabe usar. Ele não executa código.
- O efeito precisa de código rodando a cada frame: ler velocidade, aceleração, orientação e posição da cabeça do motorista; simular milhares de gotas na GPU; medir os vidros do caminhão na imagem; e compor a água na cena. O mecanismo oficial do jogo para carregar código nativo é o SDK.
- O SDK, por outro lado, não desenha nada e não informa clima, câmera nem cobertura (pontes, túneis) — seção 4 de o estudo de viabilidade (interno). Por isso a DLL também:
  - instala hooks com MinHook em `IDXGISwapChain::Present` e `ResizeBuffers` (e em `Present1`/`ResizeBuffers1`) e nos métodos do contexto imediato do Direct3D 11 do jogo (`src/hooks/`), para acompanhar cada frame e desenhar a água antes da HUD;
  - lê da memória do jogo, de forma opcional e por assinaturas de bytes (sem endereços fixos), o que o SDK não oferece: intensidade da chuva, chuva que chega ao caminhão, tipo de câmera, posição da alavanca do limpador e o executor de comandos do console (`src/telemetry/game_memory.cpp`). Cada leitura que não for encontrada (por exemplo, depois de uma atualização do jogo) fica indisponível sem afetar o resto.
- Nenhum arquivo do jogo é modificado e nenhuma DLL do sistema é substituída (não é um proxy `dxgi.dll`, como o snowymoon). Desinstalar é apagar os arquivos do plugin.

## Recursos

O nível de verificação de cada item está em [Status](#status).

- **Água no vidro real do caminhão.** O jogo desenha cada vidro em duas passadas (multiplicativa e aditiva). O plugin reconhece a passada multiplicativa e a repete num buffer próprio (`shaders/glass.hlsl`) que guarda 1/w de clip, o inverso da profundidade de visão em metros. A água só aparece onde o vidro da cabine é a superfície visível: o que o jogo desenha na frente do vidro (colunas, painel) a encobre, e vidros que não pertencem aos painéis da cabine (de outros veículos, dos mostradores do painel de instrumentos, dos espelhos) ficam de fora. Cada pixel de vidro do jogo pertence ao painel simulado cujo plano está mais perto dele (até 0,25 m), entre os painéis cujo plano o raio de visão cruza perto daquele vidro (até 0,3 m); a regra está em `shaders/composite.hlsl`.
- **Até seis painéis simulados** (`sim::PaneSlot`, `src/simulation/glass_calibration.h`): para-brisa; janelas das portas esquerda e direita (`[Glass] SideWindows`); e, quando o caminhão os tem, vidro de teto e janelas inferiores das portas, junto aos pés (`[Glass] OtherWindows`, padrão `true`). Cada painel tem suas gotas, mapas de água, impactos e forças, com a física no seu próprio plano (`src/graphics/rain_system.cpp`). No vidro de teto, quase horizontal, as gotas não têm direção de descida. Cada janela só é simulada depois que sua geometria é conhecida; o para-brisa usa os padrões de `[Glass]` até ser medido. As janelas das portas usam metade da capacidade de gotas do para-brisa, e o vidro de teto e as janelas inferiores usam um quarto.
- **Geometria medida por caminhão, sem coordenadas fixas.** Os planos dos vidros são ajustados a partir do buffer de vidro (painéis por RANSAC, `src/simulation/glass_calibration.cpp`):
  - o para-brisa é o maior painel voltado para a frente, e o vidro de teto, o maior voltado para cima;
  - de cada lado, a janela da porta é o painel lateral que chega perto da altura do olho (topo a menos de 0,6 m abaixo dele, mesmo com o vidro abaixado), e a janela inferior fica inteira abaixo do vidro da porta;
  - essa distinção usa a altura, não o tamanho na tela: olhando para baixo, a janela inferior ocupa mais da imagem;
  - enquanto um lado não foi visto, a janela dele é espelhada da outra (cabine simétrica: esquerda ↔ direita, inferior esquerda ↔ inferior direita);
  - antes da primeira medição, o para-brisa usa os padrões de `[Glass]` no `.cfg`; as janelas não têm padrões e esperam ser medidas ou espelhadas.
- **Física das gotas na GPU** (`shaders/sim.hlsl`, `shaders/sim_spawn.hlsl`): gravidade (com a inclinação do caminhão), inércia em curvas, frenagens e arrancadas, arrasto do ar (escoamento de estagnação na frente da cabine, ar tangencial nas janelas), retenção de Furmidge, *stick-slip*, coalescência por hash espacial e evaporação. As equações ficam em `shaders/common/drop_physics.hlsli`, compilado tanto pelo `fxc` quanto pelo C++ da referência usada nos testes (`src/simulation/drop_reference.cpp`).
- **Película, trilhas e microgotículas** (`shaders/fields.hlsl`, `shaders/splat.hlsl`): trilhas molhadas que facilitam a passagem de outras gotas, película que vira gota quando engrossa e que se quebra em microgotas ao secar.
- **Modelo de chuva** (`src/simulation/rain_model.cpp`, `src/simulation/spawner.cpp`): intensidade → taxa em mm/h → distribuição de tamanhos (Marshall–Palmer; Joss et al. para garoa) → velocidade terminal → fluxo de impactos relativo ao vidro em movimento, com sorteio de Poisson e respingos que se fragmentam em velocidade.
- **Limpadores** (`src/simulation/wiper_model.cpp`, `shaders/sim.hlsl`):
  - as palhetas têm cinemática própria (layout tandem padrão, com tempo próprio), acionada por `truck.wipers` do SDK e, quando legível, pela posição da alavanca lida da memória; resíduo e listras são configuráveis;
  - a palheta empurra toda gota que varre (nenhuma passa por ela) e a leva logo à frente (`kDropCarried`). Essas gotas recolhem a película no caminho e se juntam numa onda de água que cresce, sem se dividir nem soltar gotículas. No fim do curso, ficam para trás como uma fileira de gotas grandes, que depois escorre;
  - fazer a simulação seguir as palhetas reais do jogo (`src/simulation/wiper_tracking.*`) está em andamento: o módulo ainda não está ligado à simulação. Veja [Status](#status).
- **Óptica** (`shaders/composite.hlsl`): refração de Snell pela superfície da água, reflexão interna total, Fresnel, distorção pela película, véu das microgotas (o véu da película de fora, `Visual.WetGlass`, foi retirado em 2026-11-09 por decisão do usuário: só as gotas reduzem a visibilidade), halos de luzes à noite e desfoque de foco (olhos focados na estrada).
- **Composição antes da HUD.** A água entra na cena pronta, logo antes da passada final que redimensiona a imagem e desenha a HUD (`src/graphics/frame_tracker.cpp`). Se esse ponto não aparecer no frame, a composição é feita no `Present` (`[Advanced] InjectionPoint`). No meio do frame, o plugin liga seus render targets por `gfx::BindTargets` (`OMSetRenderTargetsAndUnorderedAccessViews`), fora da vista do proxy do snowymoon (veja [Como funciona](#como-funciona-resumo)).
- **Clima.** Com `[Weather] RainSource=Game` (padrão), a intensidade segue o clima do jogo quando a leitura de memória está disponível; senão vale o controle manual. Opcionalmente o plugin muda o clima do jogo pelos comandos de console `g_set_weather`/`g_set_skybox` (`[Weather] ControlGameWeather`, desligado por padrão e nunca usado com o TruckersMP carregado). O SDK não fornece vento: o vento ambiente vem de `[Weather] WindSpeed`, `WindDirection` e `Gustiness`.
- **Cobertura** (pontes, túneis, coberturas): sonda na profundidade da cena na direção de onde vem a chuva (`shaders/cover.hlsl`) e, com o clima do próprio jogo, o valor de chuva no veículo lido da memória.
- **Câmera do jogo.** A projeção real é lida dos constant buffers do jogo (`src/simulation/projection_finder.cpp`). Desde 2026-11-10 o campo de visão vem, a cada quadro, da "primeira vista" que o jogo escreve no começo das constantes do quadro (inclusive durante o zoom interno), com a busca completa a cada 16 quadros enquanto essa vista é confiável (a cada 4 antes disso); a leitura passa por `sim::UploadReader`, que copia a memória mapeada do jogo em blocos em vez de varrê-la no lugar. A água só é desenhada na câmera interna. Detalhes em a arquitetura seção 12.
- **Água em repouso.** Com o vidro seco e sem chuva, a simulação não roda, a cena não é copiada e nenhum painel é composto (`dryIdle`); a chuva acorda tudo na hora. Veja [Status](#status).
- **Embaçado por dentro e ar-condicionado** (**ALT+C**, `[Climate]`). **Opcional e desligado por padrão**: para usar, marque "Embaçado interno" na aba Clima do painel ou ponha `[Climate] InteriorFog=true` no `.cfg`; desligado, o ar-condicionado nem existe (nem atalho, nem som). Ligado, na chuva, com o ar-condicionado desligado, o lado de dentro do vidro embaça aos poucos; a água de fora e as palhetas não mexem nele. Com o ar ligado, o vidro desembaça primeiro junto às duas saídas na base do para-brisa e depois em toda parte, à medida que o ar da cabine seca; uma janela de porta aberta também desembaça, e o vidro abaixado leva a condensação para dentro da porta e volta limpo. O jogo não tem ar-condicionado: é o do plugin, com um som de ventilação discreto (`AcVolume`), uma intensidade do ventilador que muda o som e a rapidez do desembaçar (`AcIntensity`, padrão no máximo) e uma aba Clima no painel. O atalho se troca pelo painel ou em `[Climate] AcHotkey`. Modelo em `src/simulation/cabin_fog.*`; a arquitetura 11.4.1. Veja [Status](#status).
- **Painel no jogo** (Dear ImGui, **ALT+R**): abas General, Rain, Visual, Environment, Wipers, Glass e Debug (`src/ui/panel.cpp`). A aba Glass tem a caixa "Roof and lower windows" (`[Glass] OtherWindows`), e a aba Debug, a visualização Contact. Com o painel aberto, o jogo não recebe teclado nem mouse.
- **Idiomas do painel** (`[General] Language`, `src/ui/i18n.h`): português do Brasil, inglês, russo, chinês simplificado, japonês, espanhol, polonês, alemão (`de`), turco (`tr`), coreano (`ko`) e italiano (`it`); os textos e os números (vírgula decimal em alemão, turco e italiano) seguem o idioma escolhido. Detalhes em [CONFIGURATION.md](docs/CONFIGURATION.md).
- **Configuração** em `RealisticRainPlugin.cfg`: INI comentado, gerado no primeiro uso e recarregado quando editado (`src/config/config.cpp`).
- **Qualidade:** Low, Medium, High, Ultra (padrão) e Experimental; qualidade dinâmica opcional por orçamento de GPU (`[Visual] DynamicQuality`, `GpuBudgetMs`).
- **Diagnóstico:** log próprio, tempos de CPU e GPU no painel, visualizações de depuração (`[Debug] View`, com `[Debug] Enabled=true`: Height, Film, Micro, Mask, GlassUV, Depth, Cover, GameGlass e Contact), sobreposição de vetores (`[Debug] ShowVectors`), captura da estrutura do frame, watchdog que registra a pilha da thread de render quando o jogo para de apresentar frames (`src/debug/hang_watchdog.cpp`) e uma interface de automação por arquivos (`src/debug/test_harness.cpp`).
- **Visualização Contact** (`ContactView` em `shaders/composite.hlsl`): mostra, na tela toda, o que está logo além do vidro do jogo ao longo do raio de visão. As cores:
  - de vermelho a amarelo: superfícies de 0 a 12 cm além do vidro, como as palhetas e os braços dos limpadores do jogo e a moldura do vidro;
  - cena escurecida com um tom verde: superfícies mais longe;
  - azul: superfícies à frente do vidro;
  - cena escurecida: onde não há vidro.

## Como funciona (resumo)

1. **Telemetria** (thread principal do jogo): o SDK entrega velocidade, velocidade e aceleração locais, orientação, deslocamentos da cabine e da cabeça, limpador ligado/desligado, luzes, hora do jogo e a configuração do caminhão (`src/telemetry/telemetry.cpp`).
2. **Hooks** (thread de render): no primeiro `Present` da janela do jogo, o plugin obtém o dispositivo e o contexto D3D11 reais e passa a acompanhar cada frame (`src/core/plugin.cpp`, `src/graphics/frame_tracker.cpp`): captura a profundidade da cena no meio do frame, repete os draws de vidro no buffer de vidro e detecta o ponto antes da HUD.
3. **Vidros:** uma grade reduzida do buffer de vidro e da profundidade (`shaders/calib.hlsl`) volta para a CPU, que separa os painéis planos e mede o para-brisa e cada janela (até seis posições).
4. **Simulação:** a CPU calcula forças, vento, impactos e limpadores; a GPU cria, funde e move as gotas e atualiza película e microgotículas, painel por painel.
5. **Composição:** para cada painel, cada pixel é levado ao plano do vidro por uma homografia; onde o vidro do jogo pertence àquele painel (o de plano mais perto), a cena é refratada pela água (`shaders/composite.hlsl`).
6. **Interface:** o painel ImGui é desenhado no `Present`, por cima de tudo.

Fatos medidos no jogo que orientaram esse desenho: a cabine é desenhada com projeção própria (plano near de cerca de 0,094 m) na faixa de profundidade [0,9; 1,0] do viewport, enquanto o mundo usa [0,01; 0,9]; a câmera principal usa near 0,2 m, Z reverso e FOV vertical de 59,84° nas configurações padrão (na sessão 9 de 2026-10-28, no perfil de teste RainTest, a varredura registrou 46,83°, sem causa registrada para a diferença). Por isso a profundidade da cena não dá a distância real até o vidro da cabine, e o buffer de vidro guarda 1/w de clip, que é métrico qualquer que seja a faixa de profundidade.

Convivência com o snowymoon, medida no jogo em 2026-10-28:

- O proxy `dxgi.dll` do snowymoon intercepta `ID3D11DeviceContext::OMSetRenderTargets`. Quando o plugin chamava esse método no meio do frame do jogo, todo o céu da vista principal ficava preto.
- Por isso todos os binds de render target que o plugin faz no meio do frame passam por `gfx::BindTargets` (`OMSetRenderTargetsAndUnorderedAccessViews`, direto no D3D11; `src/graphics/d3d_util.h`).
- O jogo liga as constantes de pixel como faixas de um ring buffer (PS CB0: 16 constantes na posição 4368, registrado no log das sessões 10 e 11).
- O backup de estado e a repetição dos draws de vidro salvam e restauram essas faixas com `*GetConstantBuffers1`/`*SetConstantBuffers1` (`gfx::CbRange`), em vez de religar o buffer desde o início.

## Requisitos

### Para usar

- Windows 64 bits. A DLL roda a partir do Windows 8, e o próprio jogo pede o Windows 10 (traz o DirectStorage). Verificado no jogo só no Windows 11.
- Euro Truck Simulator 2 para Windows 64 bits com o renderizador **DirectX 11**. Com outro renderizador, o log registra `The swapchain is not driven by Direct3D 11 (DX12/Vulkan backend?). The plugin only supports the DX11 renderer.` e nada é desenhado.
- Versão do jogo verificada: **1.61.1.9**. Em outras versões, as leituras de memória (clima, câmera, limpador, console) podem não ser encontradas; cada uma é desativada sozinha.
- Placa de vídeo com Direct3D no nível de recursos 11_0 ou acima (shader model 5.0: `cs_5_0`, `vs_5_0` e `ps_5_0`), o que inclui as NVIDIA desde a GeForce 400, as AMD desde a Radeon HD 5000 e as Intel desde a 3ª geração (Ivy Bridge); essa lista vem do nível exigido, não de testes. Abaixo disso o plugin se desliga e registra `Creating the rain shaders failed`; o jogo segue normal. No jogo, verificado só numa NVIDIA GeForce RTX 5070. No laboratório, sem nenhuma mensagem da camada de validação do Direct3D: RTX 5070 no nível 12_1 e forçada ao 11_0, e o rasterizador por software da Microsoft (WARP) nos níveis 11_1 e 11_0 (os testes, seção 2.6).
- Imagem do jogo em BGRA8 ou RGBA8 (também sRGB), 10 bits ou FP16, de 1280x720 a 7680x4320, com escala de renderização (`r_scale`, DLSS, FSR) de 25 % a 400 %. Com MSAA a água não é desenhada, e o log avisa.
- Nada mais a instalar: a DLL usa o CRT estático (não precisa do redistribuível do Visual C++) e traz os shaders da chuva já compilados. O painel compila os seus com o `d3dcompiler_47.dll`, que vem com o Windows 10 e 11.
- Mods: a compatibilidade exigida e verificada é com o **snowymoon** (proxy `dxgi.dll`; veja a convivência com ele em [Como funciona](#como-funciona-resumo)). Outros mods gráficos, overlays e o TruckersMP estão fora do escopo e não foram testados.

### Para compilar

- Visual Studio ou Visual Studio Build Tools com o toolset C++ x64 (componente `Microsoft.VisualStudio.Component.VC.Tools.x86.x64`) e suporte a C++20. O `tools/build.ps1` encontra a instalação pelo `vswhere.exe` e importa o ambiente do `vcvars64.bat`.
- Windows SDK (Windows Kits 10): o `fxc.exe` compila os shaders HLSL em headers embutidos na DLL (`cmake/CompileShaders.cmake`).
- CMake 3.25 ou mais novo e Ninja. Se não estiverem no `PATH`, o script usa os que vêm com o Visual Studio.
- Dependências já incluídas em `external/`: headers do SCS SDK 1.16, Dear ImGui v1.93.0 e MinHook v1.3.4. Nada é baixado durante o build.
- Opcional: Python 3 com `numpy` e `opencv-python-headless`, só para `tools/analyze_rain.py`.

## Instalação

### A partir de uma DLL já compilada

1. Feche o jogo (a DLL fica travada enquanto ele roda).
2. Abra a pasta do ETS2. Na Steam, o padrão é `C:\Program Files (x86)\Steam\steamapps\common\Euro Truck Simulator 2`; em outra biblioteca da Steam o caminho muda.
3. Em `bin\win_x64\`, crie a pasta `plugins` se ela não existir.
4. Copie `RealisticRainPlugin.dll` para `bin\win_x64\plugins\`. O `RealisticRainPlugin.pdb`, se você tiver, é opcional (símbolos para analisar falhas).
5. Não copie nenhum `.cfg`: o plugin gera o seu na primeira execução.

### A partir do código-fonte

```powershell
# na raiz do repositório, com o jogo fechado
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Test
powershell -ExecutionPolicy Bypass -File tools\install.ps1
```

- `tools\build.ps1` configura e compila com CMake + Ninja em `build\<config>`. O padrão é `-Config RelWithDebInfo` (pasta `build\relwithdebinfo`); as outras configurações são `Release` e `Debug`. `-Test` roda os testes unitários (`ctest`), `-Install` chama o `install.ps1` com a pasta certa e `-Clean` apaga a pasta do build antes.
- `tools\install.ps1` procura o jogo nas bibliotecas da Steam (registro, `libraryfolders.vdf` e `appmanifest_227300.acf`, o do ETS2), recusa rodar com o jogo aberto, cria `bin\win_x64\plugins` se preciso e copia a DLL e o PDB. Nunca sobrescreve um `.cfg` existente. Use `-GameDir "<pasta do Euro Truck Simulator 2>"` para outra instalação e `-BuildDir` se compilou outra configuração (o padrão é `build\relwithdebinfo`).
- `-Game ets2|ats` (padrão `ets2`) escolhe o jogo no `build.ps1 -Install`, no `install.ps1` e no `uninstall.ps1`; com `-Game ats` o script procura o American Truck Simulator (Steam App ID 270880, `amtrucks.exe`). IMPLEMENTADO e COMPILADO; o script ainda não foi executado com `-Game ats` e a versão nova do plugin não rodou em nenhum dos dois jogos (só um build mais antigo, `e8617cc`, rodou uma vez no ATS).
- Antes de copiar, o `install.ps1` guarda cada arquivo do RealisticRain que vai ser substituído e que tem conteúdo diferente em `plugins\RealisticRainBackups\<aaaaMMdd_HHmmss>\`. `-NoBackup` pula essa cópia.
- Mais detalhes em [docs/BUILDING.md](docs/BUILDING.md).

### Arquivos criados em `bin\win_x64\plugins`

Na instalação:

| Arquivo | Criado por |
|---|---|
| a pasta `plugins\` | `install.ps1` (ou você), se ainda não existir |
| `RealisticRainPlugin.dll` | `install.ps1` ou cópia manual |
| `RealisticRainPlugin.pdb` | `install.ps1`, quando existe na pasta do build (todas as configurações do build o geram) |

Pelo plugin, durante o uso:

| Arquivo | Quando |
|---|---|
| `RealisticRainPlugin.cfg` | criado na primeira execução, com os valores padrão comentados; regravado quando você muda algo no painel |
| `RealisticRainPlugin.cfg.tmp` | momentâneo: cada gravação do `.cfg` escreve aqui e depois renomeia |
| `RealisticRainPlugin.log` | log da sessão atual, recriado a cada inicialização do plugin (normalmente, a cada início do jogo) |
| `RealisticRainPlugin.log.old` | log da sessão anterior (ou o trecho anterior, quando o log passa de 4 MB) |
| `RealisticRainPlugin.write_test` | sonda de escrita na inicialização, apagada na hora |

Só com recursos de diagnóstico:

| Arquivo | Quando |
|---|---|
| `RealisticRainPlugin.frames.txt` | botão "Capture frame structure (2 frames)" da aba Debug, `[Debug] FrameDiagnostics=true` ou comando `capture_frames` |
| `RealisticRainPlugin.status.json` | com `[Debug] TestHarness=true` (regravado duas vezes por segundo) |
| `RealisticRainPlugin.commands` | escrito por scripts de teste; com `TestHarness=true` o plugin lê e apaga |
| `RealisticRainCaptures\` | com `TestHarness=true`: capturas `.png`, gravações, dumps de gotas `.csv` e de calibração `.txt` |

Se `bin\win_x64\plugins` não for gravável, o plugin grava esses arquivos em `Documentos\Euro Truck Simulator 2\`, a pasta de documentos do jogo. O caminho do `.cfg` em uso aparece no log e na aba General do painel.

## Primeira execução

1. Inicie o ETS2 com o renderizador DirectX 11.
2. O jogo mostra um aviso sobre plugins que usam recursos avançados do SDK. Confirme com **OK**: o jogo só chama `scs_telemetry_init`, e o plugin só começa a funcionar, depois dessa confirmação.
3. Na inicialização, o plugin cria `RealisticRainPlugin.cfg` (se ainda não existir) e `RealisticRainPlugin.log` ao lado da DLL. O log registra a versão do jogo, módulos relevantes (por exemplo, um proxy `dxgi.dll` como o do snowymoon), a GPU e o resultado da busca na memória. Avisos e erros também vão para o `game.log.txt` do jogo, com o prefixo `[RealisticRain]`. Se o `RealisticRainPlugin.log` não aparecer (nem na pasta alternativa), o jogo não inicializou o plugin: veja [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md).
4. Carregue um perfil e entre no caminhão com a câmera interna. A água só é desenhada na câmera interna (quando o tipo de câmera não pode ser lido da memória, o plugin assume a interna). Com o jogo pausado, a simulação também pausa.
5. **ALT+R** abre e fecha o painel. Com ele aberto, o jogo não recebe teclado nem mouse. Cada ajuste é gravado no `.cfg` assim que termina (ao soltar um controle deslizante, ao marcar uma caixa). Para trocar o atalho: General → Change Hotkey, ou `[General] MenuHotkey` no `.cfg` (exemplos: `ALT+R`, `CTRL+SHIFT+R`, `F10`). **ALT+C** liga e desliga o ar-condicionado, mas só depois de ligar o embaçado interno (que vem desligado: aba Clima do painel, "Embaçado interno", ou `[Climate] InteriorFog=true`); sem isso a tecla é só do jogo. O atalho se troca na aba Clima ou em `[Climate] AcHotkey`. O menu do snowymoon usa a tecla End.
6. Chuva: com `RainSource=Game` (padrão), a intensidade segue o clima do jogo se a leitura de memória estiver disponível; senão vale Rain Intensity (aba Rain). Para ver água a qualquer momento, escolha Rain source = Manual na aba Environment e ajuste Rain Intensity. A aba Debug mostra a fonte em uso. Os botões Rain, Clear, Cloudy, Storm e Auto da aba Environment só mudam o clima do jogo com Control game weather ligado (apenas single player); Custom não envia comandos.
7. Os planos dos vidros são medidos sozinhos com o vidro em vista (`[Glass] AutoCalibrate=true`); até lá valem os padrões de `[Glass]`. O andamento aparece na aba Debug, linha Windshield. Cada janela (portas, teto, inferiores) só passa a ser simulada depois de medida ou espelhada da janela do outro lado; o vidro de teto não tem par e precisa ser medido.
8. O `.cfg` pode ser editado com o jogo aberto: com `[Advanced] HotReload=true` (padrão), o plugin confere o arquivo a cada segundo e o recarrega quando ele muda. Valores fora da faixa são limitados, chaves desconhecidas vão para o log e vírgula decimal é aceita. Referência completa em [docs/CONFIGURATION.md](docs/CONFIGURATION.md).

## Desinstalação

### Com o script

```powershell
powershell -ExecutionPolicy Bypass -File tools\uninstall.ps1                # remove tudo
powershell -ExecutionPolicy Bypass -File tools\uninstall.ps1 -KeepConfig    # mantém RealisticRainPlugin.cfg
powershell -ExecutionPolicy Bypass -File tools\uninstall.ps1 -GameDir "D:\SteamLibrary\steamapps\common\Euro Truck Simulator 2"
```

O que o `tools/uninstall.ps1` faz:

- recusa rodar com o jogo aberto;
- sem `-GameDir`, acha o jogo como o `install.ps1` (registro da Steam, bibliotecas, `appmanifest` do jogo escolhido por `-Game`, `.exe` em `bin\win_x64`); sem o `appmanifest`, usa a pasta usual (`Euro Truck Simulator 2` ou `American Truck Simulator`). Se o jogo estiver em outra pasta, passe `-GameDir`;
- apaga de `bin\win_x64\plugins` todo arquivo cujo nome começa com `RealisticRainPlugin` (`.dll`, `.pdb`, `.cfg`, `.cfg.tmp`, `.log`, `.log.old`, `.frames.txt`, `.status.json`, `.commands`, `.write_test`), exceto o `.cfg` quando há `-KeepConfig`;
- apaga a pasta `bin\win_x64\plugins\RealisticRainCaptures\`;
- deixa a pasta `plugins\RealisticRainBackups\` (as cópias do `install.ps1`), a menos que haja `-RemoveBackups`;
- remove a pasta `plugins` só se ela ficar vazia, sem tocar em outros plugins do SDK;
- não altera nada do jogo e não olha a pasta alternativa em `Documentos\Euro Truck Simulator 2\`.

### À mão

Com o jogo fechado, apague de `<Euro Truck Simulator 2>\bin\win_x64\plugins\`:

1. `RealisticRainPlugin.dll`
2. `RealisticRainPlugin.pdb`
3. `RealisticRainPlugin.cfg` e, se existir, `RealisticRainPlugin.cfg.tmp`
4. `RealisticRainPlugin.log` e `RealisticRainPlugin.log.old`
5. se existirem: `RealisticRainPlugin.frames.txt`, `RealisticRainPlugin.status.json`, `RealisticRainPlugin.commands`, `RealisticRainPlugin.write_test` e a pasta `RealisticRainCaptures\`
6. a pasta `plugins\` só se ela ficar vazia (outras DLLs ali são de outros plugins)

Se o plugin usou a pasta alternativa, apague também, em `Documentos\Euro Truck Simulator 2\`, os arquivos `RealisticRainPlugin.*` e a pasta `RealisticRainCaptures\`. O resto dessa pasta é do jogo (perfis e configurações): não apague.

## Status

Níveis usados:

- **IMPLEMENTADO**: o código existe no repositório.
- **COMPILADO**: compila no build atual.
- **TESTADO**: verificado por testes unitários ou pela bancada offline `rain_lab`, sem o jogo.
- **VALIDADO NO JOGO**: observado e medido dentro do ETS2, no ambiente abaixo.

O que ainda não foi feito aparece como **pendente** ou **em andamento**, e um problema relatado que ainda não tem solução, como **em aberto**; nenhum desses termos é um nível.

Todo o código do commit `7e7e645` compila: o build e os testes unitários passaram em 2026-10-28.

Ambiente das medições:

- **Configuração:** ETS2 1.61.1.9 (DirectX 11), Windows 11, NVIDIA GeForce RTX 5070, 1920x1080, qualidade Ultra.
- **Medições de 2026-10-27/28:** feitas com o DAF XF Euro 6.
- **Sessões de teste no jogo 9, 10 e 11 (2026-10-28):** perfil de teste RainTest, DAF XF Euro 6 parado e snowymoon instalado.
- **Valores impostos pelo harness (comando `override`):** na sessão 9, velocidade, frenagem, aceleração, curva, vento, cobertura, chuva e limpador; nas sessões 10 e 11, só a chuva (0,52–0,60), com o limpador acionado pela alavanca do jogo. O caminhão não andou em nenhuma das três.

| Item | Nível | Medições e observações |
|---|---|---|
| Testes unitários (`rr_tests`): física das gotas, modelo de chuva, forças, vento, ciclos do limpador, gerador de impactos, ajuste dos vidros (inclusive vidro de teto e janelas inferiores), homografia, projeção, rastreamento das palhetas do jogo, `.cfg`, INI, atalhos, assinaturas | TESTADO | 84 testes, 0 falhas no build do commit `7e7e645` (2026-10-28), com `tools\build.ps1 -Test` ou `build\relwithdebinfo\rr_tests.exe`. O registro anterior, de 2026-10-27/28, tinha 79 testes. |
| Sistema de chuva na bancada `rain_lab` (jogo fechado), cenário `parked`, 1080p, Ultra, só para-brisa | TESTADO | GPU: simulação 0,176 ms (média), composição 0,110 ms, total 0,286 ms (média); CPU 0,030 ms por frame. Registro de 2026-10-27/28, anterior ao commit `7e7e645` (seis painéis e nova física da palheta). Tempos em 1440p e 4K: pendente. |
| Carregamento no ETS2 1.61.1.9 junto com o proxy `dxgi.dll` do snowymoon; água composta antes da HUD | VALIDADO NO JOGO | — |
| Céu da vista principal atrás do para-brisa com a repetição dos draws de vidro ligada (corrigido: ficava preto) | VALIDADO NO JOGO | Sessão 11 (2026-10-28), DAF XF Euro 6 com o snowymoon: o pixel de céu (1000, 250) da captura `sky_rain` passou de (0, 0, 0), na sessão 10, para (210, 233, 253), na sessão 11. Causa: o proxy do snowymoon reagia aos `OMSetRenderTargets` do plugin no meio do frame; os binds agora passam por `gfx::BindTargets`. A faixa de constantes de pixel do jogo (PS CB0: 16 constantes na posição 4368) foi detectada e restaurada com a faixa (log das sessões 10 e 11). |
| Água só no vidro real do caminhão (draws de vidro do jogo repetidos num buffer com 1/w de clip) | VALIDADO NO JOGO | DAF XF Euro 6. |
| Geometria dos vidros medida desse buffer (painéis por RANSAC) | VALIDADO NO JOGO | DAF XF. **Sessões 10 e 11 (2026-10-28):** para-brisa a 1,01 m do olho, inclinação 11,1°, largura 2,26–2,35 m, altura 0,77 m, borda inferior 0,54 m abaixo do olho; janela esquerda medida com 1,11–1,20 × 0,76–0,80 m, plano a 1,22–1,23 m do centro da cabine; janela direita medida na sessão 10 com 1,20 × 0,77 m, plano a 1,224 m. **Medições anteriores (2026-10-27/28):** inclinação 12,2–12,6°, largura ≥ 2,25 m; plano da janela esquerda a 1,222 m e da direita a 1,224 m do centro da cabine (cabine simétrica); janela da porta direita com 1,14 × 0,77 m quando inteira na tela. |
| Para-brisa e as duas janelas das portas simulados (3 painéis ativos no DAF XF) | VALIDADO NO JOGO | **6 capturas olhando à frente, à esquerda e à direita (2026-10-27/28):** GPU total 0,52–0,59 ms (simulação 0,37–0,40 ms, composição 0,13–0,20 ms); CPU do plugin 0,17–0,20 ms por frame; jogo a 107–160 FPS conforme a vista. **Sessão 9 (2026-10-28), 19 cenários com valores impostos pelo harness:** GPU 0,396–0,750 ms, CPU do plugin 0,107–0,667 ms, 162–199 FPS, até 83.719 gotas. No cenário com o clima do próprio jogo (chuva lida 0,01), GPU 0,064 ms e 395 FPS. **Sessões 10 e 11:** GPU 0,376–0,525 ms, 128–208 FPS. |
| Vidro de teto e janelas inferiores das portas (`[Glass] OtherWindows`, padrão `true`) | TESTADO (classificação e medição dos painéis); IMPLEMENTADO, COMPILADO (simulação desses painéis) | Testes `Calibration_RoofGlassIsAPaneOfItsOwn` e `Calibration_LowerDoorWindowIsAPaneOfItsOwn`. A janela da porta e a janela inferior são separadas pela altura em relação ao olho. Não validado no jogo, porque o DAF XF não tem esses vidros. Na sessão 10 o plugin criou no jogo os recursos desses painéis (Ultra: 16.384 gotas cada), mas nenhum deles chegou a ser medido. |
| Janela lateral abaixada: a água acompanha o vidro e a borracha da porta a remove | IMPLEMENTADO, COMPILADO, TESTADO (testes unitários e `rain_lab`, sem o visual) | Desde 2026-11-09 a água segue o vidro quadro a quadro (`sim::WindowMotion`, a arquitetura 7.8), no lugar da mediana de leituras com um salto só. **Não validado no jogo**: o build novo não rodou em nenhum jogo. O log da sessão 10 (método antigo) registra a detecção do vidro abaixado (janela esquerda, 0,34 m); o comportamento da água nunca foi verificado no jogo. |
| Água do para-brisa levada para as janelas das portas em volta da coluna A, em forma simplificada | IMPLEMENTADO, COMPILADO | As gotas que o ar tira pela borda lateral do para-brisa reaparecem na borda dianteira da janela da porta daquele lado, na altura em que saíram, já escorrendo para trás a 0,5 m/s, até 64 por lado e por frame (`shaders/sim.hlsl`, `src/graphics/rain_system.cpp`). O escoamento em volta da coluna não é modelado. Não validado no jogo. A versão de 3 painéis medida em 2026-10-27/28 ainda não tinha essa transferência. |
| Cobertura pela profundidade da cena (pontes, túneis, coberturas) e, com o clima do jogo, pelo valor de chuva no veículo lido da memória | IMPLEMENTADO, COMPILADO | A sonda rodou nos cenários da sessão 9 (estados "open sky", "covered" e "no view"), mas o resultado não foi conferido com a cena. Não validado no jogo. |
| Qualidade dinâmica (`[Visual] DynamicQuality`, `GpuBudgetMs`) | IMPLEMENTADO, COMPILADO | Ainda não validado no jogo. |
| Sobreposição de vetores de depuração (`[Debug] ShowVectors`) | IMPLEMENTADO, COMPILADO | Ainda não validado no jogo. |
| Varredura da projeção da câmera a cada 4 frames | IMPLEMENTADO, COMPILADO | Ainda não validado no jogo. |
| Visualização de depuração Contact (`[Debug] View=Contact`, `DebugView::Contact` = 9) | VALIDADO NO JOGO | Sessão 11 (2026-10-28), motor ligado: as duas palhetas do jogo aparecem como faixas radiais limpas. As palhetas do jogo só se movem com o motor ligado. |
| Leituras da memória do jogo (executor do console, clima, chuva no veículo, câmera, limpador) | VALIDADO NO JOGO | Sessão 9: as cinco leituras foram encontradas na 1.61.1.9 em 766 ms. Sessões 10 e 11: o modo do limpador lido da memória acompanhou a alavanca acionada pelo script (modo 2, depois 0), e o limpador do plugin ligou em "slow". A exatidão dos valores de clima e de chuva não foi conferida. |
| Física da palheta: nenhuma gota passa por ela; as gotas varridas são levadas à frente (`kDropCarried`) e recolhem a película numa onda de água | IMPLEMENTADO, COMPILADO | Está só no shader, sem teste unitário. Não validado no jogo. A palheta simulada ainda usa o layout tandem padrão e o próprio tempo, não a palheta do jogo. |
| Rastreamento das palhetas reais do jogo (`src/simulation/wiper_tracking.*`): faixas das palhetas em cada frame (RANSAC); pivôs, alcance e curso dos braços ao longo de uma varredura | TESTADO; ligação à simulação **em andamento** | 3 testes unitários (`Wiper_FindsBothBladesInOneFrame`, `Wiper_CalibratesPivotsAndReachOverASweep`, `Wiper_IgnoresStillAndShortContact`). No commit `7e7e645` o módulo ainda não está ligado ao `RainSystem`, então o limpador simulado não segue a palheta do jogo. |
| Embaçado interno e ar-condicionado (`src/simulation/cabin_fog.*`, ALT+C, `[Climate]`) | Modelo, véu e voz do ventilador: TESTADO; no jogo: VALIDADO NO JOGO em parte; `PSFogRest` e som: COMPILADO | Desligado por padrão (`Climate.InteriorFog=false`; o harness o liga nas sessões). Modelo: 5 testes unitários (`tests/test_cabin_fog.cpp`; suíte de 374, 0 falhas em 09/11/2026 e de 379 em 10/11/2026) e o `rain_lab` (cenário `fog_ac`: +0,015 a +0,02 ms de composite em 1080p, Alta, RTX 5070, medido na versão 1). Voz: 4 testes (`tests/test_air_voice.cpp`), medidas das amostras; ninguém ouviu a versão 2. No jogo (ETS2, RainTest, parado, chuva 0,6, 09/11/2026, sessões s142g, s142h e s142j; 15 e 17 verificações do Scania 113H, sem falha): com o ar ligado, a média do para-brisa vai de 0,97 a 0,007 em 50 s; janela abaixada limpa em 70 s parada (0,016) e em 25 s a 90 km/h emulados (0,018); o vidro abaixado leva a condensação (painel direito 0,24 contra 0,97 no esquerdo); com a opção desligada o ar não liga; ALT+C e o aviso (pelo comando) funcionam; todo o vidro de jogo do para-brisa e das portas recebe o véu. Não validado: o aspecto do véu instalado (o usuário não julgou), o som (ninguém ouviu a versão 2), aviso disparado sozinho, dirigindo de verdade; `PSFogRest` não desenhou nenhum pixel nesses caminhões. |
| Testes unitários, árvore de trabalho de 10/11/2026 | TESTADO | 379 testes, 0 falhas (00:03, `tools\build.ps1 -Test`); eram 374 em 09/11/2026. Novos: 2 do `ProjectionSteadier` e 3 de `tests/test_upload_reader.cpp`. |
| Campo de visão a cada quadro pela primeira vista do jogo (zoom interno seguido), `sim::UploadReader`, `ProjectionSteadier` mais rápido (a arquitetura seção 12) | IMPLEMENTADO, COMPILADO, TESTADO; **VALIDADO NO JOGO** em um caminhão | Sessão 142w (10/11/2026, ETS2 1.62.1, Volvo FH16 2012 parado, chuva 0,6, 90 a 101 fps): zoom 55,41° → 26,61° e de volta seguido em todo quadro nas três vistas (direita 19 / 19 quadros, para-brisa 20 / 24, esquerda 21 / 26), 0 quadros no valor anterior, FOV desenhado igual ao da primeira vista do jogo nos 345 / 387 / 420 quadros rastreados; antes (142n) o para-brisa só chegou a 46,83°. Não validado: outros caminhões, ATS, jogo sem o snowymoon, jogo sem essa primeira vista, abaixo de cerca de 85 fps (fora a gravação de 6 fps). As varreduras a cada 16 quadros e a 0,5 MB são COMPILADO e não rodaram no jogo. |
| Vidro seco em repouso (`dryIdle`) | IMPLEMENTADO, COMPILADO, **VALIDADO NO JOGO** em um caminhão | Sessões 142p, 142u, 142v, 142w: em repouso em 100 % das amostras; GPU do plugin 1,84 ms na chuva → 0,00 ms em repouso; 1 s depois da volta da chuva estava acordado. O frame rate nos quatro estados medidos difere menos que a variação entre execuções (4 a 8 fps): **o custo em fps do plugin não pode ser dito**; só o tempo de GPU do plugin foi medido. |
| Custo dentro do quadro do jogo: leitura das constantes (`constantsMs`), repetição de vidro limitada, hooks medidos | IMPLEMENTADO, COMPILADO, medido no jogo | RTX 5070: 0,041 a 0,054 ms por quadro nas constantes (sessão 142y; 0,135 a 0,145 na 142w, antes de as varreduras irem a cada 16 quadros); na 142w, 4 repetições de vidro (0,005 ms); hooks no máximo 0,228 ms (5375 draws, 7142 chamadas). Relato de um jogador com RX 6800 XT (fps baixo): a explicação (memória mapeada *write-combined*) **não foi verificada**; nada foi medido em AMD nem no TruckersMP. |
| Janela de porta fechada embaçada até a borracha (`windowLowered`, curso > 0,02 m) | IMPLEMENTADO, COMPILADO, **VALIDADO NO JOGO** em um caminhão | Sessão 142t, Volvo FH16 2012: topo e frente da janela direita embaçados, sem zoom e com zoom. |
| Véu da película de fora retirado (`Visual.WetGlass` aposentada; as microgotas ficam) | COMPILADO | Decisão do usuário (09/11/2026). Rodou no jogo nas sessões 142n a 142w sem verificação sobre isso; o aspecto não foi julgado em imagens. |
| Vários monitores | Vista larga (`r_multimon_mode 0`): TESTADO só no laboratório; modos de várias vistas (1 a 4): água em cada vista, VALIDADO NO JOGO só no modo 4 | Modo 4 numa tela só: ETS2 com três e com duas vistas, ATS com três (sessões 167b a 169f). Monitores de verdade e Surround/Eyefinity não testados. |
| Demais recursos: painel ALT+R, controle do clima do jogo, composição de reserva no `Present`, demais visualizações de depuração | IMPLEMENTADO, COMPILADO | Partes cobertas pelos testes unitários da primeira linha. Nenhuma validação no jogo registrada aqui. |
| Ferramentas de depuração avançada pedidas pelo usuário: vista da máscara dos vidros com as cores dos painéis e o vidro deixado de fora em vermelho, movimento livre da cabeça na cabine, testes com todos os caminhões | pendente | Ainda não implementadas. |

## Limitações conhecidas

Estado em 2026-10-28 (commit `7e7e645`):

- **Aparência do vidro — em aberto.** No teste no jogo de 2026-10-28, o usuário relatou que o vidro passou a aparecer só como um plano, em vez do vidro 3D de antes. Ainda não foi corrigido nem revalidado no jogo. Depois desse relato, a sessão 11 corrigiu o céu preto atrás do para-brisa. Ainda não foi conferido com o usuário se essa correção muda o que ele relatou.
- **Painéis planos.** Cada painel é simulado num plano ajustado ao vidro do jogo, e a água chega à tela pela homografia desse plano (`src/simulation/glass_mapping.h`, `shaders/composite.hlsl`). O vidro do jogo decide onde a água aparece, mas a curvatura do vidro (por exemplo, cantos curvos do para-brisa junto às colunas A) não entra na simulação. A aproximação já estava prevista na seção 12 de o estudo de viabilidade (interno).
- **Água da coluna A simplificada:** as gotas que saem pela borda lateral do para-brisa reaparecem na borda dianteira da janela da porta, sem modelar o escoamento em volta da coluna. Isso não foi validado no jogo (veja a tabela acima).
- **Limpador simulado não é o do jogo — em andamento.**
  - O limpador do plugin usa um layout tandem padrão e o próprio tempo, não as palhetas do caminhão.
  - No teste de 2026-10-28, o usuário relatou três problemas: o limpador simulado não corresponde à palheta do jogo, algumas gotas passavam pela borracha e não se formava um volume de água com a passagem da palheta.
  - Depois disso, a física da palheta foi refeita: nenhuma gota passa e a água se junta numa onda à frente. A nova física não foi validada no jogo.
  - O módulo que mede as palhetas reais (`src/simulation/wiper_tracking.*`) está TESTADO por testes unitários e ainda não está ligado à simulação.
  - O SDK só informa ligado/desligado. Sem a leitura de memória, a velocidade vem de `[Wipers] Speed`.
  - As palhetas do jogo só se movem com o motor ligado.
- **Coalescência pouco visível — em aberto.** No mesmo teste, o usuário pediu gotas que se juntem e cresçam, e gotas maiores que escorram mais rápido, inclusive quando empurradas de lado. A coalescência (`CSMergeFind` em `shaders/sim.hlsl`) e a lei tamanho-velocidade (`StepDrop` em `shaders/common/drop_physics.hlsli`) existem. Mesmo assim, na gravação de 4 s do mapa de altura com o caminhão parado (sessão 9), as gotas pequenas somem em vez de crescer. O ajuste está pendente.
- **Vidro de teto e janelas inferiores** nunca foram vistos no jogo: o DAF XF não tem esses vidros.
- **Cobertura de testes no jogo:** só ETS2 1.61.1.9 e, nas medições de geometria, só o DAF XF Euro 6. Outros caminhões (inclusive de mods) e outras versões do jogo não foram verificados. As leituras de memória dependem de assinaturas de bytes da 1.61.1.9. Estão pendentes as ferramentas para trocar de caminhão nos testes, mover a cabeça livremente na cabine e ver a máscara dos vidros por painel.
- **`rain_lab --calib` no commit `7e7e645`:** a saída mede só as janelas das portas esquerda e direita, não o vidro de teto nem as janelas inferiores. A tabela de nomes `kinds[]` (`tools/rain_lab/main.cpp`) tem 4 entradas para os 5 valores de `GlassPane::Kind`, então o vidro de teto aparece como "other" e um painel do tipo `Other` lê além do fim da tabela. A correção, que também lista as seis posições de painel, está em andamento (alteração local ainda não commitada).
- **Só DirectX 11.**
- **Vento:** o SDK não fornece vento; o vento ambiente é o configurado em `[Weather]`.
- **Presets de clima:** com `ControlGameWeather=false`, clicar num preset só grava `WeatherPreset` no `.cfg`; a chuva simulada não usa esse valor. Para chuva sem depender do jogo, use Rain source = Manual.
- **Mods:** a compatibilidade exigida e verificada é só com o snowymoon; outros mods gráficos, overlays e o TruckersMP estão fora do escopo.
- **Vários monitores (2026-11-12):** nos modos de várias vistas do jogo (`r_multimon_mode` 1 a 4, cada monitor com a própria vista e projeção) cada vista recebe a sua água, com a câmera girada como o jogo gira aquela vista. Com dois monitores, as duas vistas ficam giradas meio campo de visão para os lados, com a cabeça olhando pela emenda. Testado só no modo 4 numa tela só: no ETS2 com três e com duas vistas, no ATS com três. Monitores de verdade e Surround/Eyefinity não. A vista larga sobre a imagem toda (`r_multimon_mode 0`) só foi testada no laboratório.
- **Retrovisores externos e o embaçado interno (2026-11-10):** o vidro refletor dos retrovisores externos, visto através de uma janela de porta embaçada, fica limpo (sessão 142t); o jogo desenha esse vidro depois do composite do plugin. Não corrigido.
- **Desempenho em placa AMD (2026-11-09):** um jogador com RX 6800 XT relatou fps baixo com o plugin ligado. A causa **não foi verificada** (não há placa AMD no PC de desenvolvimento); as mudanças de 10/11/2026 (leitura em fluxo das constantes, limites da repetição de vidro, repouso do vidro seco) dependem de um novo log dele para serem confirmadas. O custo em fps do plugin não pode ser dito com as medições feitas.
- **Campo de visão pela primeira vista do jogo (2026-11-10):** validado em um caminhão (Volvo FH16 2012) e um jogo (ETS2 1.62.1); outros caminhões, o ATS e o jogo sem o snowymoon não foram vistos.
- **Saída lenta do jogo:** fechar o jogo leva cerca de 95 s por causa do desligamento do `color_feedback` (ASUS AURA) do próprio jogo. Acontece também sem o plugin (experimento de controle). Veja [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md).

## Ferramentas e testes

| Ferramenta | Uso |
|---|---|
| `tools/build.ps1` | Configura e compila com CMake + Ninja; opções `-Config`, `-Test`, `-Install`, `-Dev`, `-Game`, `-Clean`. |
| `tools/install.ps1` | Copia a DLL e o PDB para o jogo (ETS2 ou ATS), com cópia de segurança do que substitui; opções `-BuildDir`, `-GameDir`, `-Game`, `-NoBackup`, `-Dev`. |
| `tools/uninstall.ps1` | Remove os arquivos do plugin do jogo; opções `-GameDir`, `-Game`, `-KeepConfig`, `-RemoveBackups`. |
| `build\relwithdebinfo\rr_tests.exe` | Testes unitários (framework próprio em `tests/test_framework.h`, sem dependências). Um argumento opcional filtra pelo nome, por exemplo `rr_tests.exe Physics_`. |
| `build\relwithdebinfo\rain_lab.exe` | Bancada offline (`tools/rain_lab/main.cpp`): roda o mesmo `RainSystem` do plugin num dispositivo D3D11 real, sobre uma captura de tela, com telemetria sintética e cenários roteirizados (`--list` mostra todos; por exemplo `parked`, `drizzle`, `highway120`, `crosswind`, `braking`, `wipers`, `tunnel`, `rainstop`, `storm`). Gera PNGs, um CSV de estatísticas (`timeline.csv`, cerca de 10 linhas por segundo simulado) e tempos de GPU medidos. Uso básico: `rain_lab.exe --bg <imagem> --out <pasta> --scenario parked`. Outras opções: `--record início,fim,fps` (sequências de quadros para o `analyze_rain.py`), `--world-depth <m>` (distância da cena vista pelo vidro, para testes de cobertura) e `--calib <arquivo>` (repete a calibração dos vidros sobre um dump de calibração do harness; veja [Limitações conhecidas](#limitações-conhecidas)). O que depende do jogo (profundidade, projeção, telemetria, clima) é sintetizado e ainda precisa de validação no jogo. |
| `tools/analyze_rain.py` | Mede a água em gravações (do harness ou do `rain_lab`): cobertura, gotas, fluxo, persistência, secagem e cintilação. Requer `numpy` e `opencv-python-headless`. |
| `tools/game_input.ps1` | Funções auxiliares para testes no jogo (carregar com dot-source): foco na janela, teclas por scan code (o jogo lê DirectInput) e capturas de tela. |

## Estrutura do repositório

| Pasta | Conteúdo |
|---|---|
| `src/core/` | entrada da DLL e exports do SDK (`plugin_main.cpp`, `RealisticRainPlugin.def`), orquestrador `Plugin` (`plugin.cpp`), estatísticas e versão |
| `src/telemetry/` | canais e eventos do SCS SDK (`telemetry.cpp`) e leituras opcionais da memória do jogo (`game_memory.cpp`) |
| `src/game/` | `TelemetrySnapshot`, o estado lido do SDK (`game_state.h`) |
| `src/hooks/` | MinHook (`hook_manager.cpp`), DXGI (`dxgi_hooks.cpp`), contexto D3D11 (`d3d11_hooks.cpp`), WndProc e DirectInput 8 (`input_hooks.cpp`) |
| `src/graphics/` | `RainSystem` (simulação e composição na GPU, buffer de vidro, calibração, cobertura), `FrameTracker` (estrutura do frame, profundidade da cena, ponto antes da HUD), utilitários D3D (backup de estado, `gfx::BindTargets`, faixas de constant buffer) e capturas PNG |
| `src/simulation/` | modelos em CPU: chuva, impactos, vento, limpadores, rastreamento das palhetas do jogo (`wiper_tracking`, ainda não ligado), forças no vidro, calibração dos vidros (seis posições de painel), homografia tela → vidro, projeção da câmera e a referência em CPU da física da GPU |
| `src/ui/` | overlay Dear ImGui (`overlay.cpp`) e painel (`panel.cpp`) |
| `src/config/` | `.cfg` com esquema único (`config.cpp`), parser INI e atalhos de teclado |
| `src/debug/` | watchdog de travamentos e harness de testes |
| `src/utils/` | log, busca de padrões de bytes, RNG, vetores, SEH, tipos compartilhados com o HLSL |
| `shaders/` | HLSL compilado pelo `fxc` no build e embutido na DLL; `shaders/common/*.hlsli` é compartilhado com o C++ |
| `tests/` | testes unitários (`rr_tests`) |
| `tools/` | scripts de build, instalação e desinstalação, `rain_lab`, `analyze_rain.py`, `game_input.ps1` |
| `cmake/` | compilação dos shaders (`CompileShaders.cmake`, `Shaders.cmake`) |
| `external/` | SCS SDK 1.16, Dear ImGui v1.93.0, MinHook v1.3.4 |
| `docs/` | documentação |

O `CMakeLists.txt` já inclui `src/weather/*.cpp` no build, mas essa pasta não tem código: o controle de clima está em `src/core/plugin.cpp` (`ApplyWeatherPreset`) e as leituras de clima em `src/telemetry/game_memory.cpp`.

## Documentação

- [docs/BUILDING.md](docs/BUILDING.md) — compilação
- [docs/CONFIGURATION.md](docs/CONFIGURATION.md) — configuração (`RealisticRainPlugin.cfg`)
- [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md) — solução de problemas

## Terceiros

- SCS SDK 1.16 — `external/scs_sdk/` (licença em `external/scs_sdk/LICENSE.txt`)
- Dear ImGui v1.93.0 — `external/imgui/` (MIT, `external/imgui/LICENSE.txt`)
- MinHook v1.3.4 — `external/minhook/` (licença em `external/minhook/LICENSE.txt`)
- Cabeçalhos da API de add-ons do ReShade — `external/reshade/` (BSD-3, `external/reshade/LICENSE.md`)

## Licença

RealisticRain é software livre, distribuído sob a **GNU General Public License v3.0** ([LICENSE](LICENSE)): você pode usar,
estudar, modificar e redistribuir; quem distribuir uma versão modificada precisa publicar o código dela sob a mesma licença. As
bibliotecas de terceiros acima mantêm as próprias licenças, todas compatíveis com a GPL-3.0.

O plugin não é afiliado à SCS Software. Euro Truck Simulator 2 e American Truck Simulator são marcas da SCS Software.
