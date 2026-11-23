#pragma once
#include <gtk/gtk.h>
#include <functional>
#include <utility>

// The signal may destroy its widget and release the closure during dispatch.
using Callback = std::function<void()>;
inline void on_signal(GtkWidget *object, const char *signal, Callback fn) {
    g_signal_connect_data(
        object, signal, G_CALLBACK(+[](GtkWidget *, gpointer p) {
            auto fn = *static_cast<Callback *>(p);
            fn();
        }),
        new Callback(std::move(fn)), +[](gpointer p, GClosure *) { delete static_cast<Callback *>(p); },
        G_CONNECT_DEFAULT);
}
