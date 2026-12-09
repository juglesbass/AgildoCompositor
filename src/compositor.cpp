#include "compositor.hpp"
#include "wlr_bridge.h"

#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

namespace agildo {

Compositor::Compositor(CompositorOptions options)
    : options_(std::move(options)) {}

Compositor::~Compositor() {
    stop_nested_clipboard_bridge();
    if (backend_ != nullptr) {
        agildo_backend_destroy(backend_);
        backend_ = nullptr;
    }
}

bool Compositor::initialize() {
    if (backend_ != nullptr) {
        return true;
    }

    const char *env_wallpaper = std::getenv("AGILDO_WALLPAPER");
    std::string resolved_wallpaper = !options_.wallpaper_path.empty()
        ? options_.wallpaper_path
        : (env_wallpaper != nullptr ? env_wallpaper : "");
    if (!resolved_wallpaper.empty()) {
        setenv("AGILDO_WALLPAPER", resolved_wallpaper.c_str(), 1);
    }

    const char *env_scale = std::getenv("AGILDO_SCALE");
    float resolved_scale = options_.output_scale;
    if (resolved_scale <= 0.0f && env_scale != nullptr && env_scale[0] != '\0') {
        float parsed = std::strtof(env_scale, nullptr);
        if (parsed >= 0.5f && parsed <= 4.0f) {
            resolved_scale = parsed;
        }
    }

    AgildoConfig cfg{};
    cfg.xkb_layout = options_.xkb_layout.empty() ? "br" : options_.xkb_layout.c_str();
    cfg.xkb_model = options_.xkb_model.empty() ? nullptr : options_.xkb_model.c_str();
    cfg.xkb_variant = options_.xkb_variant.empty() ? nullptr : options_.xkb_variant.c_str();
    cfg.xkb_options = options_.xkb_options.empty() ? nullptr : options_.xkb_options.c_str();
    cfg.control_fifo = options_.control_fifo.empty() ? nullptr : options_.control_fifo.c_str();
    cfg.wallpaper_path = resolved_wallpaper.empty() ? nullptr : resolved_wallpaper.c_str();
    cfg.output_scale = resolved_scale;
    cfg.repeat_rate = 25;
    cfg.repeat_delay = 600;
    cfg.debug_logging = options_.debug;

    backend_ = agildo_backend_create(&cfg);
    return backend_ != nullptr;
}

void Compositor::start_nested_clipboard_bridge(
    const std::string &parent_display,
    const std::string &nested_display
) {
    if (clipboard_bridge_pid_ > 0) {
        return;
    }
    if (access("/usr/bin/wl-paste", X_OK) != 0 || access("/usr/bin/wl-copy", X_OK) != 0) {
        return;
    }

    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        std::signal(SIGCHLD, SIG_DFL);

        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) {
                close(devnull);
            }
        }

        setenv("AGILDO_PARENT_DISPLAY", parent_display.c_str(), 1);
        setenv("AGILDO_NESTED_DISPLAY", nested_display.c_str(), 1);

        const char *script =
            "if WAYLAND_DISPLAY=\"$AGILDO_PARENT_DISPLAY\" wl-paste --list-types 2>/dev/null | grep -qx 'text/plain'; then "
            "  WAYLAND_DISPLAY=\"$AGILDO_PARENT_DISPLAY\" wl-paste -n --type text/plain 2>/dev/null | "
            "  WAYLAND_DISPLAY=\"$AGILDO_NESTED_DISPLAY\" wl-copy --type text/plain 2>/dev/null || true; "
            "fi; "
            "exec env WAYLAND_DISPLAY=\"$AGILDO_PARENT_DISPLAY\" wl-paste --watch sh -c '"
            "  if WAYLAND_DISPLAY=\"$AGILDO_PARENT_DISPLAY\" wl-paste --list-types 2>/dev/null | grep -qx \"text/plain\"; then "
            "    WAYLAND_DISPLAY=\"$AGILDO_PARENT_DISPLAY\" wl-paste -n --type text/plain 2>/dev/null | "
            "    WAYLAND_DISPLAY=\"$AGILDO_NESTED_DISPLAY\" wl-copy --type text/plain 2>/dev/null || true; "
            "  fi"
            "'";

        execl("/bin/sh", "/bin/sh", "-c", script, nullptr);
        _exit(127);
    } else if (pid > 0) {
        clipboard_bridge_pid_ = pid;
    }
}

void Compositor::stop_nested_clipboard_bridge() {
    if (clipboard_bridge_pid_ <= 0) {
        return;
    }
    kill(-clipboard_bridge_pid_, SIGTERM);
    kill(clipboard_bridge_pid_, SIGTERM);

    pid_t res = 0;
    for (int i = 0; i < 20; ++i) {
        res = waitpid(clipboard_bridge_pid_, nullptr, WNOHANG);
        if (res != 0) {
            break;
        }
        usleep(10000);
    }
    if (res == 0) {
        kill(-clipboard_bridge_pid_, SIGKILL);
        kill(clipboard_bridge_pid_, SIGKILL);
        waitpid(clipboard_bridge_pid_, nullptr, 0);
    }
    clipboard_bridge_pid_ = -1;
}

int Compositor::run() {
    if (backend_ == nullptr && !initialize()) {
        std::cerr << "[agildo] Falha ao inicializar backend Wayland.\n";
        return 1;
    }

    const char *env_wayland = std::getenv("WAYLAND_DISPLAY");
    const std::string parent_wayland = env_wayland != nullptr ? env_wayland : "";
    const char *env_backends = std::getenv("WLR_BACKENDS");
    const bool is_headless =
        env_backends != nullptr && std::string(env_backends) == "headless";

    const char *socket_name = nullptr;
    if (!agildo_backend_start(backend_, &socket_name)) {
        std::cerr << "[agildo] Falha ao iniciar backend wlroots.\n";
        return 1;
    }

    if (socket_name != nullptr) {
        setenv("WAYLAND_DISPLAY", socket_name, 1);
        std::cout << "[agildo] Compositor Wayland rodando em WAYLAND_DISPLAY="
                  << socket_name << std::endl;

        if (!is_headless && !parent_wayland.empty() && parent_wayland != socket_name) {
            start_nested_clipboard_bridge(parent_wayland, socket_name);
        }
    }

    if (!options_.startup_command.empty()) {
        pid_t pid = fork();
        if (pid == 0) {
            pid_t gc = fork();
            if (gc == 0) {
                setsid();
                std::signal(SIGCHLD, SIG_DFL);
                unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
                unsetenv("KDE_FULL_SESSION");
                unsetenv("KDE_SESSION_VERSION");
                unsetenv("SWAYSOCK");
                unsetenv("DESKTOP_SESSION");
                setenv("XDG_SESSION_TYPE", "wayland", 1);
                setenv("XDG_CURRENT_DESKTOP", "agildo", 1);
                if (std::getenv("QT_QPA_PLATFORMTHEME") == nullptr) {
                    setenv("QT_QPA_PLATFORMTHEME", "kde", 1);
                }

                execl("/bin/sh", "/bin/sh", "-c", options_.startup_command.c_str(), nullptr);
                _exit(127);
            }
            _exit(0);
        } else if (pid > 0) {
            waitpid(pid, nullptr, 0);
        } else {
            std::cerr << "[agildo] Aviso: falha ao executar comando inicial.\n";
        }
    }

    agildo_backend_run(backend_);
    stop_nested_clipboard_bridge();
    return 0;
}

void Compositor::request_quit() {
    if (backend_ != nullptr) {
        agildo_backend_request_quit(backend_);
    }
}

} // namespace agildo
