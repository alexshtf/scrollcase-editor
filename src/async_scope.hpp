#pragma once
#include <gio/gio.h>
#include <functional>
#include <memory>
#include <utility>

// GIO may deliver a completion after cancellation, including a successful result
// already queued on the main loop. Each callback retains its original token.
class AsyncScope {
    using Handler = std::function<void(GObject *, GAsyncResult *)>;
    struct Pending {
        std::shared_ptr<GCancellable> token;
        Handler done;
    };
    std::shared_ptr<GCancellable> token{g_cancellable_new(), g_object_unref};

    static void finish(GObject *object, GAsyncResult *result, gpointer data) {
        std::unique_ptr<Pending> pending(static_cast<Pending *>(data));
        if (!g_cancellable_is_cancelled(pending->token.get()))
            pending->done(object, result);
    }

  public:
    AsyncScope() = default;
    AsyncScope(const AsyncScope &) = delete;
    AsyncScope &operator=(const AsyncScope &) = delete;
    ~AsyncScope() { g_cancellable_cancel(token.get()); }

    void cancel() {
        g_cancellable_cancel(token.get());
        token.reset(g_cancellable_new(), g_object_unref);
    }

    // GIO async entry points share the last three arguments.
    template <typename Start, typename... Args>
    void run(Start start, Handler done, Args... args) const {
        start(args..., token.get(), finish, new Pending{token, std::move(done)});
    }
};
