#include "compositor.hpp"

#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {

void print_usage(const char *prog) {
    std::cout
        << "Uso: " << prog << " [opcoes]\n\n"
        << "Opcoes:\n"
        << "  -s <comando>           Executa um comando dentro do compositor ao iniciar\n"
        << "  --wallpaper <caminho>  Define imagem de papel de parede (ou AGILDO_WALLPAPER)\n"
        << "  --scale <fator>        Define escala da tela (ex: 2.0, ou AGILDO_SCALE)\n"
        << "  --control-fifo <path>  FIFO de controle para testes automatizados\n"
        << "  -d, --debug            Ativa logs detalhados do wlroots\n"
        << "  -h, --help             Mostra esta ajuda\n\n"
        << "Atalhos (Fase 1):\n"
        << "  Alt + Shift + Q        Encerra o compositor com seguranca\n"
        << "  Alt + Botao Esquerdo   Move a janela sob o cursor\n"
        << "  Alt + Botao Direito    Redimensiona a janela sob o cursor\n"
        << "  Alt + M                Maximiza ou restaura a janela em foco\n"
        << "  Alt + Tab / Alt + J    Alterna foco e eleva a proxima janela\n"
        << "  Alt + Shift + C        Fecha a janela em foco\n"
        << "  Alt + F4               Fecha a janela em foco\n";
}

} // namespace

int main(int argc, char **argv) {
    std::signal(SIGPIPE, SIG_IGN);
    agildo::CompositorOptions options;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "-d" || arg == "--debug") {
            options.debug = true;
        } else if (arg == "-s") {
            if (i + 1 >= argc) {
                std::cerr << "Erro: -s requer um argumento de comando.\n";
                return 1;
            }
            options.startup_command = argv[++i];
        } else if (arg == "--wallpaper") {
            if (i + 1 >= argc) {
                std::cerr << "Erro: --wallpaper requer um caminho de imagem.\n";
                return 1;
            }
            options.wallpaper_path = argv[++i];
        } else if (arg.rfind("--wallpaper=", 0) == 0) {
            options.wallpaper_path = arg.substr(12);
        } else if (arg == "--scale") {
            if (i + 1 >= argc) {
                std::cerr << "Erro: --scale requer um valor numerico (ex: 2.0).\n";
                return 1;
            }
            float s = std::strtof(argv[++i], nullptr);
            if (s < 0.5f || s > 4.0f) {
                std::cerr << "Erro: --scale deve estar entre 0.5 e 4.0.\n";
                return 1;
            }
            options.output_scale = s;
        } else if (arg.rfind("--scale=", 0) == 0) {
            float s = std::strtof(arg.substr(8).c_str(), nullptr);
            if (s < 0.5f || s > 4.0f) {
                std::cerr << "Erro: --scale deve estar entre 0.5 e 4.0.\n";
                return 1;
            }
            options.output_scale = s;
        } else if (arg == "--control-fifo") {
            if (i + 1 >= argc) {
                std::cerr << "Erro: --control-fifo requer um caminho.\n";
                return 1;
            }
            options.control_fifo = argv[++i];
        } else {
            std::cerr << "Argumento desconhecido: " << arg << "\n";
            print_usage(argv[0]);
            return 1;
        }
    }

    agildo::Compositor compositor(std::move(options));
    if (!compositor.initialize()) {
        std::cerr << "[agildo] Nao foi possivel criar o compositor.\n";
        return 1;
    }

    return compositor.run();
}
