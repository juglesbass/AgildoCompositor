#!/usr/bin/env bash
set -euo pipefail

MODE="headless"
STEP_DELAY="0"
if [[ "${1:-}" == "--nested" ]]; then
    MODE="nested"
    STEP_DELAY="0.5"
elif [[ -n "${1:-}" ]]; then
    echo "Uso: $0 [--nested]" >&2
    exit 1
fi

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd -- "${SCRIPT_DIR}/.." && pwd)"
BIN="${ROOT_DIR}/build/agildo-compositor"
FOREIGN_TEST="${ROOT_DIR}/build/agildo-foreign-test"
POPUP_TEST="${ROOT_DIR}/build/agildo-popup-test"
BLUR_TOPBAR_TEST="${ROOT_DIR}/build/agildo-blur-topbar-test"
XWAYLAND_STEAM_TEST="${ROOT_DIR}/build/agildo-xwayland-steam-test"
XWAYLAND_SCALE_TEST="${ROOT_DIR}/build/agildo-xwayland-scale-test"
SETTINGS_TEST="${ROOT_DIR}/build/agildo-settings-protocol-test"

if [[ ! -x "$BIN" ]] || [[ ! -x "$FOREIGN_TEST" ]] || [[ ! -x "$POPUP_TEST" ]] || [[ ! -x "$BLUR_TOPBAR_TEST" ]] || [[ ! -x "$XWAYLAND_STEAM_TEST" ]] || [[ ! -x "$XWAYLAND_SCALE_TEST" ]] || [[ ! -x "$SETTINGS_TEST" ]]; then
    echo "ERRO: Binario de teste nao encontrado em ${ROOT_DIR}/build" >&2
    exit 1
fi

TMP_DIR="$(mktemp -d /tmp/agildo-smoke.XXXXXX)"
FIFO="${TMP_DIR}/control.fifo"
LOG="${TMP_DIR}/compositor.log"
mkfifo "$FIFO"

COMP_PID=""
CLIENT1_PID=""
CLIENT2_PID=""
CLIENT3_PID=""

