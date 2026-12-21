#pragma once

#include "wire.hpp"

#include <string>
#include <sys/types.h>

namespace orbit::native {

class Child {
  public:
    Child(const std::string& path, Id id, bool fail = false);
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    ~Child();
    [[nodiscard]] pid_t pid() const {
        return pid_;
    }
    [[nodiscard]] Wire wire() {
        return Wire{fd_.get(), id_, &traffic_};
    }
    [[nodiscard]] const Traffic& traffic() const {
        return traffic_;
    }
    [[nodiscard]] int wait(Limit limit);
    void stop();

  private:
    Child(std::array<Fd, 2> pair, const std::string& path, Id id, bool fail);
    bool reap() noexcept;
    bool grace(Deadline until) noexcept;

    Traffic traffic_;
    Fd fd_;
    Id id_;
    pid_t pid_{};
    bool owned_{};
    int status_{};
};
} // namespace orbit::native
