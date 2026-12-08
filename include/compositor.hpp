#ifndef AGILDO_COMPOSITOR_HPP
#define AGILDO_COMPOSITOR_HPP

#include <string>
#include <sys/types.h>

struct AgildoBackend;

namespace agildo {

struct CompositorOptions {
    std::string xkb_layout = "br";
    std::string xkb_model = "abnt2";
    std::string xkb_variant;
    std::string xkb_options;
    std::string startup_command;
    std::string control_fifo;
    std::string wallpaper_path;
    float output_scale = 0.0f;
    bool debug = false;
};

class Compositor {
public:
    explicit Compositor(CompositorOptions options);
    ~Compositor();

    Compositor(const Compositor &) = delete;
    Compositor &operator=(const Compositor &) = delete;
    Compositor(Compositor &&) = delete;
    Compositor &operator=(Compositor &&) = delete;

    bool initialize();
    int run();
    void request_quit();

private:
    void start_nested_clipboard_bridge(
        const std::string &parent_display,
        const std::string &nested_display
    );
    void stop_nested_clipboard_bridge();

    CompositorOptions options_;
    AgildoBackend *backend_ = nullptr;
    pid_t clipboard_bridge_pid_ = -1;
};

} // namespace agildo

#endif // AGILDO_COMPOSITOR_HPP
