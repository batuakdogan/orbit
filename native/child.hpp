#pragma once

#include "wire.hpp"

#include <string>
#include <sys/types.h>

namespace orbit::native {

class Child {
  public:
    Child(const std::string& path, Id id, bool fail = false, std::uint8_t incarnation = 0);
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    ~Child();
    [[nodiscard]] pid_t pid() const {
        return pid_;
    }
    [[nodiscard]] Wire wire(std::uint8_t attempt = 1) {
        return Wire{fd_.get(), id_, &traffic_, {incarnation_, attempt}};
    }
    [[nodiscard]] const Traffic& traffic() const {
        return traffic_;
    }
    [[nodiscard]] int wait(Limit limit);
    void stop(std::chrono::milliseconds timeout = 1s);
    bool exited() noexcept {
        return reap();
    }
    void signal(int number);
    bool suspend(Limit limit);

  private:
    Child(std::array<Fd, 2> pair, const std::string& path, Id id, bool fail,
          std::uint8_t incarnation);
    bool reap() noexcept;
    bool grace(Deadline until) noexcept;

    std::uint8_t incarnation_;
    Traffic traffic_;
    Fd fd_;
    Id id_;
    pid_t pid_{};
    bool owned_{};
    int status_{};
};
} // namespace orbit::native
