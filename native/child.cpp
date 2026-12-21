#include "child.hpp"

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>

#ifdef __APPLE__
#include <crt_externs.h>
#else
extern char** environ;
#endif

namespace orbit::native {
namespace {
void check(int error) {
    if (error != 0)
        throw std::system_error(error, std::generic_category(), "spawn worker");
}

struct Actions {
    posix_spawn_file_actions_t value{};
    Actions() {
        check(posix_spawn_file_actions_init(&value));
    }
    ~Actions() {
        posix_spawn_file_actions_destroy(&value);
    }
    Actions(const Actions&) = delete;
    Actions& operator=(const Actions&) = delete;
};
struct Attributes {
    posix_spawnattr_t value{};
    Attributes() {
        check(posix_spawnattr_init(&value));
    }
    ~Attributes() {
        posix_spawnattr_destroy(&value);
    }
    Attributes(const Attributes&) = delete;
    Attributes& operator=(const Attributes&) = delete;
};
} // namespace

Child::Child(const std::string& path, Id id, bool fail, std::uint8_t incarnation)
    : Child(sockets(), path, id, fail, incarnation) {}

Child::Child(std::array<Fd, 2> pair, const std::string& path, Id id, bool fail,
             std::uint8_t incarnation)
    : incarnation_(incarnation), fd_(std::move(pair[0])), id_(id) {
    Actions actions;
    Attributes attributes;
    // Keep the source descriptor above the remapped descriptors even if stdin was closed.
    const Fd source{fcntl(pair[1].get(), F_DUPFD_CLOEXEC, worker_socket + 1)};
    if (source.get() < 0)
        throw std::system_error(errno, std::generic_category(), "duplicate worker endpoint");
    check(posix_spawn_file_actions_addopen(&actions.value, STDIN_FILENO, "/dev/null", O_RDONLY, 0));
    check(
        posix_spawn_file_actions_addopen(&actions.value, STDOUT_FILENO, "/dev/null", O_WRONLY, 0));
    check(posix_spawn_file_actions_adddup2(&actions.value, source.get(), worker_socket));
    sigset_t mask;
    sigemptyset(&mask);
    check(posix_spawnattr_setsigmask(&attributes.value, &mask));
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    check(posix_spawnattr_setsigdefault(&attributes.value, &mask));
    constexpr short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
#ifdef __APPLE__
    check(posix_spawnattr_setflags(
        &attributes.value,
        static_cast<short>(static_cast<unsigned>(flags) | POSIX_SPAWN_CLOEXEC_DEFAULT)));
    if (fcntl(STDERR_FILENO, F_GETFD) != 0)
        check(posix_spawn_file_actions_addopen(&actions.value, STDERR_FILENO, "/dev/null", O_WRONLY,
                                               0));
    else
        check(posix_spawn_file_actions_addinherit_np(&actions.value, STDERR_FILENO));
    auto env = *_NSGetEnviron();
#else
    check(posix_spawnattr_setflags(&attributes.value, flags));
    check(posix_spawn_file_actions_addclosefrom_np(&actions.value, worker_socket + 1));
    auto env = environ;
#endif
    std::string executable = path;
    std::string role = id == Id::a ? "A" : id == Id::c ? "C" : (fail ? "B-exit" : "B");
    auto session = std::to_string(incarnation);
    char* argv[]{executable.data(), role.data(), incarnation ? session.data() : nullptr, nullptr};
    check(posix_spawn(&pid_, path.c_str(), &actions.value, &attributes.value, argv, env));
    owned_ = true;
}

bool Child::reap() noexcept {
    if (!owned_)
        return true;
    const auto result = ::waitpid(pid_, &status_, WNOHANG);
    if (result == pid_)
        owned_ = false;
    if (result < 0 && errno == ECHILD) {
        owned_ = false;
        status_ = -1;
    }
    return !owned_;
}

int Child::wait(Limit limit) {
    while (!reap()) {
        limit.check();
        ::poll(nullptr, 0, 5);
    }
    if (status_ == -1)
        throw std::runtime_error("lost worker wait status");
    return WIFEXITED(status_) ? WEXITSTATUS(status_) : -WTERMSIG(status_);
}

void Child::signal(int number) {
    if (!reap() && ::kill(pid_, number) < 0 && errno != ESRCH)
        throw std::system_error(errno, std::generic_category(), "signal worker");
}

bool Child::suspend(Limit limit) {
    signal(SIGSTOP);
    // Confirm suspension before sending a probe. Otherwise a fast peer can
    // return a pong before the stop signal has taken effect.
    while (owned_) {
        limit.check();
        const auto rc = ::waitpid(pid_, &status_, WNOHANG | WUNTRACED);
        if (rc == pid_) {
            if (WIFSTOPPED(status_))
                return true;
            owned_ = false;
        } else if (rc < 0 && errno != EINTR) {
            if (errno == ECHILD) {
                owned_ = false;
                status_ = -1;
            } else
                throw std::system_error(errno, std::generic_category(), "observe suspension");
        } else
            ::poll(nullptr, 0, 1);
    }
    return false;
}

void Child::stop(std::chrono::milliseconds timeout) {
    const Limit limit{Clock::now() + timeout};
    wire().send({Type::stop}, limit);
    (void)wire().expect(Type::stopped, limit);
    if (wait(limit) != 0)
        throw std::runtime_error("abnormal shutdown");
    fd_.close();
}

bool Child::grace(Deadline until) noexcept {
    while (!reap()) {
        if (Clock::now() >= until)
            return false;
        ::poll(nullptr, 0, 5);
    }
    return true;
}

Child::~Child() {
    // EOF releases blocked readers even during partial startup. Never signal a reaped PID.
    fd_.close();
    if (grace(Clock::now() + 1s))
        return;
    ::kill(pid_, SIGTERM);
    if (grace(Clock::now() + 250ms))
        return;
    ::kill(pid_, SIGKILL);
    while (::waitpid(pid_, &status_, 0) < 0 && errno == EINTR) {
    }
}
} // namespace orbit::native