cleanup() {
    set +e
    for p in "$CLIENT1_PID" "$CLIENT2_PID" "$CLIENT3_PID" "$COMP_PID"; do
        if [[ -n "$p" ]] && kill -0 "$p" 2>/dev/null; then
            kill -TERM "$p" 2>/dev/null || true
            wait "$p" 2>/dev/null || true
        fi
    done
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT

wait_for_log() {
    local pattern="$1"
    local tries="${2:-60}"
    local i=0
    while (( i < tries )); do
        if grep -Eq "$pattern" "$LOG" 2>/dev/null; then
            return 0
        fi
        sleep 0.1
        i=$((i + 1))
    done
    echo "ERRO: Timeout aguardando padrao no log: $pattern" >&2
    cat "$LOG" >&2 || true
    return 1
}

step_pause() {
    if [[ "$STEP_DELAY" != "0" ]]; then
        sleep "$STEP_DELAY"
    fi
}

WALLPAPER_ARG="/usr/share/wallpapers/cachyos-wallpapers/Abstract.png"
if [[ ! -f "$WALLPAPER_ARG" ]]; then
    WALLPAPER_ARG="${TMP_DIR}/wall.ppm"
    python3 -c '
with open("'"$WALLPAPER_ARG"'", "wb") as f:
    f.write(b"P6\n16 16\n255\n" + b"\x20\x40\x80" * (16 * 16))
'
fi

echo "[smoke] Iniciando compositor em modo ${MODE}..."
if [[ "$MODE" == "headless" ]]; then
    AGILDO_ALLOW_SETTINGS_TEST=1 AGILDO_ALLOW_SHELL_TEST=1 AGILDO_SCALE=1.0 XDG_CONFIG_HOME="${TMP_DIR}/config" XDG_STATE_HOME="${TMP_DIR}/state" WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 \
        timeout -k 2 35s "$BIN" -d --wallpaper "$WALLPAPER_ARG" --control-fifo "$FIFO" -s "true" >"$LOG" 2>&1 &
    COMP_PID=$!
else
    AGILDO_ALLOW_SETTINGS_TEST=1 AGILDO_ALLOW_SHELL_TEST=1 AGILDO_SCALE=1.0 XDG_CONFIG_HOME="${TMP_DIR}/config" XDG_STATE_HOME="${TMP_DIR}/state" \
        timeout -k 2 35s "$BIN" -d --wallpaper "$WALLPAPER_ARG" --control-fifo "$FIFO" -s "true" >"$LOG" 2>&1 &
    COMP_PID=$!
fi

wait_for_log 'WAYLAND_DISPLAY=wayland-' 50
wait_for_log '\[agildo:wallpaper\] loaded ' 20
wait_for_log '\[agildo:wallpaper\] output=' 20
wait_for_log '\[agildo:blur\] (shaders Dual-Kawase GLES2 inicializados|renderer nao e GLES2; blur desativado)' 20
echo "[smoke] PASS: Wallpaper nativo carregado e blur inicializado"
SOCKET_NAME="$(sed -n 's/.*WAYLAND_DISPLAY=\([^[:space:]]*\).*/\1/p' "$LOG" | head -n1)"
if [[ -z "$SOCKET_NAME" ]]; then
    echo "ERRO: Nao foi possivel extrair WAYLAND_DISPLAY do log." >&2
    exit 1
fi
echo "[smoke] Compositor ativo em WAYLAND_DISPLAY=${SOCKET_NAME}"

# Fase 2: valida exposicao dos globais necessarios para a AgildoDock / Qt6
if ! command -v wayland-info >/dev/null 2>&1; then
    echo "ERRO: wayland-info nao encontrado para validar globais Wayland." >&2
    exit 1
fi

WINFO="$(WAYLAND_DISPLAY="$SOCKET_NAME" timeout 3 wayland-info)"
for iface in \
    zwlr_layer_shell_v1 \
    zwlr_foreign_toplevel_manager_v1 \
    zwlr_output_manager_v1 \
    zxdg_output_manager_v1 \
    wp_viewporter \
    wp_fractional_scale_manager_v1 \
    wp_single_pixel_buffer_manager_v1 \
    xdg_activation_v1 \
    zxdg_decoration_manager_v1 \
    wp_cursor_shape_manager_v1 \
    zwp_relative_pointer_manager_v1 \
    zwp_pointer_constraints_v1 \
    zwp_idle_inhibit_manager_v1 \
    zwp_keyboard_shortcuts_inhibit_manager_v1 \
    wp_tearing_control_manager_v1 \
    zwlr_screencopy_manager_v1 \
    zwlr_export_dmabuf_manager_v1 \
    ext_image_copy_capture_manager_v1 \
    ext_output_image_capture_source_manager_v1; do
    if ! printf '%s\n' "$WINFO" | grep -q "interface: '${iface}'"; then
        echo "ERRO: Global Wayland ausente: ${iface}" >&2
        printf '%s\n' "$WINFO" >&2
        exit 1
    fi
done
if printf '%s\n' "$WINFO" | grep -q "interface: 'agildo_settings_v1'"; then
    echo "ERRO: Global restrito agildo_settings_v1 vazou para wayland-info!" >&2
    exit 1
fi
if printf '%s\n' "$WINFO" | grep -q "interface: 'agildo_shell_v1'"; then
    echo "ERRO: Global restrito agildo_shell_v1 vazou para wayland-info!" >&2
    exit 1
fi
echo "[smoke] PASS: Globais Fase 2 expostos (layer_shell, foreign_toplevel, output_manager, xdg_output) + ACL ocultou agildo_settings_v1 e agildo_shell_v1"

# Fase 5B: valida inicializacao do XWayland e ativacao sob demanda com xdpyinfo
wait_for_log '\[agildo:xwayland\] initialized DISPLAY=:' 30
X_DISPLAY="$(sed -n 's/.*\[agildo:xwayland\] initialized DISPLAY=\([^[:space:]]*\).*/\1/p' "$LOG" | head -n1)"
if [[ -z "$X_DISPLAY" ]]; then
    echo "ERRO: Nao foi possivel extrair DISPLAY do XWayland." >&2
    exit 1
fi
if command -v xdpyinfo >/dev/null 2>&1; then
    if ! DISPLAY="$X_DISPLAY" timeout 8 xdpyinfo >/dev/null 2>&1; then
        echo "ERRO: xdpyinfo falhou em DISPLAY=${X_DISPLAY}." >&2
        cat "$LOG" >&2 || true
        exit 1
    fi
    wait_for_log '\[agildo:xwayland\] ready DISPLAY=' 30
    echo "[smoke] PASS: XWayland ativo e validado em DISPLAY=${X_DISPLAY}"
else
    echo "[smoke] PASS: XWayland inicializado em DISPLAY=${X_DISPLAY} (xdpyinfo ausente)"
fi

# Teste de clipboard host -> nested (sem alterar o clipboard do host)
if [[ "$MODE" == "nested" ]] && command -v wl-paste >/dev/null 2>&1; then
    if HOST_CLIP="$(timeout 2 wl-paste -n --type text/plain 2>/dev/null || true)" && [[ -n "$HOST_CLIP" ]]; then
        SYNCED=0
        for _ in $(seq 1 20); do
            NESTED_CLIP="$(WAYLAND_DISPLAY="$SOCKET_NAME" timeout 1 wl-paste -n --type text/plain 2>/dev/null || true)"
            if [[ "$NESTED_CLIP" == "$HOST_CLIP" ]]; then
                SYNCED=1
                break
            fi
            sleep 0.1
        done
        if [[ "$SYNCED" -ne 1 ]]; then
            echo "ERRO: Sincronizacao de clipboard host->nested falhou." >&2
            exit 1
        fi
        echo "[smoke] PASS: Clipboard do host sincronizado para a sessao nested"
    fi
fi

# Teste de clipboard e primary selection dentro do compositor
if command -v wl-copy >/dev/null 2>&1 && command -v wl-paste >/dev/null 2>&1; then
    printf 'agildo-clip-test' | WAYLAND_DISPLAY="$SOCKET_NAME" wl-copy --type text/plain >/dev/null 2>&1
    GOT_CLIP="$(WAYLAND_DISPLAY="$SOCKET_NAME" timeout 2 wl-paste -n --type text/plain)"
    if [[ "$GOT_CLIP" != "agildo-clip-test" ]]; then
        echo "ERRO: Clipboard interno retornou '$GOT_CLIP' (esperado: agildo-clip-test)" >&2
        exit 1
    fi

    printf 'agildo-primary-test' | WAYLAND_DISPLAY="$SOCKET_NAME" wl-copy --primary --type text/plain >/dev/null 2>&1
    GOT_PRIM="$(WAYLAND_DISPLAY="$SOCKET_NAME" timeout 2 wl-paste -n --primary --type text/plain)"
    if [[ "$GOT_PRIM" != "agildo-primary-test" ]]; then
        echo "ERRO: Primary selection retornou '$GOT_PRIM' (esperado: agildo-primary-test)" >&2
        exit 1
    fi
    echo "[smoke] PASS: Clipboard e primary selection funcionando no compositor"
fi

# Abre duas janelas Wayland reais (foot)
WAYLAND_DISPLAY="$SOCKET_NAME" foot --title=AgildoTest1 sh -c "sleep 30" >/dev/null 2>&1 &
CLIENT1_PID=$!
wait_for_log '\[agildo:map\] id=1 ' 60
wait_for_log '\[agildo:geometry\] id=1 ' 60
wait_for_log '\[agildo:open_anim\] id=1 start ' 40
wait_for_log '\[agildo:open_anim\] id=1 done' 40

WAYLAND_DISPLAY="$SOCKET_NAME" foot --title=AgildoTest2 sh -c "sleep 30" >/dev/null 2>&1 &
CLIENT2_PID=$!
wait_for_log '\[agildo:map\] id=2 ' 60
wait_for_log '\[agildo:placement\] id=2 .* mode=centered' 60
wait_for_log '\[agildo:geometry\] id=2 ' 60
INIT_POS2="$(sed -n 's/.*\[agildo:geometry\] id=2 pos=(\([^)]*\)).*/\1/p' "$LOG" | tail -n1)"
if [[ -z "$INIT_POS2" ]]; then
    echo "ERRO: Nao foi possivel capturar posicao inicial centralizada de id=2." >&2
    exit 1
fi
echo "[smoke] PASS: 2 janelas criadas e centralizadas (id=1 e id=2 em ${INIT_POS2})"
step_pause

# 1. Alternancia de foco via Alt+J (2 -> 1) e Alt+Tab (1 -> 2)
printf 'alt+j\n' > "$FIFO"
wait_for_log '\[agildo:cycle\] Alternando foco: 2 -> 1' 30
wait_for_log '\[agildo:focus\] id=1 prev_id=2 .*raised=1' 30
step_pause

printf 'alt+tab\n' > "$FIFO"
wait_for_log '\[agildo:cycle\] Alternando foco: 1 -> 2' 30
wait_for_log '\[agildo:focus\] id=2 prev_id=1 .*raised=1' 30
echo "[smoke] PASS: Alternancia de foco e elevacao via Alt+J e Alt+Tab"
step_pause

# 2. Maximizacao via Alt+M e validacao dinamica da geometria do output
printf 'alt+m\n' > "$FIFO"
wait_for_log '\[agildo:maximize\] id=2 maximized=1 .* target=\(0,0 [0-9]+x[0-9]+\)' 30
TARGET_SIZE="$(sed -n 's/.*\[agildo:maximize\] id=2 maximized=1 .* target=(0,0 \([0-9]*x[0-9]*\)).*/\1/p' "$LOG" | tail -n1)"
if [[ -z "$TARGET_SIZE" ]]; then
    echo "ERRO: Nao foi possivel extrair target_size da maximizacao." >&2
    exit 1
fi
wait_for_log "\\[agildo:geometry\\] id=2 pos=\\(0,0\\) size=${TARGET_SIZE} maximized=1" 40
wait_for_log '\[agildo:morph_anim\] id=2 type=maximize (start|timeout_start) ' 40
wait_for_log '\[agildo:morph_anim\] id=2 type=maximize done' 40
echo "[smoke] PASS: Janela id=2 maximizada para ${TARGET_SIZE} (com morph suave)"
step_pause

# 3. Restauracao via Alt+M e validacao da geometria restaurada
printf 'alt+m\n' > "$FIFO"
wait_for_log '\[agildo:restore\] id=2 maximized=0' 30
wait_for_log "\\[agildo:geometry\\] id=2 pos=\\(${INIT_POS2}\\) size=.* maximized=0" 40
wait_for_log '\[agildo:morph_anim\] id=2 type=unmaximize (start|timeout_start) ' 40
wait_for_log '\[agildo:morph_anim\] id=2 type=unmaximize done' 40
echo "[smoke] PASS: Janela id=2 restaurada para geometria anterior (${INIT_POS2} com morph suave)"
step_pause

# 3a. Fullscreen direct scanout (fullscreen_tree) e restauracao em id=2
printf 'toggle_fullscreen\n' > "$FIFO"
wait_for_log '\[agildo:fullscreen\] id=2 fullscreen=1' 30
wait_for_log '\[agildo:scanout\] output=.* fullscreen_direct=1' 40
printf 'toggle_fullscreen\n' > "$FIFO"
wait_for_log '\[agildo:fullscreen\] id=2 fullscreen=0' 30
wait_for_log '\[agildo:scanout\] output=.* fullscreen_direct=0' 40
echo "[smoke] PASS: Fullscreen direct scanout (fullscreen_tree) e restauracao OK"
step_pause

# 3b. Protocolo agildo_shell_v1 (ACL, v9 mappings, foco, colisao fisica, oclusao) + minimizar/restaurar com animacao
ROGUE_SHELL="${TMP_DIR}/rogue-shell-client"
cp "$FOREIGN_TEST" "$ROGUE_SHELL"
chmod +x "$ROGUE_SHELL"
WAYLAND_DISPLAY="$SOCKET_NAME" timeout 5s "$ROGUE_SHELL" --expect-denied
WAYLAND_DISPLAY="$SOCKET_NAME" timeout 15s "$FOREIGN_TEST" --title AgildoTest2 --fifo "$FIFO"
wait_for_log '\[agildo:shell\] bind agildo_shell_v1' 20
wait_for_log '\[agildo:shell\] last client disconnected; dock_geom cleared' 20
wait_for_log '\[agildo:shell\] focused id=2 pid=[1-9][0-9]* app_id=.foot.' 20
wait_for_log '\[agildo:shell\] set_dock_geometry layout=\(0,660 1280x60\) edge=0 mode=0' 20
wait_for_log '\[agildo:collision\] id=2 clamped=\(100,650\)' 20
wait_for_log '\[agildo:occlusion\] occluded=1' 20
wait_for_log '\[agildo:occlusion\] occluded=0' 20
wait_for_log '\[agildo:foreign\] bind zwlr_foreign_toplevel_manager_v1' 20
wait_for_log '\[agildo:foreign\] set_rectangle id=2 rect=\(100,650 48x48\) layout=\(100,650 48x48\)' 20
wait_for_log '\[agildo:xdg\] request_minimize id=2' 20
wait_for_log '\[agildo:thumb\] id=2 size=[0-9]+x[0-9]+ force=1' 20
wait_for_log '\[agildo:genie\] id=2 mode=(composite|fallback) snapshot=[0-9]+x[0-9]+ .*surfaces=[1-9][0-9]*' 20
wait_for_log '\[agildo:anim\] id=2 type=minimize start' 20
wait_for_log '\[agildo:anim\] id=2 type=minimize done' 30
wait_for_log '\[agildo:foreign\] request_activate id=2 .* was_minimized=1' 20
wait_for_log '\[agildo:anim\] id=2 type=restore start' 20
wait_for_log '\[agildo:anim\] id=2 type=restore done' 30
wait_for_log '\[agildo:foreign\] request_minimize id=2 .* minimized=1' 20
wait_for_log '\[agildo:foreign\] request_minimize id=2 .* minimized=0' 20
wait_for_log '\[agildo:switch_anim\] id=1 start .* duration_ms=280' 20
wait_for_log '\[agildo:switch_anim\] id=1 done' 30
wait_for_log '\[agildo:switch_anim\] id=2 start .* duration_ms=280' 20
wait_for_log '\[agildo:switch_anim\] id=2 done' 30
if grep -Eq '\[agildo:(unmap|destroy)\] id=2' "$LOG"; then
    echo "ERRO: Janela id=2 foi fechada/unmapped durante o ciclo de minimizar/restaurar!" >&2
    cat "$LOG" >&2
    exit 1
fi
echo "[smoke] PASS: agildo_shell_v1 (foco, colisao, oclusao) + animacao VSync minimizar/restaurar"
step_pause

# 4. Maximizacao iniciada pelo proprio cliente (foot --maximized)
WAYLAND_DISPLAY="$SOCKET_NAME" foot --maximized --title=AgildoMaxClient sh -c "sleep 30" >/dev/null 2>&1 &
CLIENT3_PID=$!
wait_for_log '\[agildo:maximize\] id=3 maximized=1 .* target=\(0,0 [0-9]+x[0-9]+\)' 60
wait_for_log '\[agildo:map\] id=3 ' 60
wait_for_log "\\[agildo:geometry\\] id=3 pos=\\(0,0\\) size=${TARGET_SIZE} maximized=1" 60
echo "[smoke] PASS: Maximizacao iniciada pelo cliente (id=3, ${TARGET_SIZE})"
step_pause

# Fecha id=3 (focada) e id=2
printf 'alt+shift+c\n' > "$FIFO"
wait_for_log '\[agildo:unmap\] id=3' 40
wait_for_log '\[agildo:destroy\] id=3' 40
wait_for_log '\[agildo:focus\] id=2 prev_id=0 .*raised=1' 40

printf 'alt+shift+c\n' > "$FIFO"
wait_for_log '\[agildo:unmap\] id=2' 40
wait_for_log '\[agildo:destroy\] id=2' 40
wait_for_log '\[agildo:close_anim\] id=2 start ' 20
wait_for_log '\[agildo:close_anim\] done' 30
wait_for_log '\[agildo:focus\] id=1 prev_id=0 .*raised=1' 40
echo "[smoke] PASS: Fechamento de janelas com animacao suave e retorno de foco para id=1"
step_pause

# 4a. Teste de regressao xdg_popup (filho, aninhado e pai NULL sem SIGSEGV)
WAYLAND_DISPLAY="$SOCKET_NAME" timeout 10s "$POPUP_TEST"
wait_for_log '\[agildo:focus\] id=1 prev_id=0 .*raised=1' 40
echo "[smoke] PASS: xdg_popup aninhado e sem pai (NULL) configurados sem crash"
step_pause

# 4a-bis. Teste de regressao blur UAF (destruicao abrupta) + topbar reveal/retract + 2x maximize/unmaximize + escala/squash + wallpaper v7 + blur presentation
WALLPAPER_ARG2="${TMP_DIR}/wall2.ppm"
python3 -c '
with open("'"$WALLPAPER_ARG2"'", "wb") as f:
    f.write(b"P6\n16 16\n255\n" + b"\x80\x20\x40" * (16 * 16))
'
WAYLAND_DISPLAY="$SOCKET_NAME" timeout 15s "$BLUR_TOPBAR_TEST" --fifo "$FIFO" --wallpaper "$WALLPAPER_ARG2"
wait_for_log '\[agildo:topbar_reveal\] id=[0-9]+ hidden' 40
wait_for_log '\[agildo:topbar_reveal\] id=[0-9]+ reveal_start' 40
wait_for_log '\[agildo:topbar_reveal\] id=[0-9]+ revealed' 40
wait_for_log '\[agildo:topbar_reveal\] id=[0-9]+ retract_start' 40
wait_for_log '\[agildo:topbar_reveal\] reset ' 40
wait_for_log '\[agildo:scale\] live scale_percent=150' 40
wait_for_log '\[agildo:settings\] minimize_effect=1 \(squash\)' 40
wait_for_log '\[agildo:anim\] id=[0-9]+ type=minimize start .* effect=squash' 40
wait_for_log '\[agildo:settings\] minimize_effect=0 \(magic_lamp\)' 40
wait_for_log '\[agildo:wallpaper\] switched path=.*wall2\.ppm' 40
wait_for_log '\[agildo:cursor\] theme=.*breeze_cursors.* size=32' 40
wait_for_log '\[agildo:pointer\] speed=80% ' 40
wait_for_log '\[agildo:keyboard\] layout=.*br.* rate=30 delay=450' 40
CFG_JSON="${TMP_DIR}/config/agildo/compositor.json"
if [[ ! -f "$CFG_JSON" ]] || ! grep -q '"scale_percent"' "$CFG_JSON" || ! grep -q '"minimize_effect"' "$CFG_JSON" || ! grep -q '"wallpaper_path"' "$CFG_JSON" || ! grep -q 'wall2\.ppm' "$CFG_JSON" || ! grep -q '"cursor_size": 32' "$CFG_JSON" || ! grep -q '"pointer_speed_percent": 80' "$CFG_JSON" || ! grep -q '"repeat_rate": 30' "$CFG_JSON"; then
    echo "ERRO: compositor.json ausente ou incompleto em ${CFG_JSON}" >&2
    cat "$CFG_JSON" >&2 || true
    exit 1
fi
BLUR_UPDATE_COUNT="$(grep -c '\[agildo:blur\] regiao atualizada' "$LOG" || true)"
if [[ "${BLUR_UPDATE_COUNT:-0}" -gt 1 ]]; then
    echo "ERRO: Spam detectado no log de blur (${BLUR_UPDATE_COUNT} linhas 'regiao atualizada')" >&2
    cat "$LOG" >&2 || true
    exit 1
fi
echo "[smoke] PASS: Regressao blur UAF, topbar reveal/retract, desmaximizar, escala ao vivo, squash, wallpaper v7 e blur presentation"
step_pause

# 4a-ter. Teste de regressao XWayland Steam (miniatura ao vivo/minimizada, WM_CHANGE_STATE IconicState, animacao minimize/restore e filtro override_redirect)
WAYLAND_DISPLAY="$SOCKET_NAME" DISPLAY="$X_DISPLAY" timeout 15s "$XWAYLAND_STEAM_TEST"
wait_for_log '\[agildo:xw_minimize\] id=[0-9]+ app_id='\''steam'\'' minimized=1' 20
wait_for_log '\[agildo:xw_thumb\] id=[0-9]+ size=[0-9]+x[0-9]+ force=1' 20
wait_for_log '\[agildo:xw_anim\] id=[0-9]+ type=minimize done' 30
wait_for_log '\[agildo:xw_anim\] id=[0-9]+ type=restore done' 30
echo "[smoke] PASS: XWayland Steam (minimizar/restaurar com animacao, miniatura preservada e popups override_redirect filtrados)"
step_pause

# 4a-quater. Teste de escala independente por app XWayland (regras exact/wildcard, popups OR, clique preciso e persistencia)
WAYLAND_DISPLAY="$SOCKET_NAME" DISPLAY="$X_DISPLAY" timeout 15s "$XWAYLAND_SCALE_TEST" --fifo "$FIFO"
wait_for_log '\[agildo:xw_scale\] default_scale=125' 20
wait_for_log '\[agildo:xw_scale\] rule upsert match=class pattern='\''steam'\'' scale=150' 20
wait_for_log '\[agildo:xw_scale\] rule upsert match=class pattern='\''steam_app_\*'\'' scale=100' 20
wait_for_log '\[agildo:xw_scale\] rule upsert match=class pattern='\''steam'\'' scale=200' 20
if [[ ! -f "$CFG_JSON" ]] || [[ -f "${CFG_JSON}.tmp" ]] || ! grep -q '"xwayland_default_scale": 125' "$CFG_JSON" || ! grep -q '"steam"' "$CFG_JSON" || ! grep -q '"steam_app_\*"' "$CFG_JSON"; then
    echo "ERRO: persistencia de xwayland_scale_rules ausente ou .tmp residual em ${CFG_JSON}" >&2
    cat "$CFG_JSON" >&2 || true
    exit 1
fi
echo "[smoke] PASS: XWayland per-app scale (steam 150%->200%, popup OR, maximize 640x360, wildcard steam_app_* 100%, persistencia atomica)"
step_pause

# 4b. Clique no fundo (desktop ativo) e persistencia de window_positions.json
printf 'click_desktop\n' > "$FIFO"
wait_for_log '\[agildo:desktop_click\]' 20
wait_for_log '\[agildo:shell\] focused id=0 ' 20
POS_JSON="${TMP_DIR}/state/agildo/window_positions.json"
if [[ ! -f "$POS_JSON" ]] || ! grep -q '"foot"' "$POS_JSON" || ! grep -q '"width"' "$POS_JSON"; then
    echo "ERRO: window_positions.json ausente ou incompleto em ${POS_JSON}" >&2
    cat "$POS_JSON" >&2 || true
    exit 1
fi
echo "[smoke] PASS: Clique na area de trabalho limpou foco e window_positions.json salvo"
step_pause

# 4c. Protocolo agildo_settings_v1: ACL (rejeita cliente nao autorizado), setters/broadcasts/CRUD XWayland/clamp/protocol error
ROGUE_SETTINGS="${TMP_DIR}/rogue-settings-client"
cp "$SETTINGS_TEST" "$ROGUE_SETTINGS"
chmod +x "$ROGUE_SETTINGS"
WAYLAND_DISPLAY="$SOCKET_NAME" timeout 5s "$ROGUE_SETTINGS" --expect-denied
WAYLAND_DISPLAY="$SOCKET_NAME" timeout 15s "$SETTINGS_TEST" --wallpaper "$WALLPAPER_ARG2"
echo "[smoke] PASS: agildo_settings_v1 ACL, setters, broadcasts, regras XWayland e validacoes OK"
step_pause

# 5. Encerramento seguro via Alt+Shift+Q com codigo 0
printf 'alt+shift+q\n' > "$FIFO"
set +e
wait "$COMP_PID"
EXIT_CODE=$?
set -e
COMP_PID=""

if [[ "$EXIT_CODE" -ne 0 ]]; then
    echo "ERRO: Compositor encerrou com codigo $EXIT_CODE (esperado: 0)" >&2
    cat "$LOG" >&2
    exit 1
fi

wait_for_log '\[agildo:shutdown\] Encerramento concluido\.' 20
echo "[smoke] PASS: Encerramento limpo com codigo 0 (sem segfault)"

# 6. Reinicio com o mesmo compositor.json para validar persistencia real de agildo_settings_v1
FIFO2="${TMP_DIR}/control2.fifo"
LOG2="${TMP_DIR}/compositor2.log"
mkfifo "$FIFO2"
if [[ "$MODE" == "headless" ]]; then
    AGILDO_ALLOW_SETTINGS_TEST=1 XDG_CONFIG_HOME="${TMP_DIR}/config" XDG_STATE_HOME="${TMP_DIR}/state" WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 \
        timeout -k 2 15s "$BIN" -d --control-fifo "$FIFO2" -s "true" >"$LOG2" 2>&1 &
    COMP_PID=$!
else
    AGILDO_ALLOW_SETTINGS_TEST=1 XDG_CONFIG_HOME="${TMP_DIR}/config" XDG_STATE_HOME="${TMP_DIR}/state" \
        timeout -k 2 15s "$BIN" -d --control-fifo "$FIFO2" -s "true" >"$LOG2" 2>&1 &
    COMP_PID=$!
fi
LOG="$LOG2"
wait_for_log 'WAYLAND_DISPLAY=wayland-' 50
SOCKET2="$(sed -n 's/.*WAYLAND_DISPLAY=\([^[:space:]]*\).*/\1/p' "$LOG2" | head -n1)"
if [[ -z "$SOCKET2" ]]; then
    echo "ERRO: Nao foi possivel extrair WAYLAND_DISPLAY apos reinicio." >&2
    cat "$LOG2" >&2 || true
    exit 1
fi
WAYLAND_DISPLAY="$SOCKET2" timeout 10s "$SETTINGS_TEST" --verify-persisted --wallpaper "$WALLPAPER_ARG2"
printf 'alt+shift+q\n' > "$FIFO2"
set +e
wait "$COMP_PID"
EXIT_CODE2=$?
set -e
COMP_PID=""
if [[ "$EXIT_CODE2" -ne 0 ]]; then
    echo "ERRO: Compositor reiniciado encerrou com codigo $EXIT_CODE2" >&2
    cat "$LOG2" >&2 || true
    exit 1
fi
wait_for_log '\[agildo:shutdown\] Encerramento concluido\.' 20
echo "[smoke] PASS: Persistencia apos reinicio validada em agildo_settings_v1"

# 7. Regressao HiDPI (output 200%, ex.: 2560x1440 -> logico 1280x720): sem dupla escala, posicionamento fisico->logico e 100% 1:1
FIFO3="${TMP_DIR}/control3.fifo"
LOG3="${TMP_DIR}/compositor3.log"
mkfifo "$FIFO3"
if [[ "$MODE" == "headless" ]]; then
    AGILDO_SCALE=2.0 AGILDO_HEADLESS_SIZE=2560x1440 XDG_CONFIG_HOME="${TMP_DIR}/config3" XDG_STATE_HOME="${TMP_DIR}/state3" \
        WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 \
        timeout -k 2 25s "$BIN" -d --control-fifo "$FIFO3" -s "true" >"$LOG3" 2>&1 &
    COMP_PID=$!
else
    AGILDO_SCALE=2.0 XDG_CONFIG_HOME="${TMP_DIR}/config3" XDG_STATE_HOME="${TMP_DIR}/state3" \
        timeout -k 2 25s "$BIN" -d --control-fifo "$FIFO3" -s "true" >"$LOG3" 2>&1 &
    COMP_PID=$!
fi
LOG="$LOG3"
wait_for_log 'WAYLAND_DISPLAY=wayland-' 50
wait_for_log '\[agildo:scale\] output=.* scale=2\.00 \(200%\)' 30
wait_for_log '\[agildo:xwayland\] initialized DISPLAY=:' 30
SOCKET3="$(sed -n 's/.*WAYLAND_DISPLAY=\([^[:space:]]*\).*/\1/p' "$LOG3" | head -n1)"
X_DISPLAY3="$(sed -n 's/.*\[agildo:xwayland\] initialized DISPLAY=\([^[:space:]]*\).*/\1/p' "$LOG3" | head -n1)"
if [[ -z "$SOCKET3" ]] || [[ -z "$X_DISPLAY3" ]]; then
    echo "ERRO: Falha ao extrair WAYLAND_DISPLAY ou DISPLAY na sessao HiDPI." >&2
    cat "$LOG3" >&2 || true
    exit 1
fi
if command -v xdpyinfo >/dev/null 2>&1; then
    DISPLAY="$X_DISPLAY3" timeout 8 xdpyinfo >/dev/null 2>&1 || true
    wait_for_log '\[agildo:xwayland\] ready DISPLAY=' 30
fi
WAYLAND_DISPLAY="$SOCKET3" DISPLAY="$X_DISPLAY3" timeout 20s "$XWAYLAND_SCALE_TEST" --fifo "$FIFO3" --output-scale 200
printf 'alt+shift+q\n' > "$FIFO3"
set +e
wait "$COMP_PID"
EXIT_CODE3=$?
set -e
COMP_PID=""
if [[ "$EXIT_CODE3" -ne 0 ]]; then
    echo "ERRO: Compositor HiDPI encerrou com codigo $EXIT_CODE3" >&2
    cat "$LOG3" >&2 || true
    exit 1
fi
wait_for_log '\[agildo:shutdown\] Encerramento concluido\.' 20
echo "[smoke] PASS: Regressao HiDPI (output 200%, regras 150%/200%/100%, posicionamento fisico->logico e clamp)"
echo "[smoke] TODOS OS TESTES PASSARAM (${MODE})."
