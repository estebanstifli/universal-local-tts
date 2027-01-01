#include "utts/core/inference/engine.h"

#include <algorithm>

namespace utts {

namespace {

// Among the devices of one backend, or of all of them when `backend` is empty: the card with
// memory of its own that has the most. Where the engine does not say how much, the first one.
const EngineDevice * largest_card(const std::vector<EngineDevice> & devices, const std::string & backend) {
    const EngineDevice * best = nullptr;
    for (const EngineDevice & device : devices) {
        if (device.kind != "gpu") continue;
        if (!backend.empty() && device.backend != backend) continue;
        if (!best || device.memory_bytes > best->memory_bytes) best = &device;
    }
    return best;
}

}  // namespace

EngineTarget choose_target(const std::string & backend, int device, const std::vector<EngineDevice> & devices) {
    EngineTarget target;
    target.backend = backend.empty() ? "cpu" : backend;
    target.device = std::max(device, 0);
    if (target.backend == "cpu") {
        target.device = 0;
        return target;
    }
    if (target.backend == "best") {
        // An engine that lists nothing settles it by itself, as it always did.
        if (devices.empty()) return target;
        const EngineDevice * const card = largest_card(devices, {});
        if (!card) return EngineTarget{};
        target.backend = card->backend;
        target.device = card->index;
        return target;
    }
    if (device >= 0) return target;
    if (const EngineDevice * const card = largest_card(devices, target.backend)) {
        target.device = card->index;
        return target;
    }
    // No card with memory of its own: the first device the backend has, which is then the
    // graphics of the processor. It was asked for by name.
    for (const EngineDevice & candidate : devices) {
        if (candidate.backend == target.backend) {
            target.device = candidate.index;
            break;
        }
    }
    return target;
}

}  // namespace utts
