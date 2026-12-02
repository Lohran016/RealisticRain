# Compilação, instalação e ferramentas de teste

Este guia explica como compilar o Realistic Rain a partir do código-fonte, instalar a DLL no Euro Truck Simulator 2 e usar as ferramentas de verificação do repositório: os testes unitários (`rr_tests`), a bancada offline `rain_lab` e o script `tools/analyze_rain.py`. Tudo foi conferido no código do commit `7e7e645` (branch `rainreal/sky-wiper-six-panes`): `CMakeLists.txt`, `cmake/`, `shaders/`, `tools/`, `src/` e `tests/`. Onde a árvore de trabalho já difere desse commit, o texto avisa. A pesquisa que originou o projeto está em [o estudo de viabilidade](../o estudo de viabilidade).

Níveis de status usados:

| Nível | Significado |
|---|---|
| IMPLEMENTADO | O código existe. |
| COMPILADO | Faz parte do build atual e compila. |
| TESTADO | Exercitado pelos testes unitários ou pela bancada offline `rain_lab`, com o jogo fechado. |
| VALIDADO NO JOGO | Conferido dentro do ETS2. |

Os números medidos citados são de 27 e 28/10/2026, com ETS2 1.61.1.9 em DirectX 11, Windows 11, NVIDIA GeForce RTX 5070, 1920x1080 e qualidade Ultra. As sessões no jogo 9, 10 e 11 (28/10/2026) rodaram na mesma máquina, no perfil de teste RainTest, com o DAF XF Euro 6; cada número delas cita a sessão. Valores de desempenho que não aparecem aqui não foram medidos.

Os comandos abaixo partem da raiz do repositório.

## Resumo rápido

```powershell
# O script encontra o Visual Studio e carrega o ambiente de compilação sozinho.
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Test      # compila em RelWithDebInfo e roda os testes unitários
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Install   # compila e copia a DLL para o jogo (com o jogo fechado)
```

