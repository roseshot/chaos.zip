#include "test_support.hpp"
#include "platform/security.hpp"
#include <print>
#include <cstdio>
#include <string_view>
int main(int argc, char** argv) {
    using namespace chaoszip::tests;
    try {
        const auto mitigation = chaoszip::security::harden_process();
        std::println(
            "Process mitigations: heap={}, DLL search={}, bottom-up ASLR={}, high entropy={}, System32={}, CFG={}",
            mitigation.heap_termination, mitigation.restricted_dll_search, mitigation.bottom_up_aslr,
            mitigation.high_entropy_aslr, mitigation.prefer_system32, mitigation.control_flow_guard);
        const std::string_view suite = argc > 1 ? argv[1] : "unit";
        if (suite == "unit") {
            preferences();
            paths_and_browser();
            workspace_and_tasks();
            shell_transfer();
            shell_associations();
            internationalization();
        } else if (suite == "i18n") {
            internationalization();
        } else if (suite == "associations") {
            shell_associations();
        } else if (suite == "shell") {
            shell_transfer();
        } else if (suite == "workspace") {
            workspace_and_tasks();
        } else if (suite == "preferences") {
            preferences();
        } else if (suite == "browser") {
            paths_and_browser();
        } else if (suite == "large") {
            large_files();
        } else if (suite == "roundtrip") {
            roundtrip();
        } else {
            throw std::invalid_argument("Unknown test suite");
        }
        return 0;
    } catch (const std::exception& e) {
        std::println(stderr, "{}", e.what());
        return 1;
    }
}
