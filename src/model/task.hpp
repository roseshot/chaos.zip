#pragma once
#include "archive/archive.hpp"
#include <exception>
#include <functional>
#include <thread>

namespace chaoszip::model {
// Owner thread starts and joins; worker publishes completion with release/acquire
// ordering. Only atomic Progress may be observed before join.
class Task {
public:
    using Work = std::move_only_function<void()>;
    Task() = default;
    ~Task();
    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;
    void start(Work);
    [[nodiscard]] bool running() const noexcept {
        return worker_.joinable();
    }
    [[nodiscard]] bool ready() const noexcept {
        return done_.load(std::memory_order_acquire);
    }
    [[nodiscard]] Progress& progress() noexcept {
        return progress_;
    }
    [[nodiscard]] const Progress& progress() const noexcept {
        return progress_;
    }
    void cancel() noexcept {
        progress_.cancel = true;
    }
    [[nodiscard]] std::exception_ptr join();

private:
    Progress progress_;
    std::exception_ptr error_;
    std::atomic<bool> done_{false};
    std::jthread worker_;
};
}
