#include "driver.hpp"
#include <catch2/catch_test_macros.hpp>
#include <atspi/atspi.h>
#include <dbus/dbus.h>
#include <gtk/gtk.h>
#include <X11/XKBlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <sys/wait.h>
#include <chrono>
#include <fstream>
#include <functional>
#include <future>
#include <stdexcept>
#include <vector>

std::string read_file(const fs::path &file) {
    std::ifstream input(file, std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot read " + file.string());
    return {std::istreambuf_iterator<char>(input), {}};
}

void write_file(const fs::path &file, const std::string &bytes) {
    std::ofstream out(file, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << bytes;
    out.close();
}

Workspace::Workspace() {
    g_autofree char *dir = g_dir_make_tmp("scrollcase-XXXXXX", nullptr);
    if (!dir)
        throw std::runtime_error("Cannot create workspace");
    root = dir;
}

Workspace::~Workspace() {
    std::error_code ec;
    fs::remove_all(root, ec);
}

fs::path Workspace::create(const std::string &name, const std::string &bytes) const {
    write_file(path(name), bytes);
    return path(name);
}

namespace {
void pump() {
    while (g_main_context_iteration(nullptr, false)) {}
}

// Only the editor publishes windows on the private accessibility bus. Wait for
// registration before dispatching events so libatspi doesn't query GTK's cache
// while the application is still setting it up.
bool registered() {
    auto request = dbus_message_new_method_call(ATSPI_DBUS_NAME_REGISTRY, ATSPI_DBUS_PATH_ROOT,
                                                ATSPI_DBUS_INTERFACE_ACCESSIBLE, "GetChildren");
    auto reply = dbus_connection_send_with_reply_and_block(atspi_get_a11y_bus(), request, 800, nullptr);
    dbus_message_unref(request);
    if (!reply)
        return false;
    DBusMessageIter children;
    bool ready = dbus_message_iter_init(reply, &children) &&
                 dbus_message_iter_get_arg_type(&children) == DBUS_TYPE_ARRAY &&
                 dbus_message_iter_get_element_count(&children) > 0;
    dbus_message_unref(reply);
    return ready;
}

using Accessible = std::shared_ptr<AtspiAccessible>;
Accessible own(AtspiAccessible *a) {
    return a ? Accessible(a, g_object_unref) : Accessible();
}

std::string name(AtspiAccessible *obj) {
    g_autofree char *s = atspi_accessible_get_name(obj, nullptr);
    return s ? s : "";
}

using Match = std::function<bool(AtspiAccessible *)>;
Accessible find(const Accessible &node, const Match &match) {
    if (!node)
        return {};
    if (match(node.get()))
        return node;
    int count = atspi_accessible_get_child_count(node.get(), nullptr);
    for (int i = 0; i < count; ++i) {
        auto child = own(atspi_accessible_get_child_at_index(node.get(), i, nullptr));
        if (auto result = find(child, match))
            return result;
    }
    return {};
}

std::string text(AtspiAccessible *obj) {
    auto iface = atspi_accessible_get_text_iface(obj);
    if (!iface)
        return {};
    g_autofree char *s = atspi_text_get_text(iface, 0, -1, nullptr);
    g_object_unref(iface);
    return s ? s : "";
}

AtspiRect bounds(AtspiAccessible *obj) {
    auto component = atspi_accessible_get_component_iface(obj);
    if (!component)
        return {};
    g_autofree AtspiRect *r = atspi_component_get_extents(component, ATSPI_COORD_TYPE_WINDOW, nullptr);
    g_object_unref(component);
    return r ? *r : AtspiRect{};
}

struct TopLevel {
    Window id;
    std::string title;
    bool dialog;
};

void stop(GPid &pid) {
    if (!pid)
        return;
    kill(pid, SIGKILL);
    while (waitpid(pid, nullptr, 0) == -1 && errno == EINTR) {}
    pid = 0;
}
} // namespace

struct App::Driver {
    Workspace profile;
    std::unique_ptr<Display, decltype(&XCloseDisplay)> display{nullptr, XCloseDisplay};
    GPid pid = 0;
    Window window = None, active = None;
    Accessible root;

    Driver() {
        if (g_strcmp0(g_getenv("SCROLLCASE_E2E_SESSION"), "1") || !g_getenv("SCROLLCASE_BIN"))
            throw std::runtime_error("Run through make check-e2e on an isolated display");
        static const bool initialized = [] {
            gtk_init();
            atspi_set_timeout(800, 3000);
            return atspi_init() == 0;
        }();
        if (!initialized)
            FAIL("Could not initialize AT-SPI");
        display.reset(XOpenDisplay(nullptr));
        int event, error, major, minor;
        if (!display || !XTestQueryExtension(display.get(), &event, &error, &major, &minor))
            FAIL("The test display must support XTest");
    }
    ~Driver() { stop(pid); }

    // An empty predicate waits for normal process termination.
    void wait(const std::string &what, const std::function<bool()> &ready = {}) {
        auto deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
        do {
            if (root)
                pump();
            int status;
            if (pid && waitpid(pid, &status, WNOHANG) == pid) {
                pid = 0;
                if (WIFSIGNALED(status))
                    FAIL("Scrollcase received signal " << WTERMSIG(status) << " while waiting for " << what);
                if (!ready && WIFEXITED(status) && WEXITSTATUS(status) == 0)
                    return;
                FAIL("Scrollcase exited with code " << WEXITSTATUS(status) << " while waiting for " << what);
            }
            if (ready && ready())
                return;
            g_usleep(15000);
        } while (g_get_monotonic_time() < deadline);
        std::string details;
        for (auto &w : windows())
            details += " [" + w.title + "]";
        find(frame(), [&](auto a) {
            auto role = atspi_accessible_get_role(a, nullptr);
            if (role == ATSPI_ROLE_TEXT || role == ATSPI_ROLE_ENTRY)
                details += " text = [" + text(a).substr(0, 250) + "]";
            if (role == ATSPI_ROLE_PUSH_BUTTON)
                details += " button = [" + name(a) + "]";
            return false;
        });
        FAIL("Timed out waiting for " << what << ". Observed:" << details);
    }

    void launch(std::initializer_list<fs::path> paths) {
        std::vector<char *> args{const_cast<char *>(g_getenv("SCROLLCASE_BIN"))};
        for (auto &p : paths)
            args.push_back(const_cast<char *>(p.c_str()));
        args.push_back(nullptr);
        g_auto(GStrv) env = g_get_environ();
        env = g_environ_setenv(env, "GTK_A11Y", "atspi", true);
        for (auto key : {"HOME", "XDG_CONFIG_HOME", "XDG_STATE_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME"}) {
            auto dir = profile.path(key);
            fs::create_directories(dir);
            env = g_environ_setenv(env, key, dir.c_str(), true);
        }
        GPid child;
        g_autoptr(GError) error = nullptr;
        if (!g_spawn_async(nullptr, args.data(), env, G_SPAWN_DO_NOT_REAP_CHILD,
                           nullptr, nullptr, &child, &error))
            FAIL(error->message);
        if (!pid) {
            pid = child;
            wait("Scrollcase accessibility registration", [&] {
                if (windows().empty() || !registered())
                    return false;
                pump();
                auto desktop = own(atspi_get_desktop(0));
                if (!desktop)
                    return false;
                for (int i = 0; i < atspi_accessible_get_child_count(desktop.get(), nullptr); ++i) {
                    auto app = own(atspi_accessible_get_child_at_index(desktop.get(), i, nullptr));
                    if (app && atspi_accessible_get_process_id(app.get(), nullptr) == unsigned(pid)) {
                        root = app;
                        return true;
                    }
                }
                return false;
            });
            return;
        }
        // A second invocation forwards its arguments to the running instance.
        int status = 0;
        try {
            wait("second launch", [&] { return waitpid(child, &status, WNOHANG) == child; });
        } catch (...) {
            stop(child);
            throw;
        }
        REQUIRE(status == 0);
    }

    std::vector<TopLevel> windows() {
        auto d = display.get();
        Window top, parent, *children = nullptr;
        unsigned count = 0;
        XQueryTree(d, DefaultRootWindow(d), &top, &parent, &children, &count);
        std::vector<TopLevel> result;
        auto atom = XInternAtom(d, "_NET_WM_NAME", False);
        for (unsigned i = 0; i < count; ++i) {
            Window id = children[i];
            XWindowAttributes attrs;
            if (!XGetWindowAttributes(d, id, &attrs) || attrs.map_state != IsViewable || attrs.override_redirect)
                continue;
            XTextProperty property{};
            if (!XGetTextProperty(d, id, &property, atom))
                continue;
            std::string title(reinterpret_cast<char *>(property.value), property.nitems);
            XFree(property.value);
            Window owner;
            bool dialog = XGetTransientForHint(d, id, &owner);
            if (dialog ? owner == window : title.find(" — Scrollcase") != std::string::npos)
                result.push_back({id, title, dialog});
        }
        XFree(children);
        return result;
    }

    void activate(Window id) {
        // Xvfb has no window manager to raise windows or transfer focus to dialogs.
        active = id;
        XRaiseWindow(display.get(), id);
        XSetInputFocus(display.get(), id, RevertToParent, CurrentTime);
        XSync(display.get(), False);
    }

    Accessible frame() {
        if (!root)
            return {};
        for (auto &w : windows()) {
            if (w.id != active)
                continue;
            for (int i = 0; i < atspi_accessible_get_child_count(root.get(), nullptr); ++i) {
                auto a = own(atspi_accessible_get_child_at_index(root.get(), i, nullptr));
                if (a && name(a.get()) == w.title)
                    return a;
            }
        }
        return {};
    }

    AtspiRect locate(AtspiRole role, const std::string &label = {}, int width = 0) {
        AtspiRect rect{};
        wait("accessible control " + label, [&] {
            auto match = find(frame(), [&](auto a) {
                return atspi_accessible_get_role(a, nullptr) == role &&
                       (label.empty() || name(a) == label);
            });
            if (!match)
                return false;
            rect = bounds(match.get());
            return rect.width > 0 && rect.height > 0 && (!width || rect.width == width);
        });
        return rect;
    }

    void click(AtspiRect r, double x, double y) {
        auto d = display.get();
        Window child;
        int rx, ry;
        auto top = frame();
        if (!top)
            FAIL("Window disappeared before click");
        auto origin = bounds(top.get());
        XTranslateCoordinates(d, active, DefaultRootWindow(d), r.x - origin.x + x * r.width,
                              r.y - origin.y + y * r.height, &rx, &ry, &child);
        XTestFakeMotionEvent(d, DefaultScreen(d), rx, ry, CurrentTime);
        XTestFakeButtonEvent(d, 1, True, CurrentTime);
        XTestFakeButtonEvent(d, 1, False, CurrentTime);
        XSync(d, False);
    }

    void key(KeySym symbol, bool ctrl, bool shift) {
        auto d = display.get();
        auto code = XKeysymToKeycode(d, symbol);
        if (!code)
            FAIL("No X11 key for symbol " << symbol);
        shift |= XkbKeycodeToKeysym(d, code, 0, 0) != symbol && XkbKeycodeToKeysym(d, code, 0, 1) == symbol;
        auto send = [&](KeyCode k, bool down) { XTestFakeKeyEvent(d, k, down, CurrentTime); };
        if (ctrl) send(XKeysymToKeycode(d, XK_Control_L), true);
        if (shift) send(XKeysymToKeycode(d, XK_Shift_L), true);
        send(code, true);
        send(code, false);
        if (shift) send(XKeysymToKeycode(d, XK_Shift_L), false);
        if (ctrl) send(XKeysymToKeycode(d, XK_Control_L), false);
        XSync(d, False);
        pump();
    }
};

App::App() : driver(std::make_unique<Driver>()) {}
App::~App() = default;

void App::open(std::initializer_list<fs::path> paths) {
    bool first = !driver->pid;
    driver->launch(paths);
    if (first)
        for (auto &p : paths)
            focus(p);
}

void App::focus(const fs::path &file) {
    auto filename = file.filename().string();
    driver->wait("window for " + filename, [&] {
        for (auto &w : driver->windows()) {
            if (w.title != filename + " — Scrollcase" && w.title != filename + " • — Scrollcase")
                continue;
            driver->window = w.id;
            driver->activate(w.id);
            return true;
        }
        return false;
    });
    driver->locate(ATSPI_ROLE_TEXT);
}

int App::window_count() {
    int count = 0;
    for (auto &w : driver->windows())
        if (!w.dialog)
            ++count;
    return count;
}

void App::expect_dialog() {
    driver->wait("dialog", [&] {
        for (auto &w : driver->windows())
            if (w.dialog) {
                driver->activate(w.id);
                return true;
            }
        return false;
    });
}

void App::expect_no_dialog() {
    driver->wait("dialog dismissal", [&] {
        for (auto &w : driver->windows())
            if (w.dialog)
                return false;
        return true;
    });
    driver->activate(driver->window);
}

void App::expect_exit() {
    driver->wait("a clean exit");
    SUCCEED();
}

void App::press(const std::string &chord) {
    auto key = chord.substr(chord.rfind('+') + 1);
    driver->key(XStringToKeysym(key.c_str()), chord.find("ctrl+") != chord.npos,
                chord.find("shift+") != chord.npos);
}

void App::type(const std::string &ascii) {
    for (unsigned char c : ascii)
        driver->key(c, false, false);
}

void App::click(const std::string &button) {
    driver->click(driver->locate(ATSPI_ROLE_PUSH_BUTTON, button), .5, .5);
}

void App::expect_button(const std::string &button) {
    driver->locate(ATSPI_ROLE_PUSH_BUTTON, button);
}

void App::expect_preview(const std::string &label, int width) {
    driver->locate(ATSPI_ROLE_IMAGE, label, width);
    SUCCEED();
}

void App::click_preview(const std::string &label, double x, double y) {
    driver->click(driver->locate(ATSPI_ROLE_IMAGE, label), x, y);
}

void App::click_prose() {
    driver->click(driver->locate(ATSPI_ROLE_TEXT), .5, .6);
}

void App::expect_text(const std::string &expected) {
    driver->wait("editor text [" + expected + "]", [&] {
        auto editor = find(driver->frame(), [](auto a) {
            return atspi_accessible_get_role(a, nullptr) == ATSPI_ROLE_TEXT;
        });
        return editor && text(editor.get()) == expected;
    });
    SUCCEED();
}

void App::paste(const std::string &value) {
    gdk_clipboard_set_text(gdk_display_get_clipboard(gdk_display_get_default()), value.c_str());
    press("ctrl+v");
}

void App::expect_clipboard(const std::string &expected) {
    auto clipboard = gdk_display_get_clipboard(gdk_display_get_default());
    driver->wait("clipboard text " + expected, [&] {
        return !gdk_clipboard_is_local(clipboard) &&
               gdk_content_formats_contain_gtype(gdk_clipboard_get_formats(clipboard), G_TYPE_STRING);
    });
    using Reply = std::promise<std::string>;
    auto reply = std::make_unique<Reply>();
    auto result = reply->get_future();
    gdk_clipboard_read_text_async(clipboard, nullptr, +[](GObject *obj, GAsyncResult *res, gpointer p) {
        std::unique_ptr<Reply> reply(static_cast<Reply *>(p));
        g_autofree char *s = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(obj), res, nullptr);
        reply->set_value(s ? s : "");
    }, reply.release());
    driver->wait("clipboard contents", [&] {
        return result.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    });
    REQUIRE(result.get() == expected);
}

void App::save(const fs::path &file, const std::string &bytes) {
    auto previous = fs::last_write_time(file);
    press("ctrl+s");
    driver->wait("Save to finish", [&] { return fs::last_write_time(file) != previous; });
    REQUIRE(read_file(file) == bytes);
}
