// Only this short-lived helper loads the Cutefish toolkit. The parent keeps
// the Wayland seat, the original button serial and the status-item surface.
#include "menu-protocol.h"
#include <base/dbus.h>
#include <base/event_loop.h>
#include <ui/application.h>
#include <ui/embedded_host.h>
#include <ui/embedded_window.h>
#include <ui/keys.h>
#include <ui/menu.h>
#include <ui/popup_glass.h>
#include <ui/theme.h>
#include <linux/input-event-codes.h>
#include <sys/socket.h>
#include <cerrno>
#include <cmath>
#include <vector>

using namespace cutefish;

class Host final : public ui::EmbeddedHost {
public:
    ui::EmbeddedWindow *popup = nullptr;

    void popupShown(ui::EmbeddedWindow *window) override {
        popup = window;
        const auto size = window->size();
        window->setScale(2);
        window->setPopupGeometry({0, 35, std::ceil(size.width), std::ceil(size.height)});
    }
    void popupHidden(ui::EmbeddedWindow *) override { popup = nullptr; }
};

static void appearance(bool dark)
{
    using namespace base::dbus;
    Proxy service(Connection::session(), "org.cutefish.Services",
                  "/org/cutefish/Services/Appearance", "org.cutefish.Services.Appearance");
    service.setTimeout(std::chrono::milliseconds(100));
    VariantMap settings;
    service.getAll().read(settings);
    dark = settings["isDarkMode"].get<bool>().value_or(dark);
    auto theme = dark ? ui::Theme::dark() : ui::Theme::light();
    theme.fontFamily = settings["systemFont"].get<std::string>().value_or(theme.fontFamily);
    theme.fontPointSize = settings["systemFontPointSize"].get<double>().value_or(theme.fontPointSize);
    using namespace ui::accent;
    const ui::Color accents[] = {blue, red, green, purple, pink, orange, grey};
    const auto accent = settings["accentColor"].get<int>().value_or(-1);
    if (accent >= 0 && accent < int(std::size(accents))) theme.highlight = accents[accent];
    ui::Theme::setCurrent(theme);
}

static bool reply(const void *data, size_t length)
{
    auto bytes = static_cast<const char *>(data);
    while (length) {
        ssize_t n = send(0, bytes, length, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        bytes += n;
        length -= n;
    }
    return true;
}

static uint32_t keySymbol(int code)
{
    switch (code) {
    case KEY_UP: return ui::key::Up;
    case KEY_DOWN: return ui::key::Down;
    case KEY_ESC: return ui::key::Escape;
    case KEY_ENTER: case KEY_KPENTER: return ui::key::Return;
    case KEY_SPACE: return ui::key::Space;
    case KEY_TAB: return ui::key::Tab;
    default: return 0;
    }
}

int main(int argc, char **argv)
{
    if (argc != 3) return 1;
    ui::Application app(argc, argv, ui::Application::Platform::Embedded);
    appearance(argv[2][0] == '1');
    Host host;
    ui::EmbeddedWindow::setHost(&host);
    ui::EmbeddedWindow parent;
    parent.setScale(2);
    parent.setSize({164, 32});
    parent.setKeyboardFocus(true);

    int action = IDLE;
    ui::Menu menu;
    auto login = menu.addItem("Autostart", [&] { action = LOGIN; });
    menu.setItemChecked(login, argv[1][0] == '1');
    menu.addItem("Check for Updates", [&] { action = CHECK; });
    menu.addSeparator();
    menu.addItem("Quit", [&] { action = QUIT; });
    menu.popupAt(&parent, {0, 35});
    app.loop().dispatch();
    auto *popup = host.popup;
    if (!popup) return 1;

    auto glass = ui::popupGlass(ui::Theme::current().darkMode);
    MenuInfo info = {
        popup->pixelWidth()/2, popup->pixelHeight()/2, int(popup->blurRadius()),
        {glass.blurSigma, glass.bevel, glass.depth, glass.ior, glass.profile,
         glass.displacement, glass.chroma},
        {glass.lightAngle, glass.specularIntensity, glass.shininess, glass.sheen,
         glass.ambientOcclusion, glass.ambientOcclusionRadius},
        {glass.tintRed, glass.tintGreen, glass.tintBlue, glass.tintAlpha},
        glass.saturation, glass.rim
    };
    if (!reply(&info, sizeof info)) return 1;

    std::vector<uint32_t> pixels(info.width*info.height*4);
    Input in;
    while (recv(0, &in, sizeof in, MSG_WAITALL) == sizeof in) {
        ui::PointF pos{double(in.x), double(in.y)};
        switch (in.type) {
        case ENTER: popup->pointerEnter(pos); break;
        case MOVE: popup->pointerMove(pos); break;
        case LEAVE: popup->pointerLeave(); break;
        case PRESS: case RELEASE:
            popup->pointerButton(ui::MouseButton::Left, in.type == PRESS);
            break;
        case KEY:
            if (auto symbol = keySymbol(in.x)) {
                ui::KeyEvent event;
                event.key = symbol;
                parent.key(event, true);
                parent.key(event, false);
            }
            break;
        case DRAW: {
            const auto &f = popup->render();
            if (!f.pixels || f.width != info.width*2 || f.height != info.height*2)
                return 1;
            // Toolkit RGBA to wl_shm ARGB8888, both premultiplied.
            for (int y = 0; y < f.height; ++y) {
                auto src = f.pixels + y*f.stride;
                auto dest = pixels.data() + y*f.width;
                for (int x = 0; x < f.width; ++x, src += 4)
                    dest[x] = uint32_t(src[3]) << 24 | src[0] << 16 | src[1] << 8 | src[2];
            }
            if (!reply(pixels.data(), pixels.size()*4)) return 1;
            continue;
        }
        default: return 1;
        }
        app.loop().dispatch();
        if (action == IDLE && !host.popup) action = CLOSE;
        int result = action == IDLE && popup->needsRender() ? REPAINT : action;
        if (!reply(&result, sizeof result) || action != IDLE) break;
    }
}
