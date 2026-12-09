# Plano do Compositor Wayland (Estilo macOS)

## Objetivo
Construir um compositor Wayland leve, estável e autoral em C/C++20 usando wlroots, focado em desktop diário no CachyOS (AMD Radeon RX 6600, jogos via Steam/Proton e XWayland) com comportamento integrado estilo macOS.

## Contexto da Dock / Shell (Processo Separado)
- O shell visual (dock, barra superior e futura área de trabalho) já existe em um repositório separado (AgildoDockCpp_Wayland), feito em C++ e Qt6/QML.
- Arquitetura de 2 processos (estilo macOS WindowServer + Dock): o compositor cuida da GPU, entrada, cena (wlr_scene), janelas e física; o shell Qt6/QML cuida da interface.
- A dock usa wlr-layer-shell para posicionamento/reserva de tela e futuramente usará um protocolo privado (agildo-shell-v1.xml) para integração total estilo macOS (colisão física de janelas com a dock, sincronização da barra superior com o app em foco e minimizar direto para o ícone).

## Regras Técnicas
- Ambiente: CachyOS (Arch Linux), GPU AMD Radeon RX 6600, teclado layout "br" (ABNT2).
- Isolar headers da wlroots em wrappers/pontes em C (.c/.h) para evitar conflitos com palavras reservadas do C++20.
- Usar wlr_scene (scene graph) e garantir gerenciamento limpo de wl_listener (sem segfault ao fechar janelas).
- Suportar execução nested (em janela dentro do Hyprland/Plasma) para testes rápidos.

## Roadmap
- Fase 1 (Base Nested): Compositor compila com CMake/Ninja, abre em janela dentro da sessão atual, gerencia teclado ABNT2 + mouse, abre/move/redimensiona/foca/fecha janelas xdg-shell (ex: terminal) e encerra com segurança via atalho Alt+Shift+Q.
- Fase 2 (Compatibilidade com a Dock): Adicionar wlr-layer-shell-v1, wlr-foreign-toplevel-management e wlr-output-management para rodar a AgildoDock atual dentro do compositor, reservar área de tela e listar/focar/minimizar janelas.
- Fase 3 (Integração Nativa macOS): Criar protocolo privado agildo-shell-v1.xml compartilhado entre o compositor e a AgildoDock (colisão física com a dock, barra superior sincronizada com app em foco, minimizar suave e auto-hide inteligente).
- Fase 4 (Desktop e Polimento): Papel de parede/ícones no shell QML, atalhos globais, áreas de trabalho virtuais e animações suaves.
- Fase 5 (XWayland e Jogos — Concluída): Integrar `wlr_xwayland`, `direct scanout` (`fullscreen_tree`) + tearing control, `relative pointer` / `pointer constraints`, `idle inhibit`, `keyboard shortcuts inhibit`, e suporte a captura de tela/portais (`screencopy`, `export-dmabuf`, `ext-image-copy-capture`, `xdg-desktop-portal-wlr`) para Steam/Proton, apps X11 e gravação de tela.
- Fase 6 (Sessão Real e Pacote): Arquivo .desktop para o SDDM, serviço systemd --user para auto-reiniciar o shell e PKGBUILD para CachyOS/Arch.
