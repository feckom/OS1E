#pragma once

// Memory actually held right now, per process that runs models.

namespace os1e {

enum ModelHost { kQwenHost, kWhisperHost, kVisionHost, kAppHost, kModelHosts };

struct HostUsage {
    bool loaded = false;
    unsigned long long ram = 0, vram = 0; // bytes: working set and dedicated GPU memory
};

struct ModelUsage {
    HostUsage host[kModelHosts];
    bool vram_known = false; // false when Windows offers no GPU counters
};

ModelUsage SampleModelUsage();

} // namespace os1e
