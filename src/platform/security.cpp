#include "platform/security.hpp"
#include <Windows.h>

namespace chaoszip::security {
Mitigations harden_process() noexcept {
    Mitigations result{};
    result.heap_termination = HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0) != FALSE;
    result.restricted_dll_search =
        SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32) != FALSE;

    // Retain any stronger mitigation that the OS or administrator has set.
    const auto process = GetCurrentProcess();
    PROCESS_MITIGATION_ASLR_POLICY aslr{};
    if (GetProcessMitigationPolicy(process, ProcessASLRPolicy, &aslr, sizeof(aslr))) {
        if (!aslr.EnableBottomUpRandomization || !aslr.EnableHighEntropy) {
            aslr.EnableBottomUpRandomization = TRUE;
            aslr.EnableHighEntropy = TRUE;
            SetProcessMitigationPolicy(ProcessASLRPolicy, &aslr, sizeof(aslr));
        }
        aslr = {};
        if (GetProcessMitigationPolicy(process, ProcessASLRPolicy, &aslr, sizeof(aslr))) {
            result.bottom_up_aslr = aslr.EnableBottomUpRandomization != 0;
            result.high_entropy_aslr = aslr.EnableHighEntropy != 0;
        }
    }
    PROCESS_MITIGATION_IMAGE_LOAD_POLICY images{};
    if (GetProcessMitigationPolicy(process, ProcessImageLoadPolicy, &images, sizeof(images))) {
        if (!images.PreferSystem32Images) {
            images.PreferSystem32Images = TRUE;
            SetProcessMitigationPolicy(ProcessImageLoadPolicy, &images, sizeof(images));
        }
        images = {};
        if (GetProcessMitigationPolicy(process, ProcessImageLoadPolicy, &images, sizeof(images)))
            result.prefer_system32 = images.PreferSystem32Images != 0;
    }
    PROCESS_MITIGATION_CONTROL_FLOW_GUARD_POLICY cfg{};
    if (GetProcessMitigationPolicy(process, ProcessControlFlowGuardPolicy, &cfg, sizeof(cfg)))
        result.control_flow_guard = cfg.EnableControlFlowGuard != 0;
    return result;
}
}
