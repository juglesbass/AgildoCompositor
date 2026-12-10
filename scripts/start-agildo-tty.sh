#!/usr/bin/env bash
export AGILDO_SCALE="${AGILDO_SCALE:-2.0}"
set -euo pipefail

SDDM_MODE=0
CLI_SCALE_SET=0
WALLPAPER_PATH=""

while [[ $# -gt 0 ]]; do
    arg="$1"
    case "$arg" in
        --sddm)
            SDDM_MODE=1
            shift
            ;;
        --scale)
            if [[ $# -lt 2 ]]; then
                echo "[agildo] ERRO: --scale requer um valor numérico (ex: 2.0)." >&2
                exit 1
            fi
            export AGILDO_SCALE="$2"
            CLI_SCALE_SET=1
            shift 2
            ;;
        --scale=*)
            export AGILDO_SCALE="${arg#--scale=}"
            CLI_SCALE_SET=1
            shift
            ;;
        -h|--help)
            cat <<'EOF'
Uso: start-agildo-tty.sh [--sddm] [--scale <fator>] [caminho-do-wallpaper]

Inicia o AgildoCompositor diretamente em DRM/KMS (TTY real ou SDDM).
  --sddm          Atualiza D-Bus/systemd user environment (use apenas em sessão standalone do SDDM).
  --scale <fator> Escala lógica da tela (padrão via AGILDO_SCALE=2.0).
EOF
            exit 0
            ;;
        *)
            if [[ -z "$WALLPAPER_PATH" ]]; then
                WALLPAPER_PATH="$arg"
                shift
            else
                echo "[agildo] Argumento inesperado: $arg" >&2
                exit 1
            fi
            ;;
    esac
done

if [[ "$SDDM_MODE" -eq 0 && ( -n "${WAYLAND_DISPLAY:-}" || -n "${DISPLAY:-}" ) ]]; then
    echo "[agildo] ERRO: Sessão gráfica já ativa (WAYLAND_DISPLAY=${WAYLAND_DISPLAY:-}, DISPLAY=${DISPLAY:-})." >&2
    echo "[agildo] Não execute este script de dentro do KDE Plasma." >&2
    echo "[agildo] Pressione Ctrl+Alt+F3 para ir a um TTY real, faça login e execute:" >&2
    echo "         $0" >&2
    exit 1
fi

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

resolve_compositor_bin() {
    if [[ -n "${AGILDO_COMPOSITOR_BIN:-}" ]] && [[ -x "${AGILDO_COMPOSITOR_BIN}" ]]; then
        printf '%s\n' "${AGILDO_COMPOSITOR_BIN}"
        return 0
    fi
    local repo_bin="${SCRIPT_DIR}/../build/agildo-compositor"
    if [[ -x "$repo_bin" ]]; then
        printf '%s\n' "$repo_bin"
        return 0
    fi
    command -v agildo-compositor 2>/dev/null || return 1
}

resolve_dock_bin() {
    if [[ -n "${AGILDO_SHELL_BIN:-}" ]] && [[ -x "${AGILDO_SHELL_BIN}" ]]; then
        printf '%s\n' "${AGILDO_SHELL_BIN}"
        return 0
    fi
    if [[ -n "${AGILDO_DOCK_BIN:-}" ]] && [[ -x "${AGILDO_DOCK_BIN}" ]]; then
        printf '%s\n' "${AGILDO_DOCK_BIN}"
        return 0
    fi
    if [[ -x "$HOME/.local/bin/agildoshell" ]]; then
        printf '%s\n' "$HOME/.local/bin/agildoshell"
        return 0
    fi
    local path_bin=""
    path_bin="$(command -v agildoshell 2>/dev/null || true)"
    if [[ -n "$path_bin" ]] && [[ -x "$path_bin" ]]; then
        printf '%s\n' "$path_bin"
        return 0
    fi
    if [[ -x "$HOME/AgildoShell/build/agildodock" ]]; then
        printf '%s\n' "$HOME/AgildoShell/build/agildodock"
        return 0
    fi
    return 1
}

COMPOSITOR_BIN="$(resolve_compositor_bin || true)"
DOCK_BIN="$(resolve_dock_bin || true)"

if [[ -z "$COMPOSITOR_BIN" ]] || [[ ! -x "$COMPOSITOR_BIN" ]]; then
    echo "[agildo] ERRO: Binário do compositor não encontrado ou não executável." >&2
    exit 1
fi

if [[ -z "$DOCK_BIN" ]] || [[ ! -x "$DOCK_BIN" ]]; then
    echo "[agildo] ERRO: Binário do AgildoShell (agildoshell) não encontrado ou não executável." >&2
    exit 1
fi

resolve_wallpaper() {
    if [[ -n "$WALLPAPER_PATH" ]] && [[ -r "$WALLPAPER_PATH" ]]; then
        printf '%s\n' "$WALLPAPER_PATH"
        return 0
    fi
    if [[ -n "${AGILDO_WALLPAPER:-}" ]] && [[ -r "${AGILDO_WALLPAPER}" ]]; then
        printf '%s\n' "$AGILDO_WALLPAPER"
        return 0
    fi
    local user_wall_cfg="${XDG_CONFIG_HOME:-$HOME/.config}/agildo/wallpaper"
    if [[ -r "$user_wall_cfg" ]]; then
        local configured
        configured="$(head -n1 "$user_wall_cfg" | tr -d '\r\n')"
        if [[ -n "$configured" ]] && [[ -r "$configured" ]]; then
            printf '%s\n' "$configured"
            return 0
        fi
    fi
    local candidate
    for candidate in \
        "/usr/share/wallpapers/cachyos-wallpapers/CachyOS_GreenSpace.png" \
        "/usr/share/wallpapers/cachyos-wallpapers/CachyAdventure169.png" \
        "/usr/share/wallpapers/cachyos-wallpapers/Abstract.png"; do
        if [[ -r "$candidate" ]]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    return 1
}

