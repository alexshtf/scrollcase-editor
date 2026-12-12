#pragma once
#include <gtk/gtk.h>
#include <functional>
#include <memory>
#include <utility>

struct UnrefObject {
    void operator()(gpointer object) const { g_object_unref(object); }
};
template <typename T>
using GObjectPtr = std::unique_ptr<T, UnrefObject>;

inline GtkWidget *icon_button(const char *name, const char *tip) {
    auto button = gtk_button_new_from_icon_name(name);
    gtk_widget_set_tooltip_text(button, tip);
    gtk_widget_add_css_class(button, "flat");
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, tip, -1);
    return button;
}

// For signals whose result and arguments are unused. Copy the callback before
// dispatch, since it may destroy the object that owns the closure.
using Callback = std::function<void()>;
template <typename... Args, typename Object>
void on_signal(Object *object, const char *signal, Callback fn) {
    auto invoke = +[](Object *, Args..., gpointer data) {
        auto callback = *static_cast<Callback *>(data);
        callback();
    };
    g_signal_connect_data(
        object, signal, G_CALLBACK(invoke),
        new Callback(std::move(fn)), +[](gpointer p, GClosure *) { delete static_cast<Callback *>(p); },
        G_CONNECT_DEFAULT);
}
