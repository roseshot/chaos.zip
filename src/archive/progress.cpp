#include "archive/archive.hpp"
#include <Windows.h>
namespace chaoszip {
void Progress::reset() noexcept {
    total = 0;
    completed = 0;
    read_bytes = 0;
    written_bytes = 0;
    metadata_warnings = 0;
    free_space = unknown_space;
    unit = ProgressUnit::unknown;
    phase = Phase::idle;
    cancel = false;
}
void Progress::begin(Phase value, ProgressUnit kind, uint64_t limit) noexcept {
    completed = 0;
    total = limit;
    unit = kind;
    phase = value;
}
SystemResources system_resources() noexcept {
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    SystemResources result{};
    if (GlobalMemoryStatusEx(&memory)) {
        result.available_memory = memory.ullAvailPhys;
        result.total_memory = memory.ullTotalPhys;
    }
    result.logical_processors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    return result;
}
}
