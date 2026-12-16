<p align="center"><img src="assets/banner.svg" alt="TaskbarClear" width="100%"></p>

<p align="center">
  <b>A barra de tarefas do Windows 11 fica totalmente transparente quando nada está maximizado, e volta ao normal quando algo está.</b><br>
  Por monitor · texto legível em qualquer papel de parede · menos de 1 MB de RAM · C puro, licença MIT
</p>

<p align="center">
  <a href="https://github.com/Thiscesarr/TaskbarClear/releases/latest"><b>⬇ Baixar o TaskbarClearSetup.exe</b></a>
  &nbsp;·&nbsp; <a href="README.md">Read in English</a>
</p>

<p align="center"><img src="assets/how-it-looks.svg" alt="Transparente sem janela maximizada, normal com uma" width="100%"></p>

## Recursos

- **Transparência inteligente, por monitor.** Cada barra fica transparente quando nenhuma janela
  do monitor dela está maximizada ou em tela cheia, e volta ao visual normal do Windows quando há uma.
- **Texto legível.** Com a barra transparente, o relógio, a bandeja e os ícones ficam brancos ou
  escuros conforme o brilho do papel de parede atrás deles (também refaz a medição em papéis de
  parede animados).
- **Ícone na bandeja** para pausar, ligar/desligar *Iniciar com o Windows* ou sair.
- **Inicia com o Windows**, instala só para o usuário (sem administrador) e tem desinstalador de
  verdade em *Configurações → Aplicativos*.
- **Minúsculo.** O processo em segundo plano usa cerca de **84 KB** de memória, e o hook dentro do
  Explorer é uma DLL pequena. Ele reage a eventos de janela e nunca fica verificando nada repetidamente.

## Memória

<p align="center"><img src="assets/memory.svg" alt="84 KB de working set privado, 188 KB de working set, 600 KB de commit" width="100%"></p>

Você pode conferir no seu próprio PC a qualquer momento:

```powershell
powershell -ExecutionPolicy Bypass -File tools\measure.ps1
```

**Por que é tão pequeno:**

- O `TaskbarClear.exe` só usa a `kernel32` e não tem runtime C. Ele dorme esperando o processo do
  Explorer, em modo de eficiência e com prioridade de memória muito baixa.
- O ícone da bandeja e o acompanhamento das janelas ficam dentro do Explorer, onde `user32`,
  `shell32` e o XAML já estão carregados de qualquer forma, então quase não somam nada.

## Instalação

