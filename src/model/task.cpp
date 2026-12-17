#include "model/task.hpp"
#include <stdexcept>
#include <utility>
namespace chaoszip::model {
Task::~Task() {
    cancel();
    if (worker_.joinable())
        worker_.join();
}
void Task::start(Work work) {
    if (worker_.joinable())
        throw std::logic_error("Previous task has not been joined");
    progress_.reset();
    error_ = nullptr;
    done_.store(false, std::memory_order_relaxed);
    worker_ = std::jthread([this, work = std::move(work)]() mutable noexcept {
        try {
            work();
        } catch (...) {
            error_ = std::current_exception();
        }
        done_.store(true, std::memory_order_release);
    });
}
std::exception_ptr Task::join() {
    if (worker_.joinable())
        worker_.join();
    done_.store(false, std::memory_order_relaxed);
    return std::exchange(error_, std::exception_ptr{});
}
}