As saídas ficam em `build\relwithdebinfo\`: `RealisticRainPlugin.dll` (o plugin), `rr_tests.exe` (testes unitários) e `rain_lab.exe` (bancada offline).

## 1. Pré-requisitos

| Item | Usado para | Observações |
|---|---|---|
| Windows x64 | Único alvo do projeto | O `CMakeLists.txt` para com `RealisticRain targets 64-bit Windows only (Euro Truck Simulator 2 win_x64).` fora do Windows ou num ambiente de compilação de 32 bits. As medições foram feitas no Windows 11. |
| Visual Studio Build Tools 2022 ou mais novo, com a carga de trabalho **Desenvolvimento para desktop com C++** (`Microsoft.VisualStudio.Workload.VCTools`) | Compilador MSVC x64 com C++20 (o código usa `std::format`) e o `vcvars64.bat` | O `build.ps1` não fixa versão: usa a instalação mais recente que tenha o componente `Microsoft.VisualStudio.Component.VC.Tools.x86.x64`. O build de referência (o das medições) usou o Build Tools instalado em `C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools`, segundo o `CMakeCache.txt` desse build; outras versões não foram verificadas aqui. |
| Windows SDK 10 | `fxc.exe` (shaders), `rc.exe` (`src/core/version.rc`) e as bibliotecas `d3d11`, `dxgi`, `dxguid`, `dinput8`, `windowscodecs`, `shlwapi`, `ole32` e `version` | Componente da carga de trabalho C++; confira no Visual Studio Installer se está marcado. O build de referência usou o SDK 10.0.26100.0. |
| CMake 3.25 ou mais novo e Ninja | Configurar (`cmake -G Ninja`) e compilar | Podem estar no `PATH` ou vir do componente **C++ CMake tools for Windows** (`Microsoft.VisualStudio.Component.VC.CMake.Project`) do próprio Visual Studio (seção 1.1). |
| Python 3 com `numpy` e `opencv-python-headless` | Apenas `tools/analyze_rain.py` | `python -m pip install numpy opencv-python-headless` |
| Euro Truck Simulator 2 (Steam) no renderizador DirectX 11 | Rodar o plugin | Só o DX11 é suportado (seção 6.3). |
| GPU com Direct3D 11 em hardware | Rodar o `rain_lab` | O `rain_lab` cria um dispositivo `D3D_DRIVER_TYPE_HARDWARE` (feature level 11_1 ou 11_0) no adaptador padrão do sistema. |

Nada é baixado durante o build. As dependências estão em `external/`, com a versão registrada em `external/*/VERSION.txt`: Dear ImGui v1.93.0, MinHook v1.3.4 e os headers do SCS SDK 1.16. O framework de testes é próprio (`tests/test_framework.h`), sem bibliotecas de terceiros.

### 1.1 O que o `build.ps1` faz quando falta alguma ferramenta

A função `Import-VsEnvironment` de `tools/build.ps1` prepara o ambiente antes de chamar o CMake:

| Situação | Comportamento |
|---|---|
| O shell já é um prompt de desenvolvedor (`VCToolsInstallDir` definido e `cl.exe` no `PATH`) | Usa o ambiente como está, sem `vswhere` e sem alterar o `PATH`. Nesse caso `cmake` e `ninja` precisam estar acessíveis no próprio shell. |
| `vswhere.exe` ausente em `%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\` | Para com `vswhere.exe not found - install Visual Studio Build Tools with the C++ workload.` |
| Nenhuma instalação com o toolset x64 | Para com `No Visual Studio installation with the x64 C++ toolset was found.` |
| Instalação encontrada | Mostra `Using toolchain: <pasta>`, executa `VC\Auxiliary\Build\vcvars64.bat` e copia as variáveis de ambiente resultantes para a sessão do PowerShell. |
| `cmake.exe` fora do `PATH` | Coloca no início do `PATH` a cópia do Visual Studio: `<VS>\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin`. |
| `ninja.exe` fora do `PATH` | Coloca no início do `PATH` a cópia do Visual Studio: `<VS>\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja`. |
| Nem `PATH` nem o componente de CMake do Visual Studio | O script não baixa nada. Sem `cmake`, o PowerShell para com erro de comando não reconhecido; sem `ninja`, o configure falha e o script para com `CMake configure failed`. |
| CMake anterior a 3.25 (inclusive a cópia do Visual Studio) | O configure falha no `cmake_minimum_required(VERSION 3.25)`. Coloque um CMake mais novo no `PATH`: o script só recorre à cópia do Visual Studio quando não há `cmake.exe` no `PATH`. |
| `fxc.exe` não encontrado | O configure falha no `find_program(RR_FXC fxc ... REQUIRED)` de `cmake/CompileShaders.cmake` (seção 4.1). |

## 2. Compilar com `tools/build.ps1`

| Parâmetro | Valores | Padrão | Efeito |
|---|---|---|---|
| `-Config` | `Release`, `RelWithDebInfo`, `Debug` | `RelWithDebInfo` | Tipo de build. A pasta de saída é `build\<config em minúsculas>`. |
| `-Test` | switch | desligado | Depois do build, roda `ctest --test-dir <pasta> --output-on-failure`. |
| `-Install` | switch | desligado | Depois do build (e dos testes, se pedidos), roda `tools\install.ps1 -BuildDir <pasta> -Game <jogo>` (e `-Dev`, se pedido). |
| `-Dev` | switch | desligado | Com `-Install`: instala também a `RealisticRainDev.dll`, só na máquina do desenvolvedor (seção 6.1). |
| `-Game` | `ets2`, `ats` | `ets2` | Com `-Install`: o jogo em que instalar, repassado ao `install.ps1`. Não muda o que é compilado: a mesma DLL serve aos dois jogos (a DLL descobre o jogo pelo id do SDK, a arquitetura 4.1). |
| `-Clean` | switch | desligado | Apaga `build\<config>` antes de configurar. |

O que o script executa, em ordem (qualquer falha interrompe o resto):

1. Prepara o ambiente do Visual Studio (seção 1.1).
2. Com `-Clean`, apaga a pasta da configuração escolhida.
3. `cmake -S <raiz> -B build\<config> -G Ninja -DCMAKE_BUILD_TYPE=<Config>`. O configure roda em toda chamada, então arquivos novos e a linha `// entries:` dos shaders são sempre relidos.
4. `cmake --build build\<config>`: todos os alvos (DLL, `rain_lab`, `rr_tests`).
5. Com `-Test`, o `ctest`; se falhar, o script para com `Unit tests failed`.
6. Com `-Install`, o `install.ps1`; se falhar, o script para com `Install failed`.

```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1                          # RelWithDebInfo
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Config Release -Clean   # Release do zero
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Config Debug -Test      # Debug + testes
```

Observações:

- O script resolve a raiz do repositório a partir da própria localização, então pode ser chamado de qualquer pasta.
- O exemplo no cabeçalho do script descreve a chamada sem parâmetros como "Release build", mas o padrão real é `RelWithDebInfo`.
- O `-Install` repassa `-Dev` e `-Game`, mas não `-GameDir`. Se o jogo não estiver numa biblioteca Steam detectável, rode `tools\install.ps1` diretamente (seção 6.1). Para o ATS: `tools\build.ps1 -Install -Game ats` (IMPLEMENTADO e COMPILADO; nunca executado).
- `-ExecutionPolicy Bypass` libera a execução do script só para essa chamada, sem mudar a política do sistema.

### 2.1 Sem o script

Num prompt de desenvolvedor **x64** (por exemplo, "x64 Native Tools Command Prompt"), na raiz do repositório:

```bat
cmake -S . -B build\relwithdebinfo -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build\relwithdebinfo
cmake --build build\relwithdebinfo --target rr_tests
ctest --test-dir build\relwithdebinfo --output-on-failure
```

- Num prompt x86, o configure para na verificação de 64 bits.
- Para indicar o `fxc.exe` à mão, acrescente `-DRR_FXC="<caminho do fxc.exe>"` ao configure.
- O configure procura o `fxc.exe` mesmo que você só vá compilar `rr_tests`.
- O projeto só usa o gerador Ninja (uma configuração por pasta). Outros geradores não foram testados, e o `install.ps1` espera a DLL diretamente na pasta passada em `-BuildDir`.

## 3. Alvos e opções de compilação

| Alvo | Tipo | Fontes | Observações |
|---|---|---|---|
| `rr_minhook` | biblioteca estática | `external/minhook` | Hooks inline (MinHook, decodificador `hde64`). |
| `rr_imgui` | biblioteca estática | `external/imgui` e os backends `imgui_impl_dx11` e `imgui_impl_win32` | Interface do painel. |
| `rr_core` | biblioteca estática | `src/utils`, `src/config`, `src/simulation`, `src/game` | Núcleo testável, sem D3D e sem jogo. Tem `shaders/` no include path para compilar os `.hlsli` compartilhados (seção 4.3). Inclui `src/simulation/wiper_tracking.*` (rastreamento das palhetas do jogo, seção 7), que ainda não é usado pelo renderizador. |
| `rr_plugin` | biblioteca estática | `src/core` (menos `plugin_main.cpp`), `src/telemetry`, `src/hooks`, `src/graphics`, `src/weather`, `src/ui`, `src/debug` e os headers de shader gerados | Tudo menos os pontos de entrada do SDK, para que o `rain_lab` rode o renderizador real fora do jogo. Linka `d3d11`, `dxgi`, `dxguid`, `dinput8`, `windowscodecs`, `shlwapi`, `ole32` e `version`. Hoje `src/weather/` não tem arquivos versionados, e o glob dela não encontra nada. |
| `RealisticRainPlugin` | DLL | `src/core/plugin_main.cpp`, `src/core/version.rc`, `src/core/RealisticRainPlugin.def` | O plugin. Exporta `scs_telemetry_init` e `scs_telemetry_shutdown`. |
| `rain_lab` | executável | `tools/rain_lab/main.cpp` | Bancada offline (seção 8). Linka `rr_plugin`. |
| `rr_tests` | executável | `tests/*.cpp` | Testes unitários (seção 7). Linka só `rr_core`. Registrado no CTest como `unit_tests`. |

Opções definidas no `CMakeLists.txt`:

- C++20 sem extensões. Nos alvos do projeto: `/W4 /permissive- /Zc:__cplusplus /utf-8`, com os avisos C4100 e C4201 desligados. Avisos de C++ não interrompem o build; nos shaders, interrompem (seção 4.1).
- CRT estático (`/MT`, ou `/MTd` em Debug): a DLL não depende do Visual C++ Redistributable na máquina do jogador.
- `/Zi` e `/DEBUG:FULL` em todas as configurações (sempre há `.pdb`, inclusive em Release), com `/OPT:REF /OPT:ICF` no link.
- `project(RealisticRain VERSION 0.2.1)` vira `RR_VERSION_STRING` (registrado no log ao iniciar) e o `FileVersion` de `version.rc`.
- As listas de fontes usam `file(GLOB ... CONFIGURE_DEPENDS)`: um `.cpp` novo numa dessas pastas entra no build sem editar o `CMakeLists.txt`.

## 4. Shaders

### 4.1 Como são compilados

Os shaders são compilados no build pelo `fxc.exe` do Windows SDK e embutidos na DLL como bytecode. Por isso o plugin não depende do `d3dcompiler_47.dll` em tempo de execução, e erros de shader aparecem na compilação.

Todo `shaders/*.hlsl` declara suas entradas na **primeira linha**. Exemplo real (`shaders/composite.hlsl`):

```hlsl
// entries: vs:VSFullscreen=fullscreen_vs ps:PSComposite=composite_ps
```

Cada item tem a forma `<estágio>:<função>=<nome>`:

- `estágio` é `cs`, `vs` ou `ps` e define o perfil `cs_5_0`, `vs_5_0` ou `ps_5_0`;
- `função` é a função de entrada dentro do `.hlsl`;
- `nome` é o nome do header gerado e da variável com o bytecode.

O `cmake/Shaders.cmake` lê essa linha (`file(STRINGS ... LIMIT_COUNT 1)` e uma expressão regular) e chama, para cada item, a função `rr_compile_shader` de `cmake/CompileShaders.cmake`, que gera um comando deste tipo:

```text
fxc /nologo /O3 /WX /Ges /Qstrip_debug /Qstrip_priv /T <perfil> /E <função> /I shaders /Vn <nome> /Fh build\<config>\generated\shaders\<nome>.h shaders\<arquivo>.hlsl
```

**Otimização** (desde 2026-11-17). Todo shader que o jogo roda é compilado com `/O3`, a otimização mais pesada do `fxc`. As duas composições que só as vistas de depuração desenham (`composite_ps` e `composite_side_ps`; também o A/B `override variants 0` do harness) usam `/Od`, sem otimização, e sem `/WX` (sem otimização o `fxc` avisa de "variáveis possivelmente não inicializadas", X4000, que a análise do `/O3` resolve; lá esses avisos não viram erro): o mesmo código, compilado em 73 s em vez de 1010 s, e mais lento na GPU - só numa vista de depuração; nada muda no que o jogador vê. Medido (2026-11-17, um `fxc` por vez): `composite_ps` 1010 s em `/O3`, 1102 s em `/O1`, 1105 s em `/O0` (esses dois com outra carga na CPU: não ajudam), 73 s em `/Od` (130 avisos); `composite_fx_ps` 627 s e `composite_play_ps` 717 s em `/O3`. As variantes compilam em paralelo: o build dura o que a mais lenta dura, agora `composite_play_ps` (cerca de 12 min, antes 17). O nível de cada shader é o argumento `OPT` de `rr_compile_shader` (`cmake/Shaders.cmake` escolhe).

**Dependências.** Cada shader depende do próprio arquivo, de todos os `.hlsli` e, desde 2026-11-14, dos `.hlsl` que ele inclui (o `Shaders.cmake` lê as linhas `#include "x.hlsl"`). As três variantes da composição (`composite_play.hlsl`, `composite_side.hlsl`, `composite_side_play.hlsl`) são arquivos de três linhas que incluem `composite.hlsl`. Antes dessa regra elas só eram recompiladas quando um `.hlsli` mudava: de 2026-11-13 até a correção, uma mudança só em `composite.hlsl` chegava apenas a `composite_ps` (o shader do para-brisa com as vistas de depuração), e o jogo era jogado com código mais antigo nas janelas laterais e no para-brisa em modo normal. Para conferir: os quatro `build\<config>\generated\shaders\composite*_ps.h` têm de ter o mesmo horário (o `rr_status.ps1` da skill do projeto mostra e avisa).

- `/WX`: qualquer aviso do `fxc` interrompe o build. `/Ges`: modo estrito. `/Qstrip_debug /Qstrip_priv`: o bytecode sai sem dados de debug.
- O header contém `const BYTE <nome>[]`. O C++ o inclui como `#include "shaders/<nome>.h"` (hoje tudo em `src/graphics/rain_system.cpp`) e cria o shader com `CreateComputeShader(<nome>, sizeof(<nome>), ...)`, `CreateVertexShader` ou `CreatePixelShader`.
- Cada header depende do seu `.hlsl` e de todos os `shaders/**/*.hlsli` (lista montada no configure). Mudar um `.hlsli` recompila todos os shaders.

O `fxc.exe` é procurado em `$env:WindowsSdkVerBinPath\x64` (variável definida pelo `vcvars64.bat`), em `C:\Program Files (x86)\Windows Kits\10\bin\<CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION>\x64`, em `C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64` e no `PATH`. O configure mostra o escolhido na linha `-- fxc: <caminho>`.

### 4.2 Shaders atuais

A primeira linha de cada arquivo é a fonte da verdade; esta tabela reflete o commit `7e7e645`.

| Arquivo | Entradas | Função |
|---|---|---|
| `shaders/sim_spawn.hlsl` | `cs:CSSpawn=sim_spawn` | Coloca gotas novas (impactos calculados na CPU e gotas emitidas pela GPU no quadro anterior) em posições livres do buffer de partículas. |
| `shaders/sim.hlsl` | `cs:CSInit=sim_init`, `cs:CSHashClear=sim_hash_clear`, `cs:CSHashInsert=sim_hash_insert`, `cs:CSMergeFind=sim_merge_find`, `cs:CSMergeApply=sim_merge_apply`, `cs:CSUpdate=sim_update` | Simulação das gotas como partículas, no espaço do vidro em metros, uma thread por gota: hash espacial, coalescência e atualização. |
| `shaders/fields.hlsl` | `cs:CSFieldUpdate=field_update`, `cs:CSFieldClear=field_clear` | Película de água (µm) e densidade de microgotículas: deposição, escoamento, evaporação, limpadores, nucleação. |
| `shaders/splat.hlsl` | `vs:VSTrail=splat_trail_vs`, `ps:PSTrail=splat_trail_ps`, `vs:VSHeight=splat_height_vs`, `ps:PSHeight=splat_height_ps` | Rasteriza as gotas em mapas no espaço do vidro (trilhas e alturas). |
| `shaders/composite.hlsl` | `vs:VSFullscreen=fullscreen_vs`, `ps:PSComposite=composite_ps` | Desenha a água do vidro sobre a imagem do jogo. Também desenha as vistas de debug de `Debug.View`, inclusive a `Contact` (seção 11). |
| `shaders/glass.hlsl` | `ps:PSGlassInfo=glass_info_ps` | Repete as draws de vidro da cabine do próprio jogo no buffer de vidro do plugin (profundidade e cobertura por pixel). |
| `shaders/calib.hlsl` | `cs:CSCalibGrid=calib_grid` | Reduz a profundidade da cena e o buffer de vidro a grades pequenas para a calibração na CPU. |
| `shaders/cover.hlsl` | `cs:CSCoverProbe=cover_probe` | Sonda a profundidade da cena na direção de onde vem a chuva, para saber se ela ainda alcança o vidro (pontes, túneis). |
| `shaders/remap.hlsl` | `cs:CSRemapDrops=remap_drops`, `cs:CSRemapField=remap_field` | Mantém a água no lugar quando a geometria medida do vidro muda (refinamentos da calibração). |
| `shaders/debug.hlsl` | `ps:PSSolid=debug_solid_ps` | Debug: pinta geometria do jogo numa cor sólida, para identificar as draws de vidro. |

`shaders/cover.hlsl` e `shaders/remap.hlsl` estão versionados desde o commit `7e7e645`. O commit `7e7e645` não tem shader do limpador, embora o comentário de `src/simulation/wiper_tracking.h` já cite `shaders/wiper.hlsl`. Esse arquivo faz parte da ligação do rastreamento das palhetas, em andamento (seção 11): na árvore de trabalho ele já existe, fora do controle de versão e sem compilação registrada, e por isso não entra nesta tabela.

### 4.3 Código compartilhado entre CPU e GPU

Os headers `shaders/common/*.hlsli` (`compat.hlsli`, `drop_physics.hlsli`, `random.hlsli`, `sim_shared.hlsli`) são compilados pelo `fxc` e também pelo MSVC. `shaders/common/compat.hlsli` define macros (`RR_FN`, `RR_INOUT`, `RR_NAMESPACE_BEGIN`...) que mudam conforme o compilador, e `src/utils/hlsl_types.h` fornece em C++ o subconjunto de HLSL usado (`float2` a `float4`, `saturate`, `lerp`, `smoothstep`, `frac`...). Consequências:

- `src/simulation/drop_reference.*` roda na CPU a mesma física das gotas (`drop_physics.hlsli`), e os testes unitários a verificam sem GPU;
- o teste `SharedLayouts_MatchHlslPacking` confere que as structs compartilhadas têm o mesmo layout em C++ e em HLSL;
- mudar um `.hlsli` recompila shaders e C++ (`rr_core`, `rr_plugin`, `rr_tests`).

### 4.4 Adicionar um shader

1. Crie `shaders/<arquivo>.hlsl` com a linha `// entries: ...` na primeira linha. Ele pode incluir `common/<arquivo>.hlsli`, porque `shaders/` está no include path do `fxc`.
2. Em `src/graphics/rain_system.cpp`, inclua `"shaders/<nome>.h"` e crie o shader com `<nome>` e `sizeof(<nome>)`.
3. Rode `tools\build.ps1`. O configure encontra o arquivo novo (glob com `CONFIGURE_DEPENDS`) e lê as entradas.

Ao vincular recursos numa passada nova, siga o que o código já faz:

- **Render targets**: use `gfx::BindTargets` (`src/graphics/d3d_util.h`), que chama `OMSetRenderTargetsAndUnorderedAccessViews`. O proxy `dxgi.dll` do snowymoon intercepta `OMSetRenderTargets`, e chamadas do plugin a essa função no meio do quadro do jogo deixavam preto o céu da vista principal. Isso foi corrigido no commit `7e7e645` e VALIDADO NO JOGO na sessão 11 (seção 11). Hoje só o painel (ImGui, `src/ui/overlay.cpp`, desenhado no `Present`) e o redimensionamento (`Plugin::OnBeforeResize`) chamam `OMSetRenderTargets` diretamente.
- **Estado do jogo**: envolva a passada num `gfx::StateBackup`. Ele guarda e restaura os constant buffers com o intervalo vinculado (`gfx::CbRange`, por `*GetConstantBuffers1` e `*SetConstantBuffers1`), porque o jogo vincula intervalos de um buffer em anel. Medido nas sessões 10 e 11: PS CB0 com 16 constantes a partir da constante 4368. Restaurar só o buffer o religaria a partir do início.

### 4.5 Armadilhas

- Só a primeira linha é lida. Um `.hlsl` sem a linha `// entries:` não gera nada, sem erro.
- Só `cs`, `vs` e `ps` são reconhecidos; outro estágio é ignorado sem aviso. O erro só aparece depois, como `C1083` (header não encontrado) no `#include` do C++.
- Mudar a linha `// entries:` de um arquivo existente exige um novo configure. O `build.ps1` sempre configura; quem usa só `cmake --build` precisa rodar `cmake -S ... -B ...` de novo.
- Headers de entradas removidas ou renomeadas continuam em `build\<config>\generated\shaders\` até um `-Clean`. Um `#include` esquecido de uma entrada removida continua compilando contra o header velho. Use `-Clean` depois de remover ou renomear entradas.

## 5. Saídas do build

```text
build\relwithdebinfo\             (build\release\ ou build\debug\, conforme -Config)
  RealisticRainPlugin.dll         o plugin (é o que o install.ps1 copia)
  RealisticRainPlugin.pdb         símbolos (o install.ps1 copia junto)
  RealisticRainPlugin.lib/.exp    gerados pelo linker; não são usados na instalação
  rain_lab.exe, rain_lab.pdb      bancada offline
  rr_tests.exe, rr_tests.pdb      testes unitários
  rr_core.lib, rr_plugin.lib, rr_imgui.lib, rr_minhook.lib
  generated\shaders\<nome>.h      bytecode de cada entrada de shader
  Testing\Temporary\LastTest.log  saída completa do último ctest
```

`build/` está no `.gitignore`, assim como `tools/out/` e `captures/` (saídas regeneráveis de teste e análise). Segundo o próprio `.gitignore`, evidências que devem ser guardadas ficam em `docs/evidence/`.

### 5.1 Build no GitHub e releases (`.github/workflows/release.yml`)

Cada push, em qualquer branch, roda `tools/build.ps1 -Config RelWithDebInfo -Test` num runner `windows-latest` do GitHub Actions (Visual Studio e o `fxc` do Windows SDK do runner). A DLL e o PDB ficam como artefato da execução (`RealisticRainPlugin-<versão>`).

A release é publicada sozinha quando as duas condições abaixo valem no commit enviado:

- a versão de `project(RealisticRain VERSION ...)` em `CMakeLists.txt` ainda não tem release (tag `v<versão>`);
- existe `docs/releases/v<versão>.md`, que vira o texto da release.

A tag é criada no commit enviado, mesmo fora do `main`, e a release leva `RealisticRainPlugin.dll` e `RealisticRainPlugin.pdb`. Para publicar uma versão nova, suba a versão no `CMakeLists.txt`, escreva as notas em `docs/releases/` e faça o push. Uma versão que já tem release nunca é publicada de novo.

## 6. Instalar no jogo

O jogo carrega as DLLs de `<ETS2>\bin\win_x64\plugins` e chama `scs_telemetry_init`. Segundo o comentário em `src/core/plugin_main.cpp`, essa chamada acontece depois que o diálogo de recursos avançados do SDK é confirmado.

### 6.1 `tools/install.ps1`

```powershell
powershell -ExecutionPolicy Bypass -File tools\install.ps1                                    # build\relwithdebinfo, jogo detectado
powershell -ExecutionPolicy Bypass -File tools\install.ps1 -BuildDir build\release
powershell -ExecutionPolicy Bypass -File tools\install.ps1 -GameDir "D:\Jogos\Euro Truck Simulator 2"
powershell -ExecutionPolicy Bypass -File tools\install.ps1 -Game ats                         # American Truck Simulator
```

| Parâmetro | Padrão | Efeito |
|---|---|---|
| `-BuildDir` | `build\relwithdebinfo` (relativo à raiz do repositório) | Pasta que contém `RealisticRainPlugin.dll`. Um caminho relativo passado aqui é resolvido a partir da pasta atual. Para um build Release, passe `build\release` (o `build.ps1 -Install` já passa a pasta certa). |
| `-Game` | `ets2` | `ets2` (Euro Truck Simulator 2, Steam App ID 227300, `eurotrucks2.exe`) ou `ats` (American Truck Simulator, Steam App ID 270880, `amtrucks.exe`). Escolhe o jogo que a detecção procura e o processo que precisa estar fechado. |
| `-GameDir` | detecção automática | Raiz do jogo (a pasta que contém `bin\win_x64\eurotrucks2.exe` ou `amtrucks.exe`). Pula a detecção. |
| `-NoBackup` | desligado | Não guarda cópia das DLLs do RealisticRain que serão substituídas (abaixo). |
| `-Dev` | desligado | Copia também a `RealisticRainDev.dll` (e o `.pdb`): as ferramentas do desenvolvedor, só na máquina dele (a arquitetura 4.7). |

Detecção automática (função `Find-Game`):

1. Lê `SteamPath` em `HKCU:\Software\Valve\Steam`; sem a chave, usa `%ProgramFiles(x86)%\Steam`.
2. Junta essa pasta com todas as entradas `"path"` de `steamapps\libraryfolders.vdf`.
3. Em cada biblioteca, procura `steamapps\appmanifest_<id>.acf` (227300 é o App ID do ETS2 na Steam; 270880, o do ATS), lê o `"installdir"` e aceita `steamapps\common\<installdir>` se ali existir `bin\win_x64\eurotrucks2.exe` (ou `amtrucks.exe`, com `-Game ats`).

Depois, o script:

- para com `<nome do jogo> was not found. Pass -GameDir "<path to <nome do jogo>>".` se não achou o jogo (o nome é `Euro Truck Simulator 2` ou `American Truck Simulator`);
- para com `Build output not found: <caminho>` se a DLL não existe em `-BuildDir`;
- para com `<eurotrucks2.exe ou amtrucks.exe> is running - close the game before installing (the DLL is locked while the game runs).` se o jogo estiver aberto. Ao instalar seus hooks, o plugin fixa a própria DLL na memória (`GET_MODULE_HANDLE_EX_FLAG_PIN`), então o arquivo só é liberado quando o processo do jogo termina;
- cria `bin\win_x64\plugins` se preciso;
- **cópia de segurança** (nova): antes de copiar, cada arquivo do RealisticRain que vai ser substituído (a DLL e o `.pdb` do plugin e, com `-Dev`, os da DLL de dev) e que já está em `plugins\` com SHA256 diferente é copiado para `plugins\RealisticRainBackups\<aaaaMMdd_HHmmss>\`. Arquivo igual não é copiado; `-NoBackup` pula tudo isso. O jogo ignora subpastas de `plugins`. O `install.ps1` anterior não guardava nada;
- copia a DLL e, se existir, o `.pdb` (e a DLL de dev, com `-Dev`) e lista o conteúdo da pasta.

Status do `-Game`, da cópia de segurança e do `-Dev`: IMPLEMENTADO; a sintaxe foi conferida pelo analisador do PowerShell e a busca do jogo foi rodada sozinha (achou os dois jogos), mas o script **não foi executado** com a cópia de segurança nem com `-Game ats`. Nada VALIDADO NO JOGO.

O `install.ps1` nunca cria nem sobrescreve o `RealisticRainPlugin.cfg`. Compilar com o jogo aberto funciona (a saída fica em `build\`); só a cópia exige o jogo fechado.

Sair do jogo leva cerca de 95 s por causa do desligamento do `color_feedback` do ASUS AURA do próprio jogo; isso também acontece sem o plugin (experimento de controle). Espere o processo `eurotrucks2.exe` terminar antes de instalar.

### 6.2 Arquivos que o plugin cria

Ficam na pasta da DLL. Se ela não aceitar escrita (o plugin testa criando um arquivo temporário `RealisticRainPlugin.write_test`), o plugin usa `Euro Truck Simulator 2` dentro da pasta Documentos do usuário.

| Arquivo | Quando |
|---|---|
| `RealisticRainPlugin.cfg` | Criado com os valores padrão e comentários na primeira execução, se não existir. |
| `RealisticRainPlugin.log` | Log do plugin. Mensagens de nível WARN ou acima também vão para o `game.log.txt` do jogo, pelo log do SDK. |
| `RealisticRainPlugin.frames.txt` | Estrutura das passadas de render de alguns quadros. Com `[Debug] FrameDiagnostics=true`, dois quadros, uma vez, depois dos primeiros 600 quadros. Também pelo botão do painel ou pelo comando `capture_frames` do test harness. |
| `RealisticRainPlugin.commands`, `RealisticRainPlugin.status.json`, `RealisticRainCaptures\` | Só com `[Debug] TestHarness=true` (seção 10.1). |

### 6.3 Conferir se o plugin carregou

No `RealisticRainPlugin.log`, procure, nesta ordem:

- `RealisticRain plugin 0.2.1 (built <data> <hora>) starting`;
- `Created default configuration <caminho>` (primeira execução) ou `Loaded configuration <caminho>`;
- `Initialisation complete (menu hotkey <atalho>)`: o atalho do painel vem de `General.MenuHotkey`, padrão `ALT+R`;
- `Game swapchain: ...` e `GPU: ...`, quando o jogo apresenta a primeira imagem;
- com a repetição do vidro do jogo ativa (`Glass.UseGameGlass`), uma vez: `Game glass draws bind pixel constants as a range (<n> constants at <início>): restored with the range`. É informativa; nas sessões 10 e 11 foi `16 constants at 4368` (seção 4.4).

Mensagens que indicam problema:

| Mensagem | Significado |
|---|---|
| `The swapchain is not driven by Direct3D 11 (DX12/Vulkan backend?). The plugin only supports the DX11 renderer.` | O jogo não está no DX11. No `game.log.txt` do jogo, o DX11 aparece como `[gfx] Selected rendering device 'dx11'`. |
| `Telemetry registration failed; plugin disabled` | O registro na telemetria do SDK falhou. |
| `DXGI hooks unavailable: overlay and rain rendering disabled` | Sem hooks de DXGI: nada é desenhado. |
| `Rain renderer initialisation failed; rain disabled (overlay keeps working)` | O renderizador da chuva não inicializou; o painel continua funcionando. |

Com o snowymoon instalado, o log mostra `A dxgi.dll proxy is present in the game folder (snowymoon or similar); hooks target the system DXGI code`. O carregamento no ETS2 1.61.1.9 junto com o proxy `dxgi.dll` do snowymoon e a composição da água antes da HUD estão VALIDADOS NO JOGO. O menu do snowymoon abre com a tecla End; o painel do plugin, com o atalho de `General.MenuHotkey`. Com builds anteriores ao commit `7e7e645`, o céu da vista principal ficava preto atrás do para-brisa sempre que a repetição do vidro rodava junto com o snowymoon; a correção está VALIDADA NO JOGO (sessão 11, seção 11).

### 6.4 Desinstalar (`tools/uninstall.ps1`)

```powershell
powershell -ExecutionPolicy Bypass -File tools\uninstall.ps1               # remove tudo, inclusive o .cfg
powershell -ExecutionPolicy Bypass -File tools\uninstall.ps1 -KeepConfig   # preserva o RealisticRainPlugin.cfg
powershell -ExecutionPolicy Bypass -File tools\uninstall.ps1 -Game ats     # American Truck Simulator
```

| Parâmetro | Padrão | Efeito |
|---|---|---|
| `-Game` | `ets2` | `ets2` ou `ats`, como no `install.ps1`. |
| `-GameDir` | detecção automática | Raiz do jogo. Pula a detecção. |
| `-KeepConfig` | desligado | Preserva o `RealisticRainPlugin.cfg`. |
| `-RemoveBackups` | desligado | Apaga também `plugins\RealisticRainBackups`. |

- Detecção: igual à do `install.ps1` (registro da Steam, `libraryfolders.vdf`, `appmanifest_<id>.acf` do jogo escolhido, `.exe` do jogo em `bin\win_x64`). Diferença: se o `appmanifest` ou a linha `installdir` não existe, usa a pasta usual do jogo (`Euro Truck Simulator 2` ou `American Truck Simulator`) em cada biblioteca. Se o jogo estiver em outra pasta, passe `-GameDir`.
- Para com `Close the game first.` se o jogo (`eurotrucks2` ou `amtrucks`) estiver aberto.
- As cópias de segurança do `install.ps1` (`plugins\RealisticRainBackups`) ficam, a menos que haja `-RemoveBackups`; por isso a pasta `plugins` só some se ficar vazia depois disso.
- Apaga `bin\win_x64\plugins\RealisticRainPlugin*` (DLL, PDB, `.cfg` a menos que haja `-KeepConfig`, log e arquivos de diagnóstico e do test harness) e a pasta `RealisticRainCaptures`. A pasta `plugins` só é removida se ficar vazia, então outros plugins do SDK não são tocados. Os arquivos são apagados direto, sem passar pela Lixeira: copie antes as capturas que quiser guardar.
- Não limpa a pasta de Documentos, caso o plugin tenha precisado dela (seção 6.2).

## 7. Testes unitários (`rr_tests`)

```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Test     # build + ctest (teste "unit_tests")
build\relwithdebinfo\rr_tests.exe                                  # todos os testes, direto
build\relwithdebinfo\rr_tests.exe Calibration_                     # só os testes cujo nome contém o texto
build\relwithdebinfo\rr_tests.exe Wiper_                           # só os testes do rastreamento das palhetas
```

- `rr_tests` linka só `rr_core`: não usa D3D, GPU nem o jogo.
- O argumento opcional filtra por trecho do nome do teste (diferencia maiúsculas de minúsculas).
- A saída mostra `[ RUN  ]`, `[  OK  ]` ou `[ FAIL ]` por teste, cada falha com arquivo e linha, e no fim `<n> tests, <n> checks, <n> failed tests, <n> failed checks`. O código de saída é 0 sem falhas e 1 com alguma falha.
- Pelo `ctest`, a saída completa fica em `build\<config>\Testing\Temporary\LastTest.log`.
- Para criar um teste, escreva em qualquer `tests/*.cpp` um `RR_TEST(Nome) { RR_CHECK(...); }` (há também `RR_CHECK_EQ`, `RR_CHECK_NEAR` e `RR_CHECK_RANGE`). O registro é automático, e o glob do CMake pega arquivos novos.

| Arquivo | O que cobre |
|---|---|
| `tests/test_calibration.cpp` | Calibração do para-brisa (sintética, independente da pose da cabeça, profundidade de cabine comprimida, abertura ausente rejeitada), ajuste do plano a partir do vidro do jogo, outros painéis ignorados, janela lateral espelhada, bordas cortadas pela vista, janela inferior da porta e vidro de teto como painéis próprios (a janela da porta e a inferior são separadas pela altura em relação ao olho, não pelo tamanho na tela) |
| `tests/test_config.cpp` | `.cfg`: exemplo da especificação, ida e volta dos padrões, valores inválidos, limites, chaves desconhecidas, enums sem diferenciar maiúsculas, semente, salvar e carregar |
| `tests/test_drop_physics.cpp` | Física compartilhada da gota e simulação de referência: geometria da calota, retenção (Furmidge), atrito cinético, padrão de estagnação do ar, inércia em curva, frenagem e parada, independência do passo de tempo, histerese de aderência, evaporação, coalescência, constantes do painel lidas como no shader (`ForcesFromConstants`) |
| `tests/test_environment.cpp` | Forças no vidro (parado, rodovia, vento cruzado, inclinação), rajadas, tempos do limpador, gerador de impactos, homografia tela-vidro, projeção, layouts compartilhados CPU/HLSL |
| `tests/test_hotkey.cpp` | Atalhos de teclado (`ALT+R` padrão, exemplos, inválidos, formatação, modificadores exatos) |
| `tests/test_ini.cpp` | Parser INI (seções, comentários, duplicatas, linhas malformadas, BOM e aspas, formatação de números) |
| `tests/test_pattern.cpp` | Busca por assinatura de bytes (curingas, múltiplas ocorrências, endereços relativos a RIP) |
| `tests/test_rain_model.cpp` | Modelo de chuva (intensidade e taxa, velocidade terminal de Gunn-Kinzer, Marshall-Palmer, limiar de splash, fluxo de impactos, turbulência, garoa, volume de água), convenções de Euler do SDK, Poisson |
| `tests/test_wiper_tracking.cpp` | Rastreamento das palhetas do jogo (`src/simulation/wiper_tracking.*`): as duas palhetas achadas num quadro (`FindBladeLines`, RANSAC), pivôs e alcance calibrados ao longo de uma varredura (`WiperCalibrator`), manchas e poucos pontos (suporte de retrovisor, borda de adesivo) que não contam como palheta. Usa pontos sintéticos de um par de palhetas em tandem. |

Resultado registrado em 28/10/2026, no build do commit `7e7e645` (`tools\build.ps1 -Test`): **84 testes, 0 falhas** (TESTADO). Por arquivo: `test_drop_physics` 20, `test_environment` 14, `test_rain_model` 13, `test_calibration` 10, `test_config` 8, `test_ini` 7, `test_hotkey` 6, `test_pattern` 3 e `test_wiper_tracking` 3. O resultado anterior, de 27–28/10/2026, era de 79 testes, 0 falhas, antes de dois testes de calibração (janela inferior da porta e vidro de teto) e dos três de rastreamento das palhetas.

Limite: os testes unitários não executam shaders, hooks nem o renderizador. Da GPU, só a física compartilhada (`drop_physics.hlsli`, compilada também em C++) é verificada aqui; o resto do caminho de GPU é exercitado apenas pelo `rain_lab` e no jogo. O rastreamento das palhetas é testado só com pontos sintéticos e ainda não está ligado à simulação (seção 11).

## 8. Bancada offline (`rain_lab`)

O `rain_lab` roda o mesmo `RainSystem` do plugin num dispositivo D3D11 real, compondo a água sobre uma imagem de fundo, com telemetria sintética e cenários de direção roteirizados. Gera capturas PNG, um CSV de estatísticas, dumps das gotas e tempos de GPU medidos, para inspecionar e ajustar a aparência e a física sem abrir o jogo. O jogo não participa.

**Ajuste da água nova sem compilar** (desde 2026-11-16): a variável de ambiente `RR_FX_TUNE` troca, para o processo, os números das gotas paradas, da junção e do sorteio de tamanhos da água de referência (`rain_system.cpp`, bloco das entradas da água; o log diz `Reference water: bench tuning RR_FX_TUNE=...`). Exemplo: `RR_FX_TUNE="reach=0.7 held=0.1 power=1 scale=1 still=0.01 capfrom=0.9 cap=0.25 hops=0 capjoin=1 land=0.25 run=0.03 floor=0.6 fine=0.7 finesize=0.25"` (esses são os padrões; `floor`, `fine` e `finesize` são o piso de chuva da tempestade e as gotas finas da rodada 8). O cenário `storm_parked_wind` (tempestade parado, 3 min, o vento do cfg) mostra as calmarias e as rajadas da tempestade; a tempestade `extreme` força 1 m/s de frente e não as tem. Só para a bancada: nenhum jogador a define, e o plugin lê a variável uma vez. A cobertura do log (`drops cover ... %`) vem de um texel de 8 bits (passos de 0,4 %): compare a densidade de gotas pelas imagens.

### 8.1 O que é real e o que é sintético

Real: o `RainSystem` inteiro (simulação, campos, splat e composite, com os mesmos shaders), o parser do `.cfg` e a GPU.

Sintético ou ausente:

- **Telemetria**: cabeça em posição fixa, inclinação dada por `--pitch`; velocidade, acelerações, vento, chuva, cobertura e limpadores vêm do roteiro do cenário (overrides).
- **Projeção**: FOV vertical de `--vfov`, near de 0,05 m, reversed-Z com far infinito.
- **Profundidade**: sintética, numa faixa única (sem `--mask`, a cena inteira a `--world-depth`). No jogo (medido), a cabine é desenhada com projeção própria (near de cerca de 0,094 m) na faixa de profundidade de viewport de 0,9 a 1,0, enquanto a câmera principal usa near de 0,2 m e reversed-Z, com o mundo na faixa de 0,01 a 0,9. A profundidade sintética não reproduz essa divisão.
- **Vidro do jogo**: não há draws de vidro para repetir, então o caminho `Glass.UseGameGlass` (o padrão no jogo) não é exercitado. A vista de debug `Contact` depende desse buffer de vidro e, no `rain_lab`, mostra só a cena escurecida.
- **Janelas**: o plugin tem seis vidraças: para-brisa, janelas das portas esquerda e direita, vidro de teto e janelas inferiores das portas esquerda e direita. Toda vidraça além do para-brisa só fica ativa depois de medida no vidro do jogo (ou espelhada da vidraça do lado oposto; o teto não tem par) e com a opção dela ligada: `Glass.SideWindows` para as janelas das portas, `Glass.OtherWindows` para o teto e as janelas inferiores. No `rain_lab`, só o para-brisa é simulado.
- **Memória do jogo**: nunca é varrida; toda leitura do jogo responde "indisponível", como numa versão desconhecida do jogo.
- **Calibração automática**: o `rain_lab` desliga `Glass.AutoCalibrate` antes de aplicar os `--set` (a cabine plana da profundidade sintética seria mal interpretada) e usa o vidro configurado em `[Glass]`. `--set Glass.AutoCalibrate=true` religa.

Resultados do `rain_lab` contam como TESTADO, nunca como VALIDADO NO JOGO.

### 8.2 Opções

```text
rain_lab --bg <imagem> [--out <pasta>] [--mask <png>] [--scenario <nome>|all] [--size WxH] [--quality <nome>]
         [--seed <n>] [--pitch <graus>] [--vfov <graus>] [--fps <Hz>] [--world-depth <m>]
         [--debug-views] [--dump-shots] [--set Seção.Chave=valor]... [--record início,fim,fps]...
rain_lab --list
rain_lab --calib <arquivo>
```

| Opção | Padrão | Efeito |
|---|---|---|
| `--bg <imagem>` | obrigatória, exceto com `--list` ou `--calib` | Fundo, em qualquer formato que o WIC decodifique (PNG, JPEG...). É redimensionado para `--size`. O repositório não traz imagens: use uma captura da vista interna da cabine sem água. |
| `--out <pasta>` | `rain_lab_out`, relativo à pasta atual | Pasta de saída. Prefira `tools\out\...`, que está no `.gitignore`. |
| `--mask <png>` | nenhuma | Branco onde a cena é vista através do para-brisa; preto nas partes da cabine à frente dele (painel, colunas, retrovisores, HUD). Vira uma profundidade reversed-Z sintética: cena a `--world-depth` metros, cabine a 0,6 m. Sem máscara, a profundidade sintética põe a cena inteira a `--world-depth` metros, e o teste de profundidade do composite não recorta nada. Desde a versão 0.1.1, o composite não desenha água sem profundidade. |
| `--world-depth <m>` | `40`, limitado a 1..1000 | Distância da cena vista pelo vidro na profundidade sintética (poucos metros simulam o teto de um túnel ou uma ponte logo à frente). Vale com e sem `--mask`. |
| `--scenario <nome>` | `all` | Cenário a rodar (seção 8.3). O nome diferencia maiúsculas. Um nome inexistente não dá erro: nenhum cenário roda. |
| `--size WxH` | `1920x1080` | Resolução do quadro; `0x0` mantém o tamanho da imagem. |
| `--quality <nome>` | `Ultra` | `Low`, `Medium`, `High`, `Ultra` ou `Experimental` (sem diferenciar maiúsculas). |
| `--seed <n>` | `1337` | Semente fixa (`Debug.FixedSeed=true`, `Debug.DebugSeed=<n>`), para resultados reproduzíveis. |
| `--pitch <graus>` | `-4` | Inclinação da cabeça na telemetria sintética. |
| `--heading <graus>` | `0` | Rumo da cabeça (positivo para a esquerda); `-45` mostra a ponta direita do para-brisa. A imagem de fundo não gira. |
| `--windows` | desligado | Liga as janelas das portas com geometria sintética (os testes 2.7). |
| `--pillar 0\|1` | o padrão do plugin (0) | A água que sai pela lateral do para-brisa: 1, desce pela calha da coluna e só o excedente atravessa para a janela da porta (a arquitetura 26.1); 0, tudo é posto na janela, como até 2026-11-15. Use com `--windows`; o `timeline.csv` traz `edge_drops_*_ml`, `door_from_edge_*_ml` e `pillar_down_*_ml`. |
| `--film-relief x` | o padrão do plugin (0) | A película da chuva desenhada como água (a arquitetura 26.2): 0 não desenha, 1 como construída, até 2. |
| `--film-tune a,b,...` | `1,1,1,1,1,64,1,1,1,1` | Só para testes dessa película, até dez números separados por vírgula (um vazio mantém o valor): inclinação das ondulações, espaçamento das cristas, profundidade das crateras, compressão da vista, espessura tomada, compressão máxima (px), taxa de impactos, ângulo dos trens, comprimento das cristas de través, velocidade dos grupos. |
| `--one-water 0\|1` | o padrão do plugin (0) | A mancha de impacto como água de verdade (a arquitetura 26.3): 1, ela guarda a própria água, junta com as gotas e as que escorrem, e vira gota ao fim; 0, só desenho, como até 2026-11-15. |
| `--look N` | o padrão do plugin (0) | A pintura da água (a arquitetura 26.4): 0 a de até 2026-11-15; 1 a refeita pelo modelo da referência do usuário (o visual de referência), uma superfície e um material para toda a água do vidro; 2 a **água de referência** (a arquitetura 26.6): a simulação e o material do visual de referência refeitos, no lugar da simulação própria de cada vidro. Sem `--look`, vale a chave `[Visual] WaterLook`. |
| `--look-tune a,b,...` | os de fábrica | Só para testes da pintura 1, até vinte e três números separados por vírgula (um vazio ou negativo mantém o de fábrica), nesta ordem: desvio por unidade de normal em chuva fraca (0,25 da imagem) e na mais forte (0,5), ganho da inclinação (2,2), parcela da inclinação que película e rastro mostram (0,04), espelho de uma gota plana em vidro seco (0,2), espelho pela inclinação (0,5), ganho do reflexo (1), transmissão (0,95), onde a nossa linha de contato cai na gota da referência (0,7 do raio do carimbo dela; 1 = no fim do carimbo), ganho do borrão de água grossa (0: o vídeo de referência não tem borrão), largura mínima da suavização da inclinação (1,9 mm), meio passo mínimo da diferença (0,7 mm), ganho do platô do rastro (0,6 por mm de gotícula deixada), ganho do escalar de chuva forte (1,2), chuva 0..1 (a do vidro), a mesma largura em pixels da imagem (2,8) e o mesmo meio passo em pixels (1) (vale o maior, milímetro ou pixel), o que a água fina de uma mancha de impacto guarda da altura da mesa (0,45), quanto aparece a água sem lente própria: gotas menores que a leitura da inclinação, gotículas do rastro e névoa (1; 0 tira), ganho das faíscas de luz na borda das gotas resolvidas (1) e nas gotas pequenas e gotículas (1), inclinação que as ondulações da água grossa dão por unidade de declive (2; 0 tira), largura de luzes que uma gota pequena junta, em alturas da imagem (0,25). |
| `--window-drop m` | desligado | Com `--windows`, baixa o vidro das portas `m` metros. |
| `--window-path de:velocidade:curso,...` | desligado | Com `--windows`, o vidro se move: a partir de `de` segundos, à `velocidade` m/s (positiva baixa), até `curso` m abaixo do topo fechado; cada corrida vai até a próxima começar. O caminho real do plugin (`sim::WindowMotion`, a arquitetura 7.8) segue o vidro e registra cada quadro (`Side window (<painel>) lab frame: ...`). O laboratório não desenha o composite das janelas: nada do visual é testado. Exemplo: `--windows --window-path 10:0.152:0.30,16:-0.154:0`. |
| `--glass-wrap c[,faixa[,degrau,x]]` | desligado | Desenha o para-brisa no buffer de vidro do jogo, como os desenhos de vidro do jogo deixariam (`SimOverrides::testGlass`): o plano, com as pontas curvando para trás em direção ao olho `c` metros nas bordas, numa parábola sobre a `faixa` externa da meia-largura (padrão 0,3 m), e, se dados, um degrau de `degrau` metros para perto do olho a partir de `x` (coordenada do vidro, rumo à ponta mais próxima). O composite roda então o caminho do vidro do jogo (a água no ponto do próprio vidro). `0` = vidro plano no plano. Só o para-brisa (não junto com `--windows`). |
| `--vfov <graus>` | `50` | FOV vertical da projeção sintética. No jogo, o FOV vertical medido da câmera principal foi 59,84 graus nas configurações padrão. |
| `--fps <Hz>` | `60`, limitado a 10..500 | Taxa da simulação (passo de 1/fps). |
| `--debug-views` | desligado | Grava visualizações de debug na última captura de cada cenário. |
| `--dump-shots` | desligado | Grava um CSV com as gotas em cada captura. |
| `--dump-wipe` | desligado | Grava em cada captura o registro da passada do para-brisa: por braço, a última passada (sentido, idade, água na borda da borracha, texels cruzados por gotas) e os defeitos que deixaram risco, mais a carga da onda de proa e a água que a borracha guarda. |
| `--no-streaks` | desligado | As palhetas não deixam riscos (comparação de aparência e de custo). |
| `--set Seção.Chave=valor` | — | Muda qualquer chave do `.cfg` com o mesmo parser do plugin (validação, limites, avisos no stderr). Pode repetir. |
| `--record início,fim,fps` | — | Grava quadros entre `início` e `fim` (segundos) a `fps` quadros por segundo, para o `analyze_rain.py`. Pode repetir. Nas cenas `vis_*`, que já têm uma gravação própria (`rec0_`), a pedida vira `rec1_`; elas sobem a chuva aos poucos (0,57 aos 7 s, 0,87 aos 17 s), então para a chuva forte grave a partir de 11 s. |
| `--list` | — | Lista os cenários (nome, duração, descrição) e sai. Não usa a GPU. |
| `--calib <arquivo>` | — | Recalibra um dump do jogo e sai (seção 8.6). Não usa a GPU. |

A mensagem de uso que o programa imprime não lista `--dump-shots`, `--record`, `--world-depth` nem `--calib`, mas todas são aceitas.

### 8.3 Cenários

O caminhão sintético aponta para o norte. A intensidade de chuva vai de 0 a 1 (escala do `Rain.Intensity`).

| Cenário | Duração | Roteiro | Gravação embutida |
|---|---|---|---|
| `parked` | 60 s | Parado, chuva moderada (0,5), brisa leve contra o para-brisa, limpadores desligados | — |
| `parked_lee` | 40 s | Parado, chuva 0,5, vento de 4 m/s por trás (para-brisa abrigado) | — |
| `drizzle` | 45 s | Garoa (0,12) a 40 km/h | — |
| `city50` | 40 s | 50 km/h, chuva 0,5 | — |
| `road90` | 40 s | 90 km/h, chuva 0,5 | 36 a 38 s, 15 fps |
| `highway120` | 30 s | 120 km/h, chuva forte (0,75) | — |
| `crosswind` | 30 s | 60 km/h, vento de 14 m/s vindo da esquerda (oeste) | — |
| `curve` | 30 s | 60 km/h e, a partir de 15 s, curva à direita (3 m/s² laterais) | — |
| `braking` | 30 s | 80 km/h, frenagem forte (6 m/s²) de 20 s até parar | 19,5 a 24,5 s, 10 fps |
| `accel` | 40 s | Parado por 20 s, depois aceleração forte (2 m/s²) até 90 km/h | — |
| `wipers` | 36 s | 60 km/h, chuva 0,7: limpadores desligados, lentos a partir de 12 s, rápidos a partir de 26 s | 12 a 16 s e 30 a 33 s, 20 fps |
| `tunnel` | 50 s | 70 km/h, chuva 0,6; túnel (cobertura total) de 15 a 35 s | — |
| `bridge` | 25 s | 50 km/h, chuva 0,6; 2 s sob uma ponte a partir de 15 s | — |
| `rainstop` | 240 s | Parado: a chuva (0,6) para em 20 s e o vidro seca | — |
| `storm` | 30 s | Tempestade (1,0) a 80 km/h, limpadores rápidos | 26 a 28 s, 20 fps |
| `extreme` | 40 s | Chuva extrema (1,0), parado, limpadores desligados (pior caso de quantidade de gotas) | — |
| `storm_parked_int` | 600 s | Parado na tempestade (1,0), limpadores intermitentes a partir de 5 s; o vento vem do `.cfg`. O tempo de GPU a cada 0,1 s fica no `timeline.csv` | — |

A lista completa, com os cenários de riscos das palhetas e de névoa, sai em `rain_lab --list`.

Os tempos de GPU do `rain_lab` contam também o tempo em que a GPU atende outros programas. Em 2026-11-04, três rodadas iguais do `storm_parked_int` em `Ultra` (mesma semente) tiveram um degrau de 0,29 para cerca de 4,2 ms na simulação, cada uma num momento diferente (475–590 s, 38–60 s, 497–549 s), sem mudar o número de gotas nem a composição. Repita uma medição antes de tirar conclusões dela.

Em `tunnel` e `bridge`, a cobertura é imposta por override; esses cenários mostram a reação da água à cobertura, não a detecção de cobertura pela profundidade.

### 8.4 Saídas

| Arquivo | Conteúdo |
|---|---|
| `<out>\summary.md` | Acrescentado a cada execução (não é sobrescrito): um cabeçalho com imagem, resolução, qualidade, semente, taxa de simulação, nome da GPU (e `depth mask` quando há `--mask`), e uma linha por cenário com gotas no fim e no pico, GPU sim / composite / total em ms (média / máximo) e CPU em ms por quadro. A mesma linha sai no console. |
| `<out>\rain_lab.log` | Log do `RainSystem`, com o mesmo logger do plugin. |
| `<out>\<cenário>\timeline.csv` | `time_s,active_drops,water_ml,impacts_per_s,rain_intensity,cover,gpu_sim_ms,gpu_composite_ms,wiper`, uma linha a cada `fps/10` quadros, arredondado para baixo (10 por segundo simulado com o padrão de 60 Hz). |
| `<out>\<cenário>\tNNN.N.png` | Capturas nos instantes fixos do cenário (por exemplo `t003.0.png`). Sempre geradas. |
| `<out>\<cenário>\tNNN.N_drops.csv` | Gotas em cada captura; só com `--dump-shots`. |
| `<out>\<cenário>\tNNN.N_wipe.txt` | Registro da passada em cada captura; só com `--dump-wipe`. |
| `<out>\<cenário>\tNNN.N_<vista>.png` | Vistas `height`, `film`, `micro`, `mask` e `glassuv`; só com `--debug-views`, na última captura do cenário (o mesmo estado recomposto sem avançar a simulação). |
| `<out>\<cenário>\drops_end.csv` | Gotas no fim do cenário. Sempre gerado. |
| `<out>\<cenário>\rec<r>_<NNNN>.png` | Quadros das gravações: primeiro as embutidas no cenário, depois as de `--record`, numeradas a partir de 0 nessa ordem. |

Nos tempos: as médias de GPU ignoram os 2 primeiros segundos de cada cenário; a coluna de CPU é o tempo de `RainSystem::OnPresent` dividido pelo número total de quadros.

Códigos de saída: 0 em sucesso; 1 sem dispositivo D3D11 de hardware (`No D3D11 hardware device`), com imagem ilegível ou falha ao criar texturas ou o `RainSystem`; 2 com argumentos inválidos (o programa mostra o uso) ou `--set` malformado.

### 8.5 Exemplos

```powershell
$lab = "build\relwithdebinfo\rain_lab.exe"
& $lab --list
& $lab --bg C:\caminho\cabine.png --mask C:\caminho\mascara.png --out tools\out\lab --scenario parked
& $lab --bg C:\caminho\cabine.png --mask C:\caminho\mascara.png --out tools\out\lab --quality High --debug-views --dump-shots
& $lab --bg C:\caminho\cabine.png --out tools\out\lab --scenario city50 --set Rain.DropSize=1.5 --record 10,20,10
```

Resultado de referência (TESTADO, jogo fechado, registrado em 27–28/10/2026, antes do commit `7e7e645`): cenário `parked`, 1920x1080, qualidade Ultra, só o para-brisa: GPU com simulação de 0,176 ms (média), composite de 0,110 ms e total de 0,286 ms (média); CPU de 0,030 ms por quadro. Esses números não valem para o jogo; os medidos no jogo estão na seção 11. A medição não foi repetida depois das mudanças de `7e7e645` (física da palheta em `shaders/sim.hlsl`, seis vidraças); novas medições do `rain_lab`, inclusive em 1440p e 4K, estão pendentes.

### 8.6 Recalibrar um dump do jogo (`--calib`)

```powershell
build\relwithdebinfo\rain_lab.exe --calib C:\caminho\RealisticRainCaptures\<nome>.txt
```

- **Entrada**: o arquivo que o comando `dump_calib <nome>` do test harness grava no jogo em `RealisticRainCaptures\<nome>.txt` (seção 10.1). Se ainda não houver leitura da GPU, o log do plugin registra `FAILED (no read-back yet)`. O arquivo tem linhas de comentário com `#`, uma linha com a câmera (olho, eixos, tangentes do FOV, olho padrão, profundidade da cabine), o tamanho da grade, a grade de profundidades lineares em metros e, nos dumps mais novos, uma seção `glass` com profundidade, cobertura e coordenadas NDC do vidro do jogo por célula.
- **Processamento**: usa as funções de `src/simulation/glass_calibration.cpp`. Sempre roda `CalibrateWindshield` (calibração só pela profundidade). Com a seção `glass`, separa os painéis de vidro (`FindGlassPanes`, RANSAC, até seis painéis) e ajusta o para-brisa (`FitWindshield`), as mesmas duas funções que o plugin usa no jogo para o para-brisa. No commit `7e7e645`, mede também as janelas das portas esquerda e direita (`MeasureSidePane`), mas não o teto nem as janelas inferiores.
- **Saída** (commit `7e7e645`): o resultado de `CalibrateWindshield` (`valid`, motivo, `distance`, `rake`, `width`, `height`, `bottom`, `centre`, `spread`, células, bordas vistas) e um mapa ASCII da grade (`.` além da profundidade da cabine, `#` cabine). Com a seção `glass`, vêm também uma linha por painel encontrado (tipo, células, normal, offset e dispersão), o ajuste do para-brisa (linha `windshield:`), as janelas das portas (`left window:` e `right window:`, com distância lateral ao olho padrão, extensão em u e v, células e bordas cortadas pela vista) e um mapa com o índice do painel de cada célula. Uma janela sem resultado válido e sem células não é listada.
- **Código de saída**: 0 se alguma calibração for válida, 3 se nenhuma for, 1 se o arquivo não for um dump de calibração.

Defeito conhecido no commit `7e7e645`: o nome do tipo de cada painel vem de `kinds[]` em `tools/rain_lab/main.cpp`, que tem 4 nomes, mas `GlassPane::Kind` tem 5 valores (`Windshield`, `LeftWindow`, `RightWindow`, `Roof`, `Other`). Um vidro de teto sai rotulado como `other`, e um painel do tipo `Other` lê fora do array. É comportamento indefinido: o rótulo pode sair com lixo ou o `rain_lab` pode cair.

Correção em andamento: na árvore de trabalho, `tools/rain_lab/main.cpp` já tem uma alteração ainda não commitada (IMPLEMENTADO; nenhuma compilação registrada). Ela acrescenta `roof` a `kinds[]` e lista as seis vidraças: a linha `windshield:` do ajuste do para-brisa e uma linha por vidraça medida por `MeasurePane` (`left window`, `right window`, `roof window`, `lower left window` e `lower right window`), cada uma com a distância ao olho padrão, a extensão em u e v, as células e as bordas cortadas. A mesma alteração, ainda em andamento, acrescenta uma opção para a medição das palhetas (`--wiper-samples`), que este documento só vai descrever depois do commit.

Serve para iterar em `src/simulation/glass_calibration.cpp` contra entradas reais, sem abrir o jogo.

Referência VALIDADA NO JOGO (DAF XF Euro 6): para-brisa a 1,01 m do olho, inclinação de 12,2 a 12,6 graus, largura de pelo menos 2,25 m. Nas sessões 10 e 11 (28/10/2026), a linha de vidro do `status.json` registrou `d=1.01`, `rake=11.1` e `w` de 2,26 a 2,35 m; a diferença de inclinação em relação à referência não foi investigada. No `--calib`, `distance` é medida à frente do olho padrão, na altura dos olhos (definição em `src/simulation/glass_calibration.h`). Para as janelas laterais, as medidas de referência são distâncias ao centro da cabine (plano esquerdo a 1,222 m, direito a 1,224 m; janela da porta direita com 1,14 × 0,77 m quando inteira na vista), a mesma grandeza que o plugin registra no log ao calibrar uma janela (`... m from the cabin's centre`). Na sessão 10 (28/10/2026), o log registrou 1,226 m para o plano esquerdo e 1,224 m para o direito; só a primeira calibração da janela esquerda, com três bordas cortadas pela vista, deu 1,298 m. O `--calib` imprime a distância ao olho padrão, então esses valores não são diretamente comparáveis.

## 9. Análise de gravações (`tools/analyze_rain.py`)

Mede a água no vidro quadro a quadro, a partir de uma sequência de PNGs ou de um vídeo, e resume cobertura, gotas, movimento, persistência, secagem e cintilação. O script está versionado desde o commit `7e7e645`. Status: IMPLEMENTADO; este documento não registra resultado de nenhuma execução dele.

```powershell
python -m pip install numpy opencv-python-headless
python tools\analyze_rain.py <pasta de PNGs | vídeo> [--fps 10] [--mask mascara.png] [--out pasta]
```

Entrada:

- **Pasta**: o script lê **todos** os `.png` da pasta, em ordem alfabética, e atribui a cada um o tempo `índice / --fps`. Por isso, coloque numa pasta própria os quadros de **uma** gravação e passe em `--fps` a taxa com que ela foi gravada.
- **Vídeo**: qualquer arquivo que o OpenCV abra; o tempo vem do FPS do vídeo (ou de `--fps`, se o arquivo não informar).
- **De onde vêm os quadros**:
  - `rain_lab --record início,fim,fps`, ou as gravações embutidas nos cenários: `<out>\<cenário>\rec<r>_<NNNN>.png`;
  - no jogo, o comando `record <nome> <segundos> <fps>` do test harness: `RealisticRainCaptures\<nome>_<NNNN>.png` (seção 10.1). As capturas do harness são feitas depois da UI, então um painel aberto aparece nos quadros;
  - as capturas `tNNN.N.png` do `rain_lab` são instantes fixos e irregulares e não servem como sequência. O texto de ajuda do script as atribui ao `--dump-shots`, mas elas são geradas sempre; `--dump-shots` só acrescenta os CSVs de gotas.
- **Visualização**: a análise supõe que pixel claro é água. Grave com uma visualização de debug só de água: `Debug.View=Height` para as gotas ou `Debug.View=Film` para trilhas e película. A visualização só vale com `Debug.Enabled=true`. Quadros normais servem apenas para a métrica `flicker`. A vista `Contact` não serve para esta análise: ela mostra superfícies fora do vidro (palhetas, braços, moldura), não água.

| Opção | Padrão | Efeito |
|---|---|---|
| `source` | obrigatório | Pasta de PNGs ou arquivo de vídeo. |
| `--fps` | `10` | Taxa de uma sequência de PNGs. |
| `--mask` | quadro inteiro | PNG; branco é a área analisada. |
| `--threshold` | `0.08` | Nível de cinza (0 a 1) acima do qual o pixel conta como molhado. |
| `--min-area` | `3` | Menor mancha contada como gota, em pixels da escala de análise. |
| `--move` | `0.5` | Fluxo (pixels por quadro, na escala de análise) acima do qual a água conta como em movimento. |
| `--lag` | `1` | Defasagem da correlação de persistência, em segundos. |
| `--dry-start` | — | Instante (s) em que a chuva parou; ativa a medida do tempo de secagem. |
| `--scale` | `0.5` | Escala da análise (`0.5` = metade da resolução). |
| `--out` | `<pasta de entrada>\analysis` | Pasta de `metrics.csv` e `summary.json`; para vídeo, `analysis` ao lado do arquivo. |

Colunas de `metrics.csv` (uma linha por quadro):

| Coluna | Significado |
|---|---|
| `time_s` | Tempo do quadro. |
| `coverage` | Fração da área analisada que está molhada. |
| `drops`, `mean_drop_px` | Manchas molhadas conectadas (vizinhança 8) com área de pelo menos `--min-area`, e o diâmetro equivalente médio delas, em pixels da escala de análise. |
| `moving_share` | Fração da água em movimento (fluxo óptico denso de Farnebäck entre quadros). |
| `direction_deg` | Direção média do movimento na tela: 0 = direita, 90 = para cima. |
| `speed_px_s` | Velocidade média da água em movimento, em pixels por segundo da resolução original (o script divide pela escala). |
| `persistence` | Correlação do mapa molhado com o de `--lag` segundos antes (trilhas que ficam: perto de 1). |
| `flicker` | Variação absoluta média dos pixels que não se movem (estabilidade temporal; ruído aparece aqui). |

O `summary.json` traz `frames`, `duration_s`, `coverage_mean`, `coverage_end`, `drops_mean`, `mean_drop_px`, `moving_share_mean`, `direction_deg_mean` (média vetorial ponderada pela velocidade), `speed_px_s_mean`, `persistence_mean`, `flicker_mean` e, com `--dry-start`, `drying_time_s` (tempo até a cobertura cair a 1/e do valor no início da secagem) e `drying_note`. O mesmo resumo é impresso no console.

Exemplo com o `rain_lab` (o cenário `road90` já grava de 36 a 38 s a 15 fps):

```powershell
$lab = "build\relwithdebinfo\rain_lab.exe"
& $lab --bg C:\caminho\cabine.png --out tools\out\lab --scenario road90 --set Debug.Enabled=true --set Debug.View=Height
New-Item -ItemType Directory -Force tools\out\lab\road90\rec0 | Out-Null
Move-Item tools\out\lab\road90\rec0_*.png tools\out\lab\road90\rec0\
python tools\analyze_rain.py tools\out\lab\road90\rec0 --fps 15
```

## 10. Automação no jogo

### 10.1 Test harness (`src/debug/test_harness.*`)

Interface por arquivos para scripts de teste, ligada com `[Debug] TestHarness=true` no `RealisticRainPlugin.cfg` (padrão `false`). Com ela ligada, o plugin:

- lê `RealisticRainPlugin.commands` a cada 0,25 s, executa cada linha (`#` inicia comentário) e apaga o arquivo;
- reescreve `RealisticRainPlugin.status.json` duas vezes por segundo (quadros, FPS, tempos de CPU e GPU, tempo da varredura de projeção em `projectionScanMs`, gotas, chuva, cobertura, limpador e modo do limpador do jogo, câmera, estado do vidro e da injeção, telemetria da cabeça);
- grava as capturas em `RealisticRainCaptures\`.

Todos esses arquivos ficam na pasta da DLL (ou na pasta de Documentos, seção 6.2).

| Comando | Efeito |
|---|---|
| `panel open` / `panel close` | Abre ou fecha o painel. |
| `screenshot <nome>` | Salva `<nome>.png` com a imagem apresentada (com overlays). |
| `record <nome> <segundos> <fps>` | Grava `<nome>_<NNNN>.png` durante `<segundos>` a `<fps>` (padrões: 5 s e 10 fps). |
| `dump <nome>` | Salva as gotas em `<nome>.csv`. |
| `dump_calib <nome>` | Salva a entrada da calibração em `<nome>.txt`, para o `rain_lab --calib`. |
| `capture_frames <n>` | Grava a estrutura de render dos próximos `n` quadros (padrão 2) em `RealisticRainPlugin.frames.txt`. |
| `enable_cheat` | Registra o comando de console `cheat` do jogo (`cheat load_truck <sii> -k`, `cheat export_truck`), que o ETS2 1.61.1.9 traz sem registro ("unknown command"). Ele é procurado pelo nome e pela rotina de registro, e chamado no fim de um quadro do jogo. Usado pelo `tools/truck_matrix`. Desde 2026-11-04, VALIDADO NO JOGO (RainTest, troca para o Renault Magnum em 0,8 s e volta ao DAF). Só com a `RealisticRainDev.dll` na pasta de plugins (ferramentas do desenvolvedor, a arquitetura seção 4.7); sem ela, o harness registra `unknown command`. |
| `probe_depth <x> <y> ...` | Lê de volta, nos pixels dados do back buffer, a profundidade da cena copiada pelo plugin (valor cru e metros), o buffer de vidro do jogo e a profundidade do próprio jogo no primeiro draw do passe transparente e no evento de depth pronto; tudo no log (`Depth probe ...`). Diagnóstico: cópias inteiras e um `Map` que espera a GPU. Desde 2026-11-04. |
| `probe_depth_dump <nome> <draw> ...` | Grava a profundidade do jogo crua (`<nome>_p<passe>_d<draw>.bin`: largura, altura em uint32 e um float por texel) depois desses draws do passe transparente e no depth pronto (`<nome>_ready.bin`), na pasta de capturas. Foi assim que se achou o descarte do depth (2026-11-04). |
| `look <dx> <dy>` | Movimento do mouse em contagens do DirectInput, entregue ao jogo nas próximas leituras do mouse (no máximo 40 por leitura e por eixo): a câmera interna gira como com o mouse de verdade. `dy` negativo olha para cima. Medido em 2026-11-04 (s75, DAF XF): 0,078 a 0,099° por contagem; o jogo limita a cabeça a cerca de 43° para cima. Ignorado com o painel aberto. Só com a `RealisticRainDev.dll` na pasta de plugins (ferramentas do desenvolvedor, a arquitetura seção 4.7); sem ela, o harness registra `unknown command`. |
| `mouse_wheel <contagens>`, `mouse_button <0\|1\|2> <ms>` | Rodinha (120 por passo) e botão do mouse segurado por `ms`, entregues ao jogo pelo DirectInput como o `look`. O zoom da câmera interna é o botão do meio (`mouse_button 2 1500`); a rodinha não muda o zoom na câmera interna (sessão s76). Só com a `RealisticRainDev.dll` na pasta de plugins (ferramentas do desenvolvedor, a arquitetura seção 4.7); sem ela, o harness registra `unknown command`. |
| `trace_fov <quadros>` | Registra no log, quadro a quadro, o FOV com que a água é desenhada, o estado da varredura e as contagens da leitura a cada quadro (a arquitetura, seção 12). |
| `highlight <passada> <primeira draw> <quantidade>` / `highlight off` | Repinta draws de uma passada em cores sólidas, para identificar geometria. |
| `set Seção.Chave=valor` | Muda uma chave do `.cfg` com o parser normal e aplica na hora (por exemplo `set Debug.View=Contact`, usado na sessão 11). |
| `save` | Grava o `.cfg`. |
| `console <linha>` | Enfileira um comando para o console do jogo. |
| `override speed\|lateral\|longitudinal\|wind\|rain\|cover\|wipers\|interior <valores>` / `override clear` | Força valores da simulação: velocidade em km/h, acelerações em m/s², vento em m/s mais a direção de origem em graus, chuva e cobertura de 0 a 1, modo do limpador de 0 a 4, câmera interna 0 ou 1. |
| `reset` | Reinicia a simulação. |

Status: IMPLEMENTADO e COMPILADO; este documento não registra a validação no jogo de cada comando. O comentário de `src/debug/test_harness.h` cita um script `tools/ingame_tests.ps1`, que não está no repositório. Os scripts das sessões no jogo (inclusive as sessões 9, 10 e 11 de 28/10/2026) também não estão no repositório.

### 10.2 `tools/game_input.ps1`

Funções para scripts de teste no jogo; carregue com `. .\tools\game_input.ps1`. O ETS2 lê teclado e mouse por DirectInput 8, que só enxerga eventos do `SendInput` com scan codes de hardware. Por isso as funções de teclado (`Send-Key`, `Send-Chord`, `Send-Text`) mandam scan codes, e as de mouse no jogo (`Send-MouseMove`, `Move-GameCursor`, `Click-GameCursor`) mandam movimento relativo. Há duas exceções: `Send-Click` posiciona o cursor do Windows em coordenadas absolutas da área de trabalho, que não chegam ao cursor do jogo; e `Focus-Game` toca ALT com `keybd_event` (virtual-key) para poder trazer a janela à frente. A janela do jogo precisa estar em primeiro plano. O script envia entrada real ao jogo e não faz parte do build.

| Função | Efeito |
|---|---|
| `Focus-Game` | Traz a janela do `eurotrucks2.exe` para o primeiro plano. |
| `Send-Key -Scan <código> [-HoldMs <ms>]` | Pressiona uma tecla (códigos DIK na tabela `$RRScan`). |
| `Send-Chord`, `Send-Text` | Combinação de teclas; texto ASCII restrito a caracteres que ficam na mesma tecla nos layouts US e ABNT2. |
| `Send-MouseMove` | Movimento relativo do mouse. Medido: não gira a câmera interna; para olhar para os lados, use as teclas abaixo. |
| `Move-GameCursor`, `Click-GameCursor` | Movem e clicam o cursor do jogo nos menus, por movimento relativo (o cursor é levado ao canto superior esquerdo e depois até o alvo). |
| `Send-Click` | Clique com posição absoluta da área de trabalho; não move o cursor do jogo. |
| `Save-Screen <arquivo>` | Captura a tela principal em PNG (funciona com tela cheia sem borda / flip model; no jogo, prefira o `screenshot` do harness). |

Teclas usadas nos testes, medidas no perfil de teste RainTest (são atribuições desse perfil, não padrões do jogo):

- olhar para a esquerda e para a direita: Numpad / e Numpad \*. Elas não estão na tabela `$RRScan`; o script da sessão 11 chama `[RRInput]::Tap` com o scan code `0x35` estendido (Numpad /) e `0x37` (Numpad \*). Num7 não é tecla de olhar: ela fecha a janela esquerda;
- motor: E. Os limpadores do jogo só se movem com o motor ligado;
- modo do limpador: I sobe e K desce. O plugin lê o modo do limpador do jogo na memória do jogo (`gameWiperMode` no `status.json`).

Sair do jogo leva cerca de 95 s (seção 6.1); reiniciar o jogo e fazer um teste curto leva cerca de 6 minutos.

## 11. O que cada etapa comprova

| Etapa | Nível | Resultado registrado |
|---|---|---|
| `rr_tests`, build do commit `7e7e645` (28/10/2026) | TESTADO | 84 testes, 0 falhas. |
| `rain_lab`, cenário `parked`, 1920x1080, Ultra, só para-brisa, jogo fechado (27–28/10/2026, antes de `7e7e645`) | TESTADO | GPU: simulação 0,176 ms (média), composite 0,110 ms, total 0,286 ms (média); CPU 0,030 ms por quadro. |
| Jogo com para-brisa e as duas janelas laterais (3 painéis), 6 capturas olhando à frente, à esquerda e à direita (27–28/10/2026) | VALIDADO NO JOGO | GPU total de 0,52 a 0,59 ms (simulação 0,37 a 0,40 ms, composite 0,13 a 0,20 ms); CPU do plugin de 0,17 a 0,20 ms por quadro; jogo entre 107 e 160 FPS, conforme a vista. |
| Jogo, sessão 9 (28/10/2026, antes de `7e7e645`): 3 painéis, olhando à frente, 19 cenários com chuva imposta por `override` (parado, 20 a 130 km/h, frenagem, aceleração, curva, vento cruzado, túnel, fim da chuva, limpadores, chuva extrema, noite, câmera externa) | VALIDADO NO JOGO | Só o custo: GPU total de 0,396 a 0,750 ms; CPU do plugin de 0,107 a 0,667 ms por quadro; jogo entre 162 e 199 FPS; até 83.719 gotas ativas. Uma leitura do `status.json` por cenário (valores suavizados). A aparência da água nesses cenários não é avaliada nesta tabela. |
| Jogo, sessão 11 (28/10/2026, pouco antes do commit `7e7e645`, já com a correção do céu), DAF XF com snowymoon | VALIDADO NO JOGO | Céu: o pixel (1000, 250) da vista principal passou de (0, 0, 0) para (210, 233, 253). GPU total de 0,424 ms parado com chuva (202 FPS) e 0,460 ms com os limpadores do jogo no modo 2 (191 FPS). Na vista `Contact`, com o motor ligado, as duas palhetas do jogo aparecem como faixas radiais. |

VALIDADO NO JOGO (ETS2 1.61.1.9, DX11):

- O plugin carrega junto com o proxy `dxgi.dll` do snowymoon, e a água é composta antes da HUD.
- A água é desenhada só no vidro real do caminhão: as draws de vidro do próprio jogo (duas passadas, multiplicativa e aditiva) são repetidas num buffer de vidro que guarda 1/clip-w (profundidade de visão métrica). Validado no DAF XF Euro 6.
- A geometria do vidro é medida desse buffer (painéis por RANSAC). No DAF XF: para-brisa a 1,01 m do olho, inclinação de 12,2 a 12,6 graus, largura de pelo menos 2,25 m (nas sessões 10 e 11, o `status.json` registrou `rake=11.1`; seção 8.6); plano da janela esquerda a 1,222 m e da direita a 1,224 m do centro da cabine (cabine simétrica; 1,226 m e 1,224 m na sessão 10); janela da porta direita com 1,14 × 0,77 m quando inteira na vista.
- Céu da vista principal com a repetição do vidro ligada e o snowymoon instalado (sessão 11): os binds de render target do plugin passam por `gfx::BindTargets`, fora da vista do proxy, e os constant buffers do jogo são restaurados com o intervalo (seção 4.4).
- Vista de debug `Contact` (`Debug.View=Contact`, valor 9): mostra o que está de 0 a 12 cm além do vidro, ao longo do raio de visão (vermelho a amarelo). Com o motor ligado, as duas palhetas do jogo aparecem como faixas radiais (gravação da sessão 11).

TESTADO (testes unitários), ainda **não** validado no jogo:

- Medição das seis vidraças: o vidro de teto e as janelas inferiores das portas são achados como painéis próprios, e a janela da porta e a inferior são separadas pela altura em relação ao olho. A simulação dessas vidraças (cada uma no próprio plano, ligada por `Glass.OtherWindows`) é IMPLEMENTADA e COMPILADA, sem teste unitário próprio. O DAF XF dos testes não tem vidro de teto nem janelas inferiores; no jogo, o log da sessão 10 só mostra os recursos dessas vidraças criados (Ultra: 16.384 gotas cada).
- Rastreamento das palhetas do jogo (`src/simulation/wiper_tracking.*`, 3 testes com pontos sintéticos). Ainda **não** está ligado à simulação: a ligação está em andamento.

IMPLEMENTADO e COMPILADO, ainda **não** validado no jogo:

- Rastreamento do vidro das janelas laterais quando a janela é abaixada (a água acompanha o vidro e a borracha da porta a remove). O log da sessão 10 registra `Side window (left window): glass lowered (0.34 m down)`; não há registro de que o comportamento da água tenha sido conferido.
- Detecção de cobertura pela profundidade da cena (pontes, túneis, marquises); com o clima do próprio jogo, também usa o valor de memória "rain at vehicle". Na sessão 9, o `status.json` marcou `depth: covered` (cobertura 1,00, 0 impactos/s) em dois cenários sem cobertura imposta (`t09_crosswind` e `t14_wipers_fast`), enquanto os outros marcaram `open sky`; a causa não foi investigada.
- Física da palheta: toda gota varrida é carregada (flag `kDropCarried`), então nenhuma gota passa pela palheta. A gota carregada recolhe a película à frente da palheta (onda de proa) e não se divide nem solta gotículas até ser liberada no fim do curso.
- Transferência simplificada da água do para-brisa para as janelas das portas: as gotas que saem por uma borda lateral do para-brisa (contadas em `shaders/sim.hlsl`) reaparecem na borda dianteira da janela da porta daquele lado, já escorrendo para trás a 0,5 m/s, até 64 por quadro e por lado, com o volume médio ±30 %. Ela não modela o escoamento em volta da coluna A. Não existia na versão medida de 3 painéis (27–28/10/2026), em que as janelas recebiam água só de impactos diretos e da turbulência.
- Qualidade dinâmica (`Visual.DynamicQuality` / `Visual.GpuBudgetMs`).
- Sobreposição de vetores de debug (`Debug.ShowVectors`).
- Varredura da projeção a cada 4 quadros.

Pendente:

- Ligar o rastreamento das palhetas à simulação (em andamento). Até lá, a palheta simulada usa o layout típico (`DefaultTandemLayout`) e a cinemática própria de `src/simulation/wiper_model.*`, sem acompanhar a palheta do jogo. Do jogo vem o modo do limpador, não a posição da palheta.
- Escoamento da água em volta da coluna A: existe só a transferência simplificada descrita acima.
- `--calib` com `kinds[]` corrigido e as seis vidraças: só na árvore de trabalho, sem commit (seção 8.6).
- Medições novas do `rain_lab` depois de `7e7e645`.

## 12. Problemas comuns

| Sintoma | Causa provável | O que fazer |
|---|---|---|
| `vswhere.exe not found - install Visual Studio Build Tools with the C++ workload.` | Visual Studio Installer ausente | Instale o Build Tools com a carga de trabalho C++. |
| `No Visual Studio installation with the x64 C++ toolset was found.` | Falta o componente `Microsoft.VisualStudio.Component.VC.Tools.x86.x64` | Adicione a carga de trabalho C++ pelo Visual Studio Installer. |
| Erro de comando não reconhecido para `cmake`, ou `CMake configure failed` logo no início | CMake ou Ninja ausentes | Instale o componente C++ CMake tools for Windows ou coloque `cmake` e `ninja` no `PATH`. |
| Configure falha em `RR_FXC` | `fxc.exe` não encontrado | Instale o Windows SDK ou passe `-DRR_FXC=<caminho>` num configure manual. |
| `fxc` falha por causa de um aviso | `/WX` transforma aviso em erro | Corrija o aviso no `.hlsl`. |
| `C1083` ao incluir `shaders/<nome>.h` | Entrada ausente, fora da primeira linha ou com estágio diferente de `cs`, `vs` e `ps` | Corrija a linha `// entries:` e compile pelo `build.ps1`, que reconfigura. |
| `Euro Truck Simulator 2 was not found. ...` | Jogo fora das bibliotecas Steam detectáveis | Use `-GameDir`. |
| `eurotrucks2.exe is running - close the game ...` | Jogo aberto ou ainda fechando | Espere o processo terminar (a saída leva cerca de 95 s, com ou sem o plugin). |
| `Build output not found: ...` | `-BuildDir` diferente da configuração compilada | Passe `-BuildDir build\release` ou `build\debug`, conforme o build. |
| Nenhum `RealisticRainPlugin.log` na pasta `plugins` | Pasta sem permissão de escrita, ou o plugin não carregou | Procure em `Documentos\Euro Truck Simulator 2`; confirme a DLL em `bin\win_x64\plugins`. |
| `No D3D11 hardware device` | Sem dispositivo D3D11 de hardware no adaptador padrão | Rode o `rain_lab` numa máquina com GPU D3D11. |
| `rain_lab` sai com código 2 e mostra o uso | Opção desconhecida, `--bg` ausente ou `--set` malformado | Revise os argumentos (seção 8.2). |
| `rain_lab` termina sem rodar nenhum cenário | Nome de cenário inexistente (diferencia maiúsculas) | Confira com `--list`. |
| `analyze_rain.py needs numpy and OpenCV ...` | Dependências Python ausentes | `python -m pip install numpy opencv-python-headless` |
| `rain_lab --calib` rotula um vidro de teto como `other`, imprime um rótulo com lixo ou cai | `kinds[]` com 4 nomes para os 5 valores de `GlassPane::Kind` no commit `7e7e645` | Ignore o rótulo do painel ou use a correção em andamento de `tools/rain_lab/main.cpp` (seção 8.6). |
| Céu preto atrás do para-brisa no jogo, com o snowymoon | DLL anterior ao commit `7e7e645` | Compile e instale a partir de `7e7e645` (seções 4.4 e 11). |