WALLPAPER_ARGS=()
if RESOLVED_WALLPAPER="$(resolve_wallpaper)"; then
    export AGILDO_WALLPAPER="$RESOLVED_WALLPAPER"
    WALLPAPER_ARGS=(--wallpaper "$RESOLVED_WALLPAPER")
elif [[ -n "$WALLPAPER_PATH" ]]; then
    echo "[agildo] Aviso: wallpaper não legível ($WALLPAPER_PATH); usando fundo padrão." >&2
fi

PORTAL_DIR="${XDG_CONFIG_HOME:-$HOME/.config}/xdg-desktop-portal"
PORTAL_FILE="$PORTAL_DIR/agildo-portals.conf"
if [[ ! -e "$PORTAL_FILE" ]]; then
    mkdir -p "$PORTAL_DIR"
    cat >"$PORTAL_FILE" <<'EOF'
[preferred]
default=kde;gtk
org.freedesktop.impl.portal.Settings=kde;gtk
org.freedesktop.impl.portal.ScreenCast=wlr;kde;gtk
org.freedesktop.impl.portal.Screenshot=wlr;kde;gtk
EOF
elif ! grep -q '^org\.freedesktop\.impl\.portal\.ScreenCast=' "$PORTAL_FILE"; then
    cat >>"$PORTAL_FILE" <<'EOF'
org.freedesktop.impl.portal.ScreenCast=wlr;kde;gtk
org.freedesktop.impl.portal.Screenshot=wlr;kde;gtk
EOF
fi

unset HYPRLAND_INSTANCE_SIGNATURE KDE_FULL_SESSION KDE_SESSION_VERSION SWAYSOCK DESKTOP_SESSION || true
export XDG_SESSION_TYPE="wayland"
export XDG_CURRENT_DESKTOP="agildo"
export QT_QPA_PLATFORM="wayland"
export QT_QPA_PLATFORMTHEME="kde"
export MOZ_ENABLE_WAYLAND=1

printf -v DOCK_QUOTED '%q' "$DOCK_BIN"
USE_SYSTEMD_DOCK=0
if [[ "$SDDM_MODE" -eq 1 ]] && \
   [[ "$DOCK_BIN" == "$HOME/.local/bin/agildoshell" || "$DOCK_BIN" == "/usr/bin/agildoshell" || "$DOCK_BIN" == "/usr/local/bin/agildoshell" ]] && \
   command -v systemctl >/dev/null 2>&1 && \
   systemctl --user cat agildo-dock.service >/dev/null 2>&1; then
    USE_SYSTEMD_DOCK=1
fi

if [[ "$SDDM_MODE" -eq 1 ]]; then
    if [[ "$USE_SYSTEMD_DOCK" -eq 1 ]]; then
        STARTUP_CMD="dbus-update-activation-environment --systemd WAYLAND_DISPLAY DISPLAY XDG_CURRENT_DESKTOP XDG_SESSION_TYPE QT_QPA_PLATFORM QT_QPA_PLATFORMTHEME MOZ_ENABLE_WAYLAND AGILDO_WALLPAPER >/dev/null 2>&1 || true; systemctl --user restart agildo-dock.service"
    else
        STARTUP_CMD="dbus-update-activation-environment --systemd WAYLAND_DISPLAY DISPLAY XDG_CURRENT_DESKTOP XDG_SESSION_TYPE QT_QPA_PLATFORM QT_QPA_PLATFORMTHEME MOZ_ENABLE_WAYLAND AGILDO_WALLPAPER >/dev/null 2>&1 || true; exec $DOCK_QUOTED"
    fi
else
    STARTUP_CMD="exec $DOCK_QUOTED"
fi

CACHE_DIR="${XDG_CACHE_HOME:-$HOME/.cache}"
mkdir -p "$CACHE_DIR"
LOG_FILE="$CACHE_DIR/agildo-compositor.log"
[[ -f "$LOG_FILE" ]] && mv -f "$LOG_FILE" "${LOG_FILE}.prev"

SCALE_ARGS=()
if [[ "$CLI_SCALE_SET" -eq 1 ]]; then
    SCALE_ARGS=(--scale "$AGILDO_SCALE")
    echo "[agildo] Iniciando AgildoCompositor em DRM/KMS (cli scale=${AGILDO_SCALE})..."
else
    echo "[agildo] Iniciando AgildoCompositor em DRM/KMS (fallback AGILDO_SCALE=${AGILDO_SCALE})..."
fi
echo "[agildo] Log salvo em: $LOG_FILE"
echo "[agildo] Atalhos: Alt+Enter (terminal) | Alt+Shift+Q (sair) | Ctrl+Alt+F1/F2 (voltar ao Plasma/SDDM)"

if [[ "$USE_SYSTEMD_DOCK" -eq 1 ]]; then
    "$COMPOSITOR_BIN" -d "${SCALE_ARGS[@]}" "${WALLPAPER_ARGS[@]}" -s "$STARTUP_CMD" >"$LOG_FILE" 2>&1
    rc=$?
    systemctl --user stop agildo-dock.service >/dev/null 2>&1 || true
    exit "$rc"
fi

exec "$COMPOSITOR_BIN" -d "${SCALE_ARGS[@]}" "${WALLPAPER_ARGS[@]}" -s "$STARTUP_CMD" >"$LOG_FILE" 2>&1
