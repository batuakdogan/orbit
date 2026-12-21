#pragma once
#include "broker.hpp"
#include "recovery.hpp"
#include <memory>

namespace orbit::native {
using Millis = std::chrono::milliseconds;
struct Slot {
    explicit Slot(Id identity) : id(identity) {}
    Id id;
    std::unique_ptr<Child> child;
    Session tag{};
    bool ready{}, suspected{};
    Deadline last{};
    std::optional<Deadline> probe_sent{};
    Wire wire() const {
        return child->wire(tag.attempt);
    }
    int fd() const {
        return wire().fd();
    }
};
struct Lost : std::runtime_error {
    Id worker;
    std::string_view cause;
    Deadline when = Clock::now();
    Lost(Id id, std::string_view why) : runtime_error(std::string(why)), worker(id), cause(why) {}
};

// All state lives on the controller thread. Wire calls this observer on stalled I/O.
// No observer replaces a socket while a frame is on the stack.
struct Supervisor final : Monitor {
    Supervisor(const Plan& settings, History& history, Limit overall, const std::string& path);
    const Plan& plan;
    History& log;
    Limit limit;
    std::string executable;
    Slot source{Id::a}, primary{Id::b}, alternate{Id::c};
    std::array<Slot*, 3> slots{&source, &primary, &alternate};
    Slot* active{};
    unsigned spawned{}, reaped{}, failures{}, suspicions{}, heartbeats{}, restarts{},
        restart_tries{};
    Json sessions = Json::array();
    std::optional<Deadline> injected;
    bool restore_probe{};

    void start(Slot& slot);
    void retire(Slot& slot, bool graceful);
    void shutdown();
    void request_crash(Slot& slot);
    void inject(Slot& slot);
    void pause(Slot& slot, bool restore);
    void probe(Slot& slot);
    void idle(Deadline until, bool writing = false);
    void pending(int fd, Deadline since) override;
    void progress(int fd, Type type) override;
    void disconnected(int fd) override;
    void check();
    void event(const Slot& slot, std::string_view kind, Json fields = Json::object());

  private:
    Slot& lookup(int fd);
    void observe(Slot& slot);
};
} // namespace orbit::native
