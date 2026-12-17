#include "model/workspace.hpp"
#include "model/task.hpp"
#include "test_support.hpp"
#include <atomic>
#include <stdexcept>
#include <thread>
#include <Windows.h>

namespace chaoszip::tests {
void workspace_and_tasks() {
    model::Workspace tabs;
    require(tabs.count() == 1 && tabs.active_index() == 0 && tabs.active().current.empty());
    tabs.active().current = L"first.7z";
    tabs.active().query = L"query";
    tabs.active().directory = L"folder";
    tabs.active().pageStart = 10;
    tabs.active().sortColumn = 3;
    tabs.active().descending = true;
    tabs.active().contents = ArchiveIndex({Entry{L"folder/file.txt", 123}});
    require(tabs.active().contents.range(L"folder\\").size() == 1);
    tabs.append();
    require(tabs.count() == 2 && tabs.active_index() == 1 && tabs.active().contents.entries().empty());
    tabs.active().current = L"second.zip";
    require(tabs.select(0));
    require(!tabs.select(0) && !tabs.select(99));
    require(tabs.active().current == L"first.7z" && tabs.active().query == L"query" &&
            tabs.active().directory == L"folder" && tabs.active().pageStart == 10 && tabs.active().sortColumn == 3 &&
            tabs.active().descending && tabs.active().contents.entries().front().size == 123);
    require(tabs.active().contents.range(L"folder\\").size() == 1);
    tabs.append();
    require(tabs.count() == 3 && tabs.view(1).current == L"second.zip");
    tabs.close_active();
    require(tabs.count() == 2 && tabs.active().current == L"second.zip");
    require(tabs.select(0));
    // Closing the tab must release its owned nested extraction directory.
    auto temp = fs::temp_directory_path() / (L"chaoszip-workspace-" + std::to_wstring(GetCurrentProcessId()));
    require(fs::create_directory(temp));
    tabs.active().nestedTemps.push_back(std::make_unique<model::TemporaryDirectory>(temp));
    tabs.close_active();
    require(tabs.count() == 1 && tabs.active().current == L"second.zip" && !fs::exists(temp));
    tabs.close_active();
    require(tabs.count() == 1 && tabs.active().current.empty());
    require(tabs.active().contents.entries().empty() && tabs.active().contents.range(L"folder").empty());

    model::Task task;
    int result = 0;
    task.start([&] {
        result = 42;
        task.progress().completed = 42;
    });
    require(task.running());
    require(!task.join() && result == 42 && task.progress().completed == 42 && !task.running() && !task.ready());
    task.start([&] {
        while (!task.progress().cancel)
            std::this_thread::yield();
        throw std::runtime_error("cancelled");
    });
    bool duplicateRejected = false;
    try {
        task.start([] {});
    } catch (const std::logic_error&) {
        duplicateRejected = true;
    }
    require(duplicateRejected);
    task.cancel();
    auto error = task.join();
    require(error != nullptr && task.progress().cancel);
    bool caught = false;
    try {
        std::rethrow_exception(error);
    } catch (const std::runtime_error&) {
        caught = true;
    }
    require(caught);
    task.start([&] { require(!task.progress().cancel && task.progress().completed == 0); });
    require(!task.join());

    std::atomic<bool> destroyed{false};
    {
        model::Task lifetime;
        lifetime.start([&] {
            while (!lifetime.progress().cancel)
                std::this_thread::yield();
            destroyed = true;
        });
    }
    require(destroyed);
}
}