1. Baixe o **`TaskbarClearSetup.exe`** na [última release](https://github.com/Thiscesarr/TaskbarClear/releases/latest).
2. Execute e clique em **Instalar**. Não precisa de administrador.

Ele instala em `%LOCALAPPDATA%\Programs\TaskbarClear`, inicia com o Windows e aparece em
*Configurações → Aplicativos → Aplicativos instalados*. Para atualizar, rode um setup mais novo por cima.

> Os binários ainda não são assinados digitalmente, então o SmartScreen pode mostrar *"O Windows protegeu o computador"*:
> clique em **Mais informações → Executar assim mesmo**. Todo o código está aqui para ler, ou você pode compilar por conta própria.

Cada release também traz um zip com os arquivos soltos e scripts de instalação em PowerShell.
O setup também tem um modo silencioso: `TaskbarClearSetup.exe --silent`.

## Uso

Clique (ou clique com o botão direito) no ícone do **TaskbarClear** na bandeja. No Windows 11,
ícones novos começam escondidos no `^`; você pode arrastá-lo para a barra.

| Item do menu | O que faz |
|---|---|
| Pausar (barra normal) | Mostra a barra normal até você despausar |
| Iniciar com o Windows | Liga ou desliga a inicialização automática |
| Sair | Fecha o TaskbarClear e restaura a barra |

Também dá para usar a linha de comando:

| Comando | O que faz |
|---|---|
| `TaskbarClear.exe` | Inicia em segundo plano |
| `TaskbarClear.exe --stop` | Para e restaura a barra normal |
| `TaskbarClear.exe --install` / `--uninstall` | Liga / desliga a inicialização automática (e inicia / para) |

**Desinstalar:** vá em *Configurações → Aplicativos → Aplicativos instalados → TaskbarClear → Desinstalar*.
O Explorer mantém a DLL carregada até reiniciar, então algum arquivo que sobrar é apagado no
próximo login.

## Requisitos

- Windows 11 22H2 ou mais novo (a barra XAML), x64. Testado no Windows 11 build 26300.
- Não suportados: Windows 10 e a barra clássica ou do ExplorerPatcher.

## Como funciona

- **O hook.** A `TaskbarClearHook.dll` é carregada no `explorer.exe` pela
  [API de diagnóstico XAML](https://learn.microsoft.com/windows/win32/api/xamlom/nf-xamlom-initializexamldiagnosticsex)
  documentada (`InitializeXamlDiagnosticsEx`), o mesmo mecanismo do Live Visual Tree do Visual Studio.
  - Ela encontra os retângulos `BackgroundFill` e `BackgroundStroke` de cada
    `Taskbar.TaskbarBackground` e deixa a opacidade deles em 0 enquanto a barra deve ficar transparente.
  - Ela define o `RequestedTheme` de `Taskbar.TaskbarFrame` como escuro ou claro, conforme o brilho
    medido logo atrás da barra.
  - As mudanças de janela chegam por hooks de WinEvent fora de contexto: maximizar, restaurar,
    minimizar, mostrar/ocultar, troca de área de trabalho virtual e tela cheia.
  - Tudo é restaurado quando ela para.
- **O vigia.** O `TaskbarClear.exe` injeta o hook através de um processo filho de vida curta e
  injeta de novo se o Explorer reiniciar.
  - Ele desiste depois de 3 quedas seguidas do Explorer, para nunca causar um ciclo de falhas.
  - As sessões do hook são serializadas com um mutex nomeado, então uma atualização nunca deixa
    duas cópias do hook ativas ao mesmo tempo.
- **O que conta como cobrir a tela.** Uma janela cobre quando está maximizada ou ocupa o monitor
  inteiro. Janelas de ferramenta, overlays que deixam o clique passar, janelas ocultas e janelas
  do shell são ignoradas.

## Compilando

A única ferramenta necessária é o [Zig](https://ziglang.org/download/) (usado como compilador C). Não precisa de Visual Studio.

```powershell
.\build.ps1 -Zig C:\caminho\zig.exe -Out .\dist -Version 1.0.0   # TaskbarClear.exe, a DLL e o TaskbarClearSetup.exe
.\package.ps1 -Version 1.0.0 -Zig C:\caminho\zig.exe             # arquivos da release em .\out
```

O `build.ps1` também aceita estas opções:

- `-Log 1` grava um log de depuração ao lado da DLL; `-Log 2` também registra a árvore XAML inteira.
- `-Extra '-DTBC_TEST'` gera uma versão de teste que só reage a uma janela com o título `TBC-TEST`.

Ao enviar uma tag `v*`, o GitHub Actions compila e publica a release.

| Caminho | Função |
|---|---|
| `src/hook.c` | DLL do lado do Explorer: diagnóstico XAML, opacidade/tema, acompanhamento das janelas, ícone da bandeja |
| `src/main.c` | Vigia / injetor / linha de comando |
| `src/setup.c` | Instalador e desinstalador autocontidos |
| `src/common.h` | Constantes compartilhadas e as poucas funções de runtime C que o compilador precisa |
| `assets/` | Logo, ícone e artes · `tools/make-icon.ps1` gera o `.ico` de novo |

## Limitações conhecidas

- **Atualizações do Windows.** Uma atualização que renomeie os elementos XAML da barra pode fazer
  o app parar de funcionar até o TaskbarClear ser atualizado. Nesse caso ele não causa nenhum
  problema: a barra apenas fica normal.
- **Outras ferramentas de barra.** Não use junto com o TranslucentTB, o taskbar styler do Windhawk
  ou outras ferramentas que mudam o fundo da barra.

## Créditos e licença

O TaskbarClear é um projeto independente inspirado no [TranslucentTB](https://github.com/TranslucentTB/TranslucentTB).
Não tem ligação com o TranslucentTB nem com a Microsoft.

Licença [MIT](LICENSE).
