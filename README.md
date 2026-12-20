<p align="center">
  <img src="images/cover.png" alt="RoboCop: Rogue City - Traversal Stutter Fix" width="100%">
</p>

<h1 align="center">RoboCop: Rogue City - Traversal Stutter Fix</h1>

<p align="center">
  <a href="https://github.com/Vevo999/RoboCop-Rogue-City-Traversal-Stutter-Fix/raw/main/download/RoboCop-Rogue-City-Traversal-Stutter-Fix-2.1-Windows.zip"><b>⬇ Download Windows</b></a> ·
  <a href="https://github.com/Vevo999/RoboCop-Rogue-City-Traversal-Stutter-Fix/raw/main/download/RoboCop-Rogue-City-Traversal-Stutter-Fix-2.1-Linux.zip"><b>⬇ Download Linux / Steam Deck</b></a> ·
  <a href="#english">English</a> ·
  <a href="#português-brasil">Português (Brasil)</a>
</p>

---

## English

### What it is

A small DLL (`dsound.dll`) for **RoboCop: Rogue City** (Steam, Unreal Engine 5.2) that reduces the hitches you get when walking through the game's invisible loading walls (traversal stutter), reduces pop-in and keeps frame times steady. No UE4SS or any other program needed.

**Measured on the test PC (RTX 5090, 240 Hz, DLSS):** 1% low from **61 ms to about 8.7 ms**, 7.3 ms average, p99 8.3 ms, no hitches during gameplay.

### ⭐ Recommended: use it together with SCSKiller

