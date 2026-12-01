// (tests/test_export_merge.py) import_dma_buf_pieces cut out of gpu/vk/vk_memory.cpp, against stand-ins for Vulkan and
// for dma_buf_memory: what a pool made larger in export mode exports over the window, and what its sparse buffer binds
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace fixture {
template <class T> T handle(uintptr_t n) { return reinterpret_cast<T>(n); }
constexpr uint64_t MB = 1ull << 20;

// (what the fix adds outside the cut, and what the tree before it lacks: declared here for both)
struct ExportPart { uint64_t lo = 0, hi = 0; VkDeviceMemory memory = VK_NULL_HANDLE; uint64_t offset = 0; };
std::vector<ExportPart> export_reuse;
bool dmabuf_export_mode = true;
struct Pool {
    uint64_t lo = 0, hi = 0;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    std::vector<VkDeviceMemory> pieces;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceAddress address = 0;
    std::vector<ExportPart> exported;
    bool adopted = false;
};

struct Dev {
    VkDevice device{};
    VkQueue queue = handle<VkQueue>(1), sparse_queue = VK_NULL_HANDLE;
    std::mutex present_mu;
} dev;
struct Host { uint64_t guest_size() { return 1ull << 40; } } host_value;
Host* host = &host_value;
int dmabuf_failures = 0;
constexpr VkBufferUsageFlags kUsage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
void logf(const char*, ...) {}
void queue_flush_locked() {}
void vk_tl_note(const char*) {}

uintptr_t next_id = 0x1000;
uint64_t alignment = 64 * 1024, padding = 0;   // (the sparse buffer's block, and what its size rounds up past hi)
std::set<VkBuffer> buffers;
std::set<VkDeviceMemory> memories;        // (alive)
std::set<VkDeviceMemory> old_memories;    // (the old pools': never freed here)
struct Export { uint64_t lo, size, remap_hi; VkDeviceMemory memory; };
std::vector<Export> exports;              // (dma_buf_memory's calls: each one copies the window and maps it over [lo, remap_hi))
std::vector<VkSparseMemoryBind> bound;    // (what the last vkQueueBindSparse bound)
int fail_export_at = -1;                  // (the n-th dma_buf_memory refuses)
bool fail_bind = false;

VkResult vkCreateBuffer(VkDevice, const VkBufferCreateInfo* ci, const VkAllocationCallbacks*, VkBuffer* out) {
    assert(ci->flags & VK_BUFFER_CREATE_SPARSE_BINDING_BIT);
    *out = handle<VkBuffer>(next_id++);
    buffers.insert(*out);
    return VK_SUCCESS;
}
uint64_t buffer_size = 0;
void vkGetBufferMemoryRequirements(VkDevice, VkBuffer b, VkMemoryRequirements* r) {
    assert(buffers.count(b));
    r->alignment = alignment, r->size = buffer_size, r->memoryTypeBits = 1;
}
void destroy_import_buffer(VkBuffer b) { assert(buffers.erase(b) == 1); }
void vkFreeMemory(VkDevice, VkDeviceMemory m, const VkAllocationCallbacks*) {
    assert(!old_memories.count(m));   // (an old pool's memory is the new pool's or still the old one's: never freed by the import)
    assert(memories.erase(m) == 1);
}
VkDeviceMemory dma_buf_memory(uint64_t lo, uint64_t size, uint64_t remap_hi) {
    if ((int)exports.size() == fail_export_at) return VK_NULL_HANDLE;
    const VkDeviceMemory m = handle<VkDeviceMemory>(next_id++);
    memories.insert(m);
    exports.push_back({lo, size, remap_hi, m});
    return m;
}
VkResult vkCreateFence(VkDevice, const VkFenceCreateInfo*, const VkAllocationCallbacks*, VkFence* f) {
    *f = handle<VkFence>(next_id++);
    return VK_SUCCESS;
}
VkResult vkQueueBindSparse(VkQueue, uint32_t n, const VkBindSparseInfo* si, VkFence) {
    assert(n == 1 && si->bufferBindCount == 1);
    const VkSparseBufferMemoryBindInfo& bb = si->pBufferBinds[0];
    bound.assign(bb.pBinds, bb.pBinds + bb.bindCount);
    return fail_bind ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_SUCCESS;
}
VkResult vkWaitForFences(VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { return VK_SUCCESS; }
VkResult vkResetFences(VkDevice, uint32_t, const VkFence*) { return VK_SUCCESS; }

/* ACTUAL */

// (an old pool's memory, as the import that made it recorded it)
ExportPart old_part(uint64_t lo, uint64_t hi) {
    const VkDeviceMemory m = handle<VkDeviceMemory>(next_id++);
    memories.insert(m), old_memories.insert(m);
    return {lo, hi, m, 0};
}

// Every byte of the buffer bound once, each bind on the sparse blocks; no window mapped over what an old pool holds
void check_binds(uint64_t lo, const std::vector<ExportPart>& old) {
    std::vector<VkSparseMemoryBind> b = bound;
    std::sort(b.begin(), b.end(), [](auto& x, auto& y) { return x.resourceOffset < y.resourceOffset; });
    uint64_t at = 0;
    for (const auto& x : b) {
        assert(x.resourceOffset == at && x.size && x.resourceOffset % alignment == 0 && x.memoryOffset % alignment == 0);
        assert(x.size % alignment == 0 || x.resourceOffset + x.size == buffer_size);
        at += x.size;
    }
    assert(at == buffer_size);
    for (const auto& e : exports)
        for (const auto& o : old) {
            const uint64_t mapped_hi = std::min(e.lo + e.size, e.remap_hi);
            if (e.lo < o.hi && o.lo < mapped_hi) {
                std::fprintf(stderr, "the window over %#llx..%#llx, an old pool's memory, was exported again (a copy at "
                             "%#llx..%#llx): what the GPU still writes through the old pool is lost to the game\n",
                             (unsigned long long)o.lo, (unsigned long long)o.hi, (unsigned long long)e.lo,
                             (unsigned long long)mapped_hi);
                assert(!"an old pool's range exported again");
            }
        }
    for (const auto& o : old) {   // (and its memory is bound where its range is in the new buffer)
        bool found = false;
        for (const auto& x : b)
            found |= x.memory == o.memory && x.resourceOffset == o.lo - lo && x.size == o.hi - o.lo && x.memoryOffset == o.offset;
        if (!found) {
            std::fprintf(stderr, "the old pool's memory for %#llx..%#llx is not bound in the new pool's buffer\n",
                         (unsigned long long)o.lo, (unsigned long long)o.hi);
            assert(!"an old pool's memory not bound");
        }
    }
}

// The new pool owns each memory its buffer binds, once: the old ones and those it exported
void check_owners(const Pool& p) {
    std::vector<VkDeviceMemory> owned = p.pieces;
    owned.push_back(p.memory);
    std::set<VkDeviceMemory> unique(owned.begin(), owned.end());
    assert(unique.size() == owned.size());
    std::set<VkDeviceMemory> in_binds;
    for (const auto& x : bound) in_binds.insert(x.memory);
    assert(unique == in_binds);
}

// What the pool records of its memory (for the next pool made larger over it): the whole of [lo, hi), in order, each part
// on memory the pool owns
void check_exported(const Pool& p) {
    uint64_t at = p.lo;
    std::set<VkDeviceMemory> owned(p.pieces.begin(), p.pieces.end());
    owned.insert(p.memory);
    for (const auto& e : p.exported) {
        assert(e.lo == at && e.hi > e.lo && owned.count(e.memory));
        at = e.hi;
    }
    assert(at == p.hi);
}

void run(const std::string& test) {
    const uint64_t piece = 32 * MB, lo = 0x7fe0000000;
    std::vector<ExportPart> old;
    uint64_t hi = lo + 32 * MB;
    if (test == "merge-two") {   // (two 16 MB chunks taken into one 32 MB pool: the log's 0x7fe0000000..0x7fe2000000)
        old = {old_part(lo, lo + 16 * MB), old_part(lo + 16 * MB, lo + 32 * MB)};
    } else if (test == "grow") {   // (a 48 MB pool in two pieces made larger to 80 MB)
        hi = lo + 80 * MB;
        old = {old_part(lo, lo + 32 * MB), old_part(lo + 32 * MB, lo + 48 * MB)};
    } else if (test == "gap") {   // (two pools with nothing imported between them)
        hi = lo + 64 * MB;
        old = {old_part(lo, lo + 16 * MB), old_part(lo + 48 * MB, lo + 64 * MB)};
    } else if (test == "padding") {   // (the buffer's size rounds up past hi: the tail is memory of its own, no window)
        hi = lo + 48 * MB, padding = 2 * MB, alignment = 2 * MB;
        old = {old_part(lo + 16 * MB, lo + 48 * MB)};
    } else if (test == "gap-fails" || test == "bind-fails") {
        hi = lo + 64 * MB;
        old = {old_part(lo + 16 * MB, lo + 32 * MB)};
        if (test == "gap-fails") fail_export_at = 1;
        else fail_bind = true;
    } else if (test == "misaligned" || test == "none") {
        hi = lo + 64 * MB;
        if (test == "misaligned") alignment = 1 * MB, old = {old_part(lo + 16 * MB + 64 * 1024, lo + 32 * MB)};
    } else {
        assert(!"unknown case");
    }
    buffer_size = hi - lo + padding;
    export_reuse = old;
    Pool p;
    const bool ok = import_dma_buf_pieces(lo, hi, piece, p);
    if (test == "gap-fails" || test == "bind-fails") {   // (what it made is freed, the old pools' memory left alone)
        assert(!ok && buffers.empty() && !p.buffer);
        for (VkDeviceMemory m : memories) assert(old_memories.count(m));
        return;
    }
    assert(ok && p.buffer && p.lo == lo && p.hi == hi);
    if (test == "misaligned") {   // (not on the blocks: copied, as before, and the old pool keeps its memory)
        assert(!p.adopted);
        for (const auto& x : bound) assert(!old_memories.count(x.memory));
        std::vector<VkDeviceMemory> owned = p.pieces;
        owned.push_back(p.memory);
        for (VkDeviceMemory m : owned) assert(!old_memories.count(m));
        return;
    }
    check_binds(lo, old);
    check_owners(p);
    check_exported(p);
    assert(p.adopted == !old.empty());
    for (const auto& e : exports) assert(e.remap_hi == hi && e.size <= piece);   // (no window mapped past the pool)
}
}  // namespace fixture

int main(int argc, char** argv) {
    assert(argc == 2);
    fixture::run(argv[1]);
    std::printf("%s: ok\n", argv[1]);
    return 0;
}
