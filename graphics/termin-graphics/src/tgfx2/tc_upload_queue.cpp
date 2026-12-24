#include "tgfx2/tc_upload_queue.hpp"

namespace tgfx {
    // Export the interface from the common DLL even when Vulkan is disabled.
    ITcUploadQueue::ITcUploadQueue() = default;
    ITcUploadQueue::~ITcUploadQueue() = default;
} // namespace tgfx