> [!IMPORTANT]
> For the best result, install **[SCSKiller (Shader Compilation Stutter Killer)](https://github.com/BlueHeisenberg/SCSKiller)** too.
>
> SCSKiller is a free, open-source Windows app that precompiles the shaders (PSOs) of DirectX 11/12 games, so you no longer get the *shader compilation* stutter. This fix handles the other half: the engine (area loading, streaming, memory, threads, VRR).
>
> They are made to work together. The DLL detects SCSKiller by itself and switches its shader mode (with SCSKiller, objects show at once with less pop-in). In the SCSKiller app, on the RoboCop: Rogue City page, keep **"Record while I play" ON**. Do not edit `scskiller.cfg` by hand: SCSKiller signs it.

### Install (Windows)

1. Download **[RoboCop-Rogue-City-Traversal-Stutter-Fix-2.1-Windows.zip](https://github.com/Vevo999/RoboCop-Rogue-City-Traversal-Stutter-Fix/raw/main/download/RoboCop-Rogue-City-Traversal-Stutter-Fix-2.1-Windows.zip)** and extract it.
2. Close the game.
3. Open the game folder: Steam > right-click the game > **Manage > Browse local files**
   (usually `...\steamapps\common\Robocop Rogue City`).
4. Copy the **`Game`** folder from the zip into the game folder and choose **merge / replace**.
   The files end up in `Game\Binaries\Win64\` (next to `RoboCop-Win64-Shipping.exe`):
   - `dsound.dll`
   - `RoboCopStutterFix.ini`
5. Start the game. In the game menu keep **NVIDIA Reflex** on (the DLL sets it to On + Boost).
6. To check: `RoboCopStutterFix.log` appears in `Game\Binaries\Win64` with the lines
   `init: engine tick hooked` and `engine: 47 of 47 settings applied` (`34 of 34` with Ultra+).

> If you already have another mod named `dsound.dll` in that folder, back it up first: it will be replaced. ReShade (`dxgi.dll`), UE4SS (`dwmapi.dll`), SCSKiller (`d3d12.dll`) and `.pak` mods keep working.

### Install (Linux / Steam Deck)

1. Download **[RoboCop-Rogue-City-Traversal-Stutter-Fix-2.1-Linux.zip](https://github.com/Vevo999/RoboCop-Rogue-City-Traversal-Stutter-Fix/raw/main/download/RoboCop-Rogue-City-Traversal-Stutter-Fix-2.1-Linux.zip)**, extract it and copy the `Game` folder into the game folder, the same as on Windows.
2. In Steam > right-click the game > **Properties > Launch Options**, put:
   ```
   WINEDLLOVERRIDES="dsound=n,b" %command%
   ```
   If you already use other overrides, join them: `WINEDLLOVERRIDES="dxgi,dsound=n,b" %command%`

### Uninstall

1. Delete `dsound.dll`, `RoboCopStutterFix.ini`, `RoboCopStutterFix.log` and `RoboCopStutterFix.prev.log` from `Game\Binaries\Win64`.
2. Open `%LOCALAPPDATA%\RoboCop\Saved\Config\Windows\Engine.ini` and delete the lines the DLL added under `[SystemSettings]` (the same as the `[StartupCVars]` section of the ini). A copy of your original file is kept as `Engine.ini.rcfix.bak` in the same folder.

### What it does

- Engine settings applied straight into the running game: areas load in small pieces, no forced garbage collection after each area, object destruction on several threads.
- Adaptive streaming: area loading uses about 45% of the real frame time and backs off for 1 second right after a hitch.
- Direct3D 12 memory: turns on the render target / UAV pool the game ships disabled and enlarges the texture pools.
- Texture pool sized from your VRAM (half of it, 3 to 16 GB), uploads spread across frames.
- Less pop-in: objects and foliage switch LOD farther away.
- 6 decompression threads (the game ships with 4): new areas arrive faster.
- Low latency: NVIDIA Reflex On + Boost, game/render threads above normal priority, 0.5 ms Windows timer.
- VRR for any monitor (G-Sync, FreeSync, HDMI VRR): caps FPS just below the refresh rate of the monitor the game is on (240 Hz = 224, 144 Hz = 138...).
- Guard: every ~2 seconds it puts back any setting the game changes (menus, cutscenes, loading a save).
- Image: no film grain, no motion blur, no chromatic aberration, no depth of field, 16x anisotropic filtering, screen space reflections, light sharpening (0.5).
- Log with average ms, 1% low, p99 and every hitch (`RoboCopStutterFix.log`).

### Compatibility

- **SCSKiller**: recommended (see above).
- **Ultra+**: compatible since 2.1. The fix detects Ultra+ by itself and leaves image and lighting to it. For the same clean look set in `UltraPlusConfig.ini`: `ChromaticAberration=off`, `FilmGrain=off`, `MotionBlur=0`, `DepthOfField=off`, `Sharpness=0.5`. To force this fix to apply everything anyway: `[Compat] UltraPlus=0`.
- **ReShade**: works fine together.

### Settings (optional)

Open `RoboCopStutterFix.ini` with the game closed. Each section has `Enable=1/0`. To turn off a single setting, put `;` at the start of its line. Full tutorials: [Windows](docs/TUTORIAL-Windows-EN.txt) · [Linux](docs/TUTORIAL-Linux-EN.txt).

---

## Português (Brasil)

### O que é

Uma DLL (`dsound.dll`) para **RoboCop: Rogue City** (Steam, Unreal Engine 5.2) que reduz as travadinhas ao passar pelas paredes invisíveis de carregamento do mapa (traversal stutter), diminui o pop-in e deixa o tempo de quadro estável. Não precisa de UE4SS nem de outro programa.

**Medido no PC de teste (RTX 5090, 240 Hz, DLSS):** 1% low de **61 ms para cerca de 8,7 ms**, média de 7,3 ms, p99 de 8,3 ms, nenhuma travada durante o jogo.

### ⭐ Recomendado: use junto com o SCSKiller

> [!IMPORTANT]
> Para o melhor resultado, instale também o **[SCSKiller (Shader Compilation Stutter Killer)](https://github.com/BlueHeisenberg/SCSKiller)**.
>
> O SCSKiller é um app gratuito e de código aberto para Windows que pré-compila as shaders (PSOs) dos jogos DirectX 11/12, acabando com a travada de *compilação de shaders*. Este fix cuida da outra metade: o motor (carregamento de áreas, streaming, memória, threads, VRR).
>
> Os dois foram feitos para trabalhar juntos. A DLL detecta o SCSKiller sozinha e troca o modo das shaders (com o SCSKiller os objetos aparecem na hora, com menos pop-in). No app do SCSKiller, na página do RoboCop: Rogue City, deixe **"Record while I play" ligado**. Não edite o `scskiller.cfg` na mão: o SCSKiller assina esse arquivo.

### Instalar (Windows)

1. Baixe **[RoboCop-Rogue-City-Traversal-Stutter-Fix-2.1-Windows.zip](https://github.com/Vevo999/RoboCop-Rogue-City-Traversal-Stutter-Fix/raw/main/download/RoboCop-Rogue-City-Traversal-Stutter-Fix-2.1-Windows.zip)** e extraia.
2. Feche o jogo.
3. Abra a pasta do jogo: Steam > botão direito no jogo > **Gerenciar > Ver arquivos locais**
   (normalmente `...\steamapps\common\Robocop Rogue City`).
4. Copie a pasta **`Game`** do zip para dentro da pasta do jogo e escolha **mesclar / substituir**.
   Os arquivos ficam em `Game\Binaries\Win64\` (ao lado do `RoboCop-Win64-Shipping.exe`):
   - `dsound.dll`
   - `RoboCopStutterFix.ini`
5. Abra o jogo. No menu do jogo deixe o **NVIDIA Reflex** ligado (a DLL coloca em On + Boost).
6. Para conferir: aparece `RoboCopStutterFix.log` em `Game\Binaries\Win64` com as linhas
   `init: engine tick hooked` e `engine: 47 of 47 settings applied` (`34 of 34` com o Ultra+).

> Se você já tem outro mod chamado `dsound.dll` nessa pasta, faça uma cópia antes: ele será substituído. ReShade (`dxgi.dll`), UE4SS (`dwmapi.dll`), SCSKiller (`d3d12.dll`) e mods `.pak` continuam funcionando.

### Instalar (Linux / Steam Deck)

1. Baixe **[RoboCop-Rogue-City-Traversal-Stutter-Fix-2.1-Linux.zip](https://github.com/Vevo999/RoboCop-Rogue-City-Traversal-Stutter-Fix/raw/main/download/RoboCop-Rogue-City-Traversal-Stutter-Fix-2.1-Linux.zip)**, extraia e copie a pasta `Game` para a pasta do jogo, igual no Windows.
2. Na Steam > botão direito no jogo > **Propriedades > Opções de inicialização**, coloque:
   ```
   WINEDLLOVERRIDES="dsound=n,b" %command%
   ```
   Se já usa outros overrides, junte: `WINEDLLOVERRIDES="dxgi,dsound=n,b" %command%`

### Desinstalar

1. Apague `dsound.dll`, `RoboCopStutterFix.ini`, `RoboCopStutterFix.log` e `RoboCopStutterFix.prev.log` de `Game\Binaries\Win64`.
2. Abra `%LOCALAPPDATA%\RoboCop\Saved\Config\Windows\Engine.ini` e apague as linhas que a DLL colocou em `[SystemSettings]` (as mesmas da seção `[StartupCVars]` do ini). Uma cópia do arquivo original fica em `Engine.ini.rcfix.bak`, na mesma pasta.

### O que faz

- Ajustes do motor aplicados direto no jogo: áreas carregadas em pedaços pequenos, sem coleta de lixo forçada a cada área, destruição de objetos em várias threads.
- Streaming adaptativo: o carregamento usa cerca de 45% do tempo real do quadro e recua por 1 segundo logo depois de uma travada.
- Memória do Direct3D 12: liga o pool de render targets/UAV que o jogo traz desligado e aumenta os pools de textura.
- Pool de texturas pela VRAM da placa (metade, de 3 a 16 GB), envio à placa espalhado entre quadros.
- Menos pop-in: objetos e vegetação trocam de LOD mais longe.
- 6 threads de descompactação (o jogo vem com 4).
- Baixa latência: NVIDIA Reflex On + Boost, threads do jogo com prioridade acima do normal, timer de 0,5 ms.
- VRR para qualquer monitor: limita o FPS logo abaixo da taxa do monitor do jogo (240 Hz = 224, 144 Hz = 138...).
- Guard: a cada ~2 segundos devolve qualquer ajuste que o jogo mude.
- Imagem: sem granulação, sem motion blur, sem aberração cromática, sem profundidade de campo, filtro anisotrópico 16x, reflexos em tela (SSR), nitidez leve (0,5).
- Log com média de ms, 1% low, p99 e cada travada (`RoboCopStutterFix.log`).

### Compatibilidade

- **SCSKiller**: recomendado (veja acima).
- **Ultra+**: compatível desde a 2.1. O fix detecta o Ultra+ sozinho e deixa imagem e iluminação com ele. Para o mesmo visual limpo, ajuste no `UltraPlusConfig.ini`: `ChromaticAberration=off`, `FilmGrain=off`, `MotionBlur=0`, `DepthOfField=off`, `Sharpness=0.5`. Para o fix aplicar tudo mesmo assim: `[Compat] UltraPlus=0`.
- **ReShade**: funciona junto normalmente.

### Configurações (opcional)

Abra o `RoboCopStutterFix.ini` com o jogo fechado. Cada seção tem `Enable=1/0`. Para desligar um ajuste só, coloque `;` no começo da linha. Tutoriais completos: [Windows](docs/TUTORIAL-Windows-PT-BR.txt) · [Linux](docs/TUTORIAL-Linux-PT-BR.txt).

---

## Source / Código-fonte

The DLL source is in [`src/`](src) (C++, Win64, uses [MinHook](https://github.com/TsudaKageyu/minhook)). `dsound.def` forwards the real DirectSound exports.

O código-fonte da DLL está em [`src/`](src) (C++, Win64, usa [MinHook](https://github.com/TsudaKageyu/minhook)).

## Credits / Créditos

Uses MinHook (BSD 2-clause, see [LICENSE-MinHook.txt](LICENSE-MinHook.txt)). Cover made with official RoboCop: Rogue City screenshots and logo from the game's Steam page. This mod is not made or endorsed by Nacon or Teyon.

Usa MinHook (BSD 2 cláusulas). Capa feita com imagens e logo oficiais do RoboCop: Rogue City da página do jogo na Steam. Este mod não é feito nem endossado pela Nacon ou pela Teyon.
