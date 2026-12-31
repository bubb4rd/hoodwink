#include "hoodwink/d3d12_phone_probe.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#endif

namespace hoodwink {

#ifdef _WIN32

namespace {

// Verified against Windows SDK 10.0.26100.0 d3d12.h:
//   ID3D12GraphicsCommandList::ResourceBarrier = slot 26
//   ID3D12GraphicsCommandList7::Barrier        = slot 80
constexpr size_t kSlotResourceBarrier = 26u;
constexpr size_t kSlotEnhancedBarrier = 80u;
constexpr size_t kMaxTrackedSlots = 4096u;
constexpr size_t kAbsJmpBytes = 14u;
constexpr size_t kMaxStolenBytes = 32u;
constexpr size_t kUploadRingCount = 4u;
constexpr size_t kCpuFrameBytes =
    static_cast<size_t>(D3D12PhoneProbe::kPhoneWidth) *
    static_cast<size_t>(D3D12PhoneProbe::kPhoneHeight) * 4u;

constexpr GUID kGuidDebugNameA = {
    0x429b8c22u, 0x9188u, 0x4b0cu, {0x87u, 0x42u, 0xacu, 0xb0u, 0xbfu, 0x85u, 0xc2u, 0x00u}};
constexpr GUID kGuidDebugNameW = {
    0x4cca5fd8u, 0x921fu, 0x42c8u, {0x85u, 0x66u, 0x70u, 0xcau, 0xf2u, 0xa9u, 0xb7u, 0x41u}};

using FnResourceBarrier = void(STDMETHODCALLTYPE*)(
    ID3D12GraphicsCommandList*, UINT, const D3D12_RESOURCE_BARRIER*);
using FnEnhancedBarrier = void(STDMETHODCALLTYPE*)(
    ID3D12GraphicsCommandList7*, UINT32, const D3D12_BARRIER_GROUP*);

struct InlineDetour {
    uint8_t* target = nullptr;
    uint8_t* trampoline = nullptr;
    size_t steal_len = 0;
    std::array<uint8_t, kMaxStolenBytes> orig_bytes{};
    bool active = false;
};

struct TrackedResourceSlot {
    std::atomic<uintptr_t> ptr{0};
    std::atomic<bool> ready{false};

    uint64_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
    uint32_t flags = 0;
    uint16_t mip_levels = 0;
    uint16_t sample_count = 1;
    uint8_t interesting = 0;
    uint8_t heap_type = 0;
    char debug_name[64]{};

    std::atomic<uint64_t> hits_closed{0};
    std::atomic<uint64_t> hits_open{0};
    std::atomic<uint32_t> barrier_kinds{0};
    std::atomic<uint32_t> legacy_before_mask{0};
    std::atomic<uint32_t> legacy_after_mask{0};
    std::atomic<uint32_t> enh_layout_before_last{0};
    std::atomic<uint32_t> enh_layout_after_last{0};
    std::atomic<uint32_t> enh_rt_transitions{0};
};

struct UploadRingState {
    std::mutex mutex;
    ID3D12Device* device = nullptr; // non-owning identity check; upload resources hold device alive
    DXGI_FORMAT configured_format = DXGI_FORMAT_UNKNOWN;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    uint64_t total_bytes = 0u;
    std::array<ID3D12Resource*, kUploadRingCount> buffers{};
    std::array<uint8_t*, kUploadRingCount> mapped{};
    uint32_t active_ring_idx = 0u;
    uint64_t last_uploaded_seq = 0u;
    bool ready = false;
    bool has_uploaded_frame = false;

    void release_all_locked() noexcept
    {
        for (size_t i = 0; i < kUploadRingCount; ++i) {
            if (buffers[i]) {
                if (mapped[i]) {
                    buffers[i]->Unmap(0u, nullptr);
                    mapped[i] = nullptr;
                }
                buffers[i]->Release();
                buffers[i] = nullptr;
            }
        }
        device = nullptr;
        configured_format = DXGI_FORMAT_UNKNOWN;
        footprint = D3D12_PLACED_SUBRESOURCE_FOOTPRINT{};
        total_bytes = 0u;
        active_ring_idx = 0u;
        last_uploaded_seq = 0u;
        ready = false;
        has_uploaded_frame = false;
    }
};

struct ProbeGlobals {
    std::atomic<bool> active{false};
    std::atomic<bool> probe_logging{false};
    std::atomic<bool> phone_open{false};
    std::atomic<bool> inject_active{false};
    std::atomic<int32_t> in_flight{0};
    std::atomic<uint64_t> total_legacy_calls{0};
    std::atomic<uint64_t> total_enhanced_calls{0};
    std::atomic<uint64_t> table_overflows{0};
    std::atomic<uint64_t> last_phone_rt_seen_ms{0};
    std::atomic<uint64_t> injected_frames{0};

    // Wait-free triple-buffered 512x1024 RGBA8 CPU staging
    std::array<std::vector<uint8_t>, 3> cpu_frames;
    std::atomic<int32_t> cpu_published_slot{-1};
    std::atomic<int32_t> cpu_reading_slot{-1};
    std::atomic<uint64_t> cpu_frame_seq{0};

    UploadRingState upload;

    InlineDetour legacy_detour{};
    InlineDetour enhanced_detour{};
    std::atomic<void*> orig_resource_barrier{nullptr};
    std::atomic<void*> orig_enhanced_barrier{nullptr};
    std::string legacy_module_info;
    std::string enhanced_module_info;

    std::array<TrackedResourceSlot, kMaxTrackedSlots> slots{};
};

ProbeGlobals g_probe;

struct HookCallGuard {
    bool entered = false;

    HookCallGuard() noexcept
    {
        if (!g_probe.active.load(std::memory_order_acquire))
            return;
        g_probe.in_flight.fetch_add(1, std::memory_order_acq_rel);
        if (!g_probe.active.load(std::memory_order_acquire)) {
            g_probe.in_flight.fetch_sub(1, std::memory_order_acq_rel);
            return;
        }
        entered = true;
    }

    ~HookCallGuard() noexcept
    {
        if (entered) {
            g_probe.in_flight.fetch_sub(1, std::memory_order_acq_rel);
        }
    }
};

std::string describe_code_address(void* addr)
{
    if (!addr)
        return "null";
    HMODULE hm = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(addr), &hm) ||
        !hm) {
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "0x%p", addr);
        return buf;
    }
    wchar_t wpath[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(hm, wpath, MAX_PATH);
    std::string mod = "unknown";
    if (n > 0) {
        mod = std::filesystem::path(wpath).filename().string();
    }
    const auto rva = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(hm);
    char out[128]{};
    std::snprintf(out, sizeof(out), "%s+0x%llX", mod.c_str(), static_cast<unsigned long long>(rva));
    return out;
}

bool is_executable_code_ptr(void* p) noexcept
{
    if (!p)
        return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(p, &mbi, sizeof(mbi)) == 0)
        return false;
    if (mbi.State != MEM_COMMIT)
        return false;
    const DWORD exec_mask =
        PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return (mbi.Protect & exec_mask) != 0 && (mbi.Protect & PAGE_GUARD) == 0;
}

size_t compute_safe_prologue_steal_len(const uint8_t* code, size_t min_bytes) noexcept
{
    if (!code)
        return 0;
    size_t off = 0;
    while (off < min_bytes && off < kMaxStolenBytes) {
        const uint8_t b0 = code[off];
        const uint8_t b1 = code[off + 1];
        const uint8_t b2 = code[off + 2];

        if ((b0 >= 0x50u && b0 <= 0x57u) || b0 == 0x90u) {
            off += 1u;
            continue;
        }
        if ((b0 == 0x41u || b0 == 0x40u) && (b1 >= 0x50u && b1 <= 0x57u)) {
            off += 2u;
            continue;
        }
        if ((b0 == 0x48u || b0 == 0x4Cu || b0 == 0x44u) && b1 == 0x89u) {
            const uint8_t mod = (b2 >> 6) & 3u;
            const uint8_t rm = b2 & 7u;
            if (mod == 3u) {
                off += 3u;
                continue;
            }
            if (rm == 4u && code[off + 3] == 0x24u) {
                if (mod == 0u) { off += 4u; continue; }
                if (mod == 1u) { off += 5u; continue; }
                if (mod == 2u) { off += 8u; continue; }
            }
            return 0u;
        }
        if ((b0 >= 0x40u && b0 <= 0x4Fu) && b1 == 0x8Bu && ((b2 >> 6) == 3u)) {
            off += 3u;
            continue;
        }
        if (b0 == 0x48u && b1 == 0x83u && b2 == 0xECu) {
            off += 4u;
            continue;
        }
        if (b0 == 0x48u && b1 == 0x81u && b2 == 0xECu) {
            off += 7u;
            continue;
        }
        if ((b0 == 0x48u || b0 == 0x4Cu) && b1 == 0x8Du) {
            const uint8_t mod = (b2 >> 6) & 3u;
            const uint8_t rm = b2 & 7u;
            if (rm == 4u && code[off + 3] == 0x24u) {
                if (mod == 1u) { off += 5u; continue; }
                if (mod == 2u) { off += 8u; continue; }
            }
            return 0u;
        }
        return 0u;
    }
    return (off >= min_bytes && off <= kMaxStolenBytes) ? off : 0u;
}

void write_abs_jmp(uint8_t* dst, void* target_addr) noexcept
{
    dst[0] = 0xFFu;
    dst[1] = 0x25u;
    dst[2] = 0x00u;
    dst[3] = 0x00u;
    dst[4] = 0x00u;
    dst[5] = 0x00u;
    const uint64_t addr = reinterpret_cast<uintptr_t>(target_addr);
    std::memcpy(dst + 6, &addr, sizeof(addr));
}

bool apply_patch_with_thread_freeze(uint8_t* target, const uint8_t* new_bytes, size_t len) noexcept
{
    if (!target || !new_bytes || len == 0u || len > kMaxStolenBytes)
        return false;

    const DWORD pid = GetCurrentProcessId();
    const DWORD self_tid = GetCurrentThreadId();
    std::vector<HANDLE> suspended;
    suspended.reserve(128u);

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        THREADENTRY32 te{};
        te.dwSize = sizeof(te);
        if (Thread32First(snap, &te)) {
            do {
                if (te.th32OwnerProcessID == pid && te.th32ThreadID != self_tid) {
                    HANDLE ht = OpenThread(
                        THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, te.th32ThreadID);
                    if (ht) {
                        suspended.push_back(ht);
                    }
                }
            } while (Thread32Next(snap, &te));
        }
        CloseHandle(snap);
    }

    std::vector<HANDLE> actually_suspended;
    actually_suspended.reserve(suspended.size());
    for (HANDLE ht : suspended) {
        if (SuspendThread(ht) != static_cast<DWORD>(-1)) {
            actually_suspended.push_back(ht);
        }
    }

    const uintptr_t lo = reinterpret_cast<uintptr_t>(target);
    const uintptr_t hi = lo + len;
    bool rip_collision = false;
    for (HANDLE ht : actually_suspended) {
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(ht, &ctx)) {
            if (ctx.Rip >= lo && ctx.Rip < hi) {
                rip_collision = true;
                break;
            }
        }
    }

    bool patched = false;
    if (!rip_collision) {
        DWORD old_prot = 0;
        if (VirtualProtect(target, len, PAGE_EXECUTE_READWRITE, &old_prot)) {
            std::memcpy(target, new_bytes, len);
            FlushInstructionCache(GetCurrentProcess(), target, len);
            DWORD dummy = 0;
            (void)VirtualProtect(target, len, old_prot, &dummy);
            patched = true;
        }
    }

    for (HANDLE ht : actually_suspended) {
        (void)ResumeThread(ht);
    }
    for (HANDLE ht : suspended) {
        CloseHandle(ht);
    }
    return patched;
}

bool install_inline_detour(InlineDetour& d, void* target_fn, void* hook_fn,
                           std::atomic<void*>& out_trampoline) noexcept
{
    if (!target_fn || !hook_fn || !is_executable_code_ptr(target_fn))
        return false;

    auto* target = reinterpret_cast<uint8_t*>(target_fn);
    const size_t steal = compute_safe_prologue_steal_len(target, kAbsJmpBytes);
    if (steal < kAbsJmpBytes || steal > kMaxStolenBytes)
        return false;

    auto* tramp = reinterpret_cast<uint8_t*>(
        VirtualAlloc(nullptr, 64u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramp)
        return false;

    std::memcpy(d.orig_bytes.data(), target, steal);
    std::memcpy(tramp, target, steal);
    write_abs_jmp(tramp + steal, target + steal);
    FlushInstructionCache(GetCurrentProcess(), tramp, steal + kAbsJmpBytes);

    out_trampoline.store(tramp, std::memory_order_release);

    std::array<uint8_t, kMaxStolenBytes> patch{};
    patch.fill(0x90u);
    write_abs_jmp(patch.data(), hook_fn);

    bool ok = false;
    for (int attempt = 0; attempt < 6 && !ok; ++attempt) {
        ok = apply_patch_with_thread_freeze(target, patch.data(), steal);
        if (!ok) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    if (!ok) {
        out_trampoline.store(nullptr, std::memory_order_release);
        VirtualFree(tramp, 0, MEM_RELEASE);
        return false;
    }

    d.target = target;
    d.trampoline = tramp;
    d.steal_len = steal;
    d.active = true;
    return true;
}

void remove_inline_detour(InlineDetour& d) noexcept
{
    if (!d.active || !d.target)
        return;
    for (int attempt = 0; attempt < 6; ++attempt) {
        if (apply_patch_with_thread_freeze(d.target, d.orig_bytes.data(), d.steal_len))
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    d.active = false;
}

// Verified 1-of-1 GTA VI 1.0.2.1 held-phone glass Render Target fingerprint!
bool is_phone_glass_rt(const D3D12_RESOURCE_DESC& d) noexcept
{
    if (d.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D)
        return false;
    if (d.Width != D3D12PhoneProbe::kPhoneWidth || d.Height != D3D12PhoneProbe::kPhoneHeight)
        return false;
    if ((d.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) == 0)
        return false;
    if (d.MipLevels != 1u || d.SampleDesc.Count != 1u)
        return false;
    return d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
           d.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
           d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ||
           d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
           d.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
           d.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS;
}

DXGI_FORMAT concrete_copy_format(DXGI_FORMAT fmt) noexcept
{
    if (fmt == DXGI_FORMAT_R8G8B8A8_TYPELESS)
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    if (fmt == DXGI_FORMAT_B8G8R8A8_TYPELESS)
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    return fmt;
}

bool is_bgra_format(DXGI_FORMAT fmt) noexcept
{
    return fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
           fmt == DXGI_FORMAT_B8G8R8A8_UNORM ||
           fmt == DXGI_FORMAT_B8G8R8A8_TYPELESS;
}

// Ensures the 4-deep upload ring is ready for `phone_rt`'s device and format, copies
// any newly rasterized 512x1024 frame into the next upload slot, and returns the
// upload resource + footprint to copy from.
bool prepare_upload_buffer(ID3D12Resource* phone_rt,
                           const D3D12_RESOURCE_DESC& rt_desc,
                           ID3D12Resource*& out_upload_res,
                           D3D12_PLACED_SUBRESOURCE_FOOTPRINT& out_footprint) noexcept
{
    if (!phone_rt)
        return false;

    const uint64_t seq = g_probe.cpu_frame_seq.load(std::memory_order_acquire);
    if (seq == 0u)
        return false;

    ID3D12Device* cur_dev = nullptr;
    if (FAILED(phone_rt->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&cur_dev))) ||
        !cur_dev) {
        return false;
    }

    const DXGI_FORMAT copy_fmt = concrete_copy_format(rt_desc.Format);
    std::lock_guard<std::mutex> lock(g_probe.upload.mutex);

    if (!g_probe.upload.ready ||
        g_probe.upload.device != cur_dev ||
        g_probe.upload.configured_format != copy_fmt) {
        g_probe.upload.release_all_locked();

        D3D12_RESOURCE_DESC fp_desc = rt_desc;
        fp_desc.Format = copy_fmt;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
        UINT num_rows = 0u;
        UINT64 row_bytes = 0u;
        UINT64 total_bytes = 0u;
        cur_dev->GetCopyableFootprints(&fp_desc, 0u, 1u, 0u, &fp, &num_rows, &row_bytes, &total_bytes);

        if (total_bytes == 0u || fp.Footprint.RowPitch < D3D12PhoneProbe::kPhoneWidth * 4u) {
            cur_dev->Release();
            return false;
        }

        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC buf_desc{};
        buf_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buf_desc.Width = total_bytes;
        buf_desc.Height = 1u;
        buf_desc.DepthOrArraySize = 1u;
        buf_desc.MipLevels = 1u;
        buf_desc.Format = DXGI_FORMAT_UNKNOWN;
        buf_desc.SampleDesc.Count = 1u;
        buf_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        bool all_ok = true;
        for (size_t i = 0; i < kUploadRingCount; ++i) {
            ID3D12Resource* res = nullptr;
            if (FAILED(cur_dev->CreateCommittedResource(
                    &hp, D3D12_HEAP_FLAG_NONE, &buf_desc,
                    D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                    __uuidof(ID3D12Resource), reinterpret_cast<void**>(&res))) ||
                !res) {
                all_ok = false;
                break;
            }
            void* mapped_ptr = nullptr;
            const D3D12_RANGE empty_read{0u, 0u};
            if (FAILED(res->Map(0u, &empty_read, &mapped_ptr)) || !mapped_ptr) {
                res->Release();
                all_ok = false;
                break;
            }
            g_probe.upload.buffers[i] = res;
            g_probe.upload.mapped[i] = static_cast<uint8_t*>(mapped_ptr);
        }

        if (!all_ok) {
            g_probe.upload.release_all_locked();
            cur_dev->Release();
            return false;
        }

        g_probe.upload.device = cur_dev;
        g_probe.upload.configured_format = copy_fmt;
        g_probe.upload.footprint = fp;
        g_probe.upload.total_bytes = total_bytes;
        g_probe.upload.ready = true;
        g_probe.upload.has_uploaded_frame = false;
        g_probe.upload.last_uploaded_seq = 0u;
    }

    cur_dev->Release();

    // Only touch CPU->Upload memcpy when a newer D2D frame has arrived!
    if (!g_probe.upload.has_uploaded_frame || seq != g_probe.upload.last_uploaded_seq) {
        // Wait-free triple-buffer handoff from producer
        int32_t slot = g_probe.cpu_published_slot.load(std::memory_order_acquire);
        if (slot < 0 || slot >= 3)
            return false;
        g_probe.cpu_reading_slot.store(slot, std::memory_order_seq_cst);
        const int32_t recheck = g_probe.cpu_published_slot.load(std::memory_order_acquire);
        if (recheck != slot && recheck >= 0 && recheck < 3) {
            slot = recheck;
            g_probe.cpu_reading_slot.store(slot, std::memory_order_seq_cst);
        }

        const auto& src_buf = g_probe.cpu_frames[static_cast<size_t>(slot)];
        if (src_buf.size() == kCpuFrameBytes) {
            const uint32_t next_idx = g_probe.upload.has_uploaded_frame
                                          ? ((g_probe.upload.active_ring_idx + 1u) % kUploadRingCount)
                                          : 0u;
            uint8_t* dst_base = g_probe.upload.mapped[next_idx];
            const uint32_t dst_pitch = g_probe.upload.footprint.Footprint.RowPitch;
            const uint32_t src_pitch = D3D12PhoneProbe::kPhoneWidth * 4u;
            const bool swap_rb = is_bgra_format(copy_fmt);

            if (!swap_rb && dst_pitch == src_pitch) {
                std::memcpy(dst_base, src_buf.data(), kCpuFrameBytes);
            } else {
                for (uint32_t y = 0; y < D3D12PhoneProbe::kPhoneHeight; ++y) {
                    const uint8_t* srow = src_buf.data() + static_cast<size_t>(y) * src_pitch;
                    uint8_t* drow = dst_base + static_cast<size_t>(y) * dst_pitch;
                    if (!swap_rb) {
                        std::memcpy(drow, srow, src_pitch);
                    } else {
                        const auto* s32 = reinterpret_cast<const uint32_t*>(srow);
                        auto* d32 = reinterpret_cast<uint32_t*>(drow);
                        for (uint32_t x = 0; x < D3D12PhoneProbe::kPhoneWidth; ++x) {
                            const uint32_t px = s32[x];
                            d32[x] = (px & 0xFF00FF00u) |
                                     ((px & 0x00FF0000u) >> 16u) |
                                     ((px & 0x000000FFu) << 16u);
                        }
                    }
                }
            }
            g_probe.upload.active_ring_idx = next_idx;
            g_probe.upload.last_uploaded_seq = seq;
            g_probe.upload.has_uploaded_frame = true;
        }
        g_probe.cpu_reading_slot.store(-1, std::memory_order_release);
    }

    if (!g_probe.upload.has_uploaded_frame)
        return false;

    out_upload_res = g_probe.upload.buffers[g_probe.upload.active_ring_idx];
    out_footprint = g_probe.upload.footprint;
    return out_upload_res != nullptr;
}

size_t hash_ptr(uintptr_t p) noexcept
{
    p ^= (p >> 16);
    p *= 0x45d9f3bu;
    p ^= (p >> 16);
    return static_cast<size_t>(p) & (kMaxTrackedSlots - 1u);
}

void read_resource_debug_name(ID3D12Resource* res, char out[64]) noexcept
{
    out[0] = '\0';
    if (!res)
        return;
    UINT sz = 63u;
    if (SUCCEEDED(res->GetPrivateData(kGuidDebugNameA, &sz, out)) && sz > 0u) {
        out[std::min<UINT>(sz, 63u)] = '\0';
        return;
    }
    wchar_t wbuf[64]{};
    UINT wsz = sizeof(wbuf) - sizeof(wchar_t);
    if (SUCCEEDED(res->GetPrivateData(kGuidDebugNameW, &wsz, wbuf)) && wsz >= sizeof(wchar_t)) {
        const size_t chars = std::min<size_t>(wsz / sizeof(wchar_t), 63u);
        for (size_t i = 0; i < chars && wbuf[i] != L'\0'; ++i) {
            const wchar_t wc = wbuf[i];
            out[i] = (wc >= 32 && wc < 127) ? static_cast<char>(wc) : '?';
            out[i + 1] = '\0';
        }
    }
}

bool is_candidate_surface(const D3D12_RESOURCE_DESC& desc) noexcept
{
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D)
        return false;
    if ((desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) != 0)
        return true;
    const uint32_t fmt = static_cast<uint32_t>(desc.Format);
    const bool uncompressed = (fmt <= 91u && (fmt < 70u || fmt > 84u));
    return desc.MipLevels == 1u && uncompressed && desc.Height > desc.Width &&
           desc.Width >= 256u && desc.Width <= 1280u &&
           desc.Height >= 400u && desc.Height <= 2560u;
}

TrackedResourceSlot* lookup_or_register_resource(ID3D12Resource* res,
                                                 const D3D12_RESOURCE_DESC& desc) noexcept
{
    if (!res || !is_candidate_surface(desc))
        return nullptr;

    const uintptr_t key = reinterpret_cast<uintptr_t>(res);
    const size_t start = hash_ptr(key);

    for (size_t probe = 0; probe < 64u; ++probe) {
        auto& slot = g_probe.slots[(start + probe) & (kMaxTrackedSlots - 1u)];
        uintptr_t cur = slot.ptr.load(std::memory_order_acquire);
        if (cur == key) {
            return slot.ready.load(std::memory_order_acquire) ? &slot : nullptr;
        }
        if (cur == 0u) {
            uintptr_t expected = 0u;
            if (slot.ptr.compare_exchange_strong(expected, key, std::memory_order_acq_rel)) {
                slot.width = desc.Width;
                slot.height = desc.Height;
                slot.format = static_cast<uint32_t>(desc.Format);
                slot.flags = static_cast<uint32_t>(desc.Flags);
                slot.mip_levels = desc.MipLevels;
                slot.sample_count = static_cast<uint16_t>(desc.SampleDesc.Count);
                slot.interesting = 1u;

                read_resource_debug_name(res, slot.debug_name);
                D3D12_HEAP_PROPERTIES hp{};
                D3D12_HEAP_FLAGS hf = D3D12_HEAP_FLAG_NONE;
                if (SUCCEEDED(res->GetHeapProperties(&hp, &hf))) {
                    slot.heap_type = static_cast<uint8_t>(hp.Type);
                }
                slot.ready.store(true, std::memory_order_release);
                return &slot;
            }
            if (expected == key) {
                return slot.ready.load(std::memory_order_acquire) ? &slot : nullptr;
            }
        }
    }
    g_probe.table_overflows.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
}

void STDMETHODCALLTYPE hooked_resource_barrier(
    ID3D12GraphicsCommandList* self,
    UINT num_barriers,
    const D3D12_RESOURCE_BARRIER* barriers)
{
    auto orig = reinterpret_cast<FnResourceBarrier>(
        g_probe.orig_resource_barrier.load(std::memory_order_acquire));
    {
        HookCallGuard guard;
        if (guard.entered && g_probe.probe_logging.load(std::memory_order_relaxed) &&
            barriers && num_barriers > 0u && num_barriers <= 512u) {
            g_probe.total_legacy_calls.fetch_add(1, std::memory_order_relaxed);
            const bool phone_up = g_probe.phone_open.load(std::memory_order_relaxed);
            for (UINT i = 0; i < num_barriers; ++i) {
                if (barriers[i].Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION)
                    continue;
                ID3D12Resource* res = barriers[i].Transition.pResource;
                if (!res)
                    continue;
                const D3D12_RESOURCE_DESC desc = res->GetDesc();
                if (TrackedResourceSlot* slot = lookup_or_register_resource(res, desc)) {
                    if (phone_up)
                        slot->hits_open.fetch_add(1, std::memory_order_relaxed);
                    else
                        slot->hits_closed.fetch_add(1, std::memory_order_relaxed);
                    slot->barrier_kinds.fetch_or(1u, std::memory_order_relaxed);
                    slot->legacy_before_mask.fetch_or(
                        static_cast<uint32_t>(barriers[i].Transition.StateBefore), std::memory_order_relaxed);
                    slot->legacy_after_mask.fetch_or(
                        static_cast<uint32_t>(barriers[i].Transition.StateAfter), std::memory_order_relaxed);
                }
            }
        }
    }
    if (orig) {
        orig(self, num_barriers, barriers);
    }
}

void STDMETHODCALLTYPE hooked_enhanced_barrier(
    ID3D12GraphicsCommandList7* self,
    UINT32 num_groups,
    const D3D12_BARRIER_GROUP* groups)
{
    auto orig = reinterpret_cast<FnEnhancedBarrier>(
        g_probe.orig_enhanced_barrier.load(std::memory_order_acquire));
    if (!orig)
        return;

    bool handled_via_injection = false;
    {
        HookCallGuard guard;
        if (guard.entered && groups && num_groups > 0u && num_groups <= 64u) {
            const bool do_log = g_probe.probe_logging.load(std::memory_order_relaxed);
            const bool want_inject = g_probe.inject_active.load(std::memory_order_acquire);
            if (do_log) {
                g_probe.total_enhanced_calls.fetch_add(1, std::memory_order_relaxed);
            }
            const bool phone_up = g_probe.phone_open.load(std::memory_order_relaxed);

            UINT32 hit_group = UINT32_MAX;
            UINT32 hit_idx = UINT32_MAX;
            ID3D12Resource* hit_rt = nullptr;
            D3D12_RESOURCE_DESC hit_desc{};

            for (UINT32 g = 0; g < num_groups; ++g) {
                if (groups[g].Type != D3D12_BARRIER_TYPE_TEXTURE || !groups[g].pTextureBarriers)
                    continue;
                const UINT32 cnt = std::min<UINT32>(groups[g].NumBarriers, 512u);
                for (UINT32 i = 0; i < cnt; ++i) {
                    const D3D12_TEXTURE_BARRIER& tb = groups[g].pTextureBarriers[i];
                    if (!tb.pResource)
                        continue;

                    // Fast check on texture barriers: always detect the 512x1024 phone glass RT
                    // so is_phone_rt_live() stays fresh even with probe_logging == false!
                    const bool is_rt_exit =
                        (tb.LayoutBefore == D3D12_BARRIER_LAYOUT_RENDER_TARGET &&
                         tb.LayoutAfter != D3D12_BARRIER_LAYOUT_RENDER_TARGET &&
                         tb.LayoutAfter != D3D12_BARRIER_LAYOUT_UNDEFINED);
                    const bool is_rt_enter =
                        (tb.LayoutAfter == D3D12_BARRIER_LAYOUT_RENDER_TARGET);

                    if (!do_log && !is_rt_exit && !is_rt_enter)
                        continue;

                    const D3D12_RESOURCE_DESC desc = tb.pResource->GetDesc();
                    if (is_phone_glass_rt(desc)) {
                        g_probe.last_phone_rt_seen_ms.store(
                            static_cast<uint64_t>(GetTickCount64()), std::memory_order_relaxed);
                        if (want_inject && is_rt_exit && hit_rt == nullptr &&
                            groups[g].NumBarriers <= 256u) {
                            hit_group = g;
                            hit_idx = i;
                            hit_rt = tb.pResource;
                            hit_desc = desc;
                        }
                    }

                    if (do_log) {
                        if (TrackedResourceSlot* slot = lookup_or_register_resource(tb.pResource, desc)) {
                            if (phone_up)
                                slot->hits_open.fetch_add(1, std::memory_order_relaxed);
                            else
                                slot->hits_closed.fetch_add(1, std::memory_order_relaxed);
                            slot->barrier_kinds.fetch_or(2u, std::memory_order_relaxed);
                            slot->enh_layout_before_last.store(
                                static_cast<uint32_t>(tb.LayoutBefore), std::memory_order_relaxed);
                            slot->enh_layout_after_last.store(
                                static_cast<uint32_t>(tb.LayoutAfter), std::memory_order_relaxed);
                            if (is_rt_exit) {
                                slot->enh_rt_transitions.fetch_add(1, std::memory_order_relaxed);
                            }
                        }
                    }
                }
            }

            // Live 3D Phone Glass Injection (STRICTLY on DIRECT command lists!):
            //   1) Transition phone_rt: RENDER_TARGET -> COPY_DEST
            //   2) CopyTextureRegion(upload_ring -> phone_rt)
            //   3) Execute GTA VI's barrier group with phone_rt's Before updated to COPY_DEST
            if (hit_rt != nullptr && self != nullptr &&
                self->GetType() == D3D12_COMMAND_LIST_TYPE_DIRECT) {
                ID3D12Resource* upload_res = nullptr;
                D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
                if (prepare_upload_buffer(hit_rt, hit_desc, upload_res, fp)) {
                    const D3D12_TEXTURE_BARRIER& orig_tb = groups[hit_group].pTextureBarriers[hit_idx];

                    D3D12_TEXTURE_BARRIER to_copy{};
                    to_copy.SyncBefore = (orig_tb.SyncBefore != D3D12_BARRIER_SYNC_NONE)
                                             ? orig_tb.SyncBefore
                                             : D3D12_BARRIER_SYNC_RENDER_TARGET;
                    to_copy.SyncAfter = D3D12_BARRIER_SYNC_COPY;
                    to_copy.AccessBefore = (orig_tb.AccessBefore != D3D12_BARRIER_ACCESS_NO_ACCESS)
                                               ? orig_tb.AccessBefore
                                               : D3D12_BARRIER_ACCESS_RENDER_TARGET;
                    to_copy.AccessAfter = D3D12_BARRIER_ACCESS_COPY_DEST;
                    to_copy.LayoutBefore = D3D12_BARRIER_LAYOUT_RENDER_TARGET;
                    to_copy.LayoutAfter = D3D12_BARRIER_LAYOUT_COPY_DEST;
                    to_copy.pResource = hit_rt;
                    to_copy.Subresources = orig_tb.Subresources;
                    to_copy.Flags = D3D12_TEXTURE_BARRIER_FLAG_NONE;

                    D3D12_BARRIER_GROUP to_copy_grp{};
                    to_copy_grp.Type = D3D12_BARRIER_TYPE_TEXTURE;
                    to_copy_grp.NumBarriers = 1u;
                    to_copy_grp.pTextureBarriers = &to_copy;
                    orig(self, 1u, &to_copy_grp);

                    D3D12_TEXTURE_COPY_LOCATION dst{};
                    dst.pResource = hit_rt;
                    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    dst.SubresourceIndex = 0u;

                    D3D12_TEXTURE_COPY_LOCATION src{};
                    src.pResource = upload_res;
                    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    src.PlacedFootprint = fp;

                    self->CopyTextureRegion(&dst, 0u, 0u, 0u, &src, nullptr);

                    // Emit GTA VI's original barrier groups with ONLY phone_rt's Before state updated
                    std::array<D3D12_BARRIER_GROUP, 64> patched_groups{};
                    std::array<D3D12_TEXTURE_BARRIER, 256> patched_tbs{};
                    for (UINT32 g = 0; g < num_groups; ++g) {
                        patched_groups[g] = groups[g];
                    }
                    const UINT32 tb_count = groups[hit_group].NumBarriers;
                    for (UINT32 i = 0; i < tb_count; ++i) {
                        patched_tbs[i] = groups[hit_group].pTextureBarriers[i];
                    }
                    patched_tbs[hit_idx].SyncBefore = D3D12_BARRIER_SYNC_COPY;
                    patched_tbs[hit_idx].AccessBefore = D3D12_BARRIER_ACCESS_COPY_DEST;
                    patched_tbs[hit_idx].LayoutBefore = D3D12_BARRIER_LAYOUT_COPY_DEST;
                    patched_groups[hit_group].pTextureBarriers = patched_tbs.data();

                    orig(self, num_groups, patched_groups.data());
                    g_probe.injected_frames.fetch_add(1u, std::memory_order_relaxed);
                    handled_via_injection = true;
                }
            }
        }
    }

    if (!handled_via_injection) {
        orig(self, num_groups, groups);
    }
}

const char* dxgi_format_name(uint32_t fmt) noexcept
{
    switch (static_cast<DXGI_FORMAT>(fmt)) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:     return "R8G8B8A8_TYPELESS";
    case DXGI_FORMAT_R8G8B8A8_UNORM:        return "R8G8B8A8_UNORM";
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:   return "R8G8B8A8_SRGB";
    case DXGI_FORMAT_B8G8R8A8_UNORM:        return "B8G8R8A8_UNORM";
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:     return "B8G8R8A8_TYPELESS";
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:   return "B8G8R8A8_SRGB";
    case DXGI_FORMAT_R10G10B10A2_UNORM:     return "R10G10B10A2_UNORM";
    case DXGI_FORMAT_R11G11B10_FLOAT:       return "R11G11B10_FLOAT";
    case DXGI_FORMAT_R16G16B16A16_FLOAT:    return "R16G16B16A16_FLOAT";
    case DXGI_FORMAT_R16G16B16A16_UNORM:    return "R16G16B16A16_UNORM";
    case DXGI_FORMAT_R16G16_FLOAT:          return "R16G16_FLOAT";
    case DXGI_FORMAT_R32_FLOAT:             return "R32_FLOAT";
    case DXGI_FORMAT_R8_UNORM:              return "R8_UNORM";
    case DXGI_FORMAT_R8G8_UNORM:            return "R8G8_UNORM";
    case DXGI_FORMAT_BC7_UNORM:             return "BC7_UNORM";
    case DXGI_FORMAT_BC7_UNORM_SRGB:        return "BC7_SRGB";
    default:                                return "OTHER";
    }
}

std::string format_legacy_states(uint32_t mask)
{
    if (mask == 0u)
        return "COMMON";
    std::string out;
    auto add = [&](uint32_t bit, const char* name) {
        if ((mask & bit) != 0u) {
            if (!out.empty()) out += "|";
            out += name;
        }
    };
    add(D3D12_RESOURCE_STATE_RENDER_TARGET, "RT");
    add(D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "UAV");
    add(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, "PS_SRV");
    add(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, "NONPS_SRV");
    add(D3D12_RESOURCE_STATE_COPY_DEST, "COPY_DST");
    add(D3D12_RESOURCE_STATE_COPY_SOURCE, "COPY_SRC");
    add(D3D12_RESOURCE_STATE_DEPTH_WRITE, "DSW");
    add(D3D12_RESOURCE_STATE_DEPTH_READ, "DSR");
    return out.empty() ? "MASK" : out;
}

const char* format_enh_layout(uint32_t layout) noexcept
{
    switch (static_cast<D3D12_BARRIER_LAYOUT>(layout)) {
    case D3D12_BARRIER_LAYOUT_UNDEFINED:                    return "UNDEF";
    case D3D12_BARRIER_LAYOUT_COMMON:                       return "COMMON";
    case D3D12_BARRIER_LAYOUT_GENERIC_READ:                 return "GEN_READ";
    case D3D12_BARRIER_LAYOUT_RENDER_TARGET:                return "RT";
    case D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS:             return "UAV";
    case D3D12_BARRIER_LAYOUT_SHADER_RESOURCE:              return "SRV";
    case D3D12_BARRIER_LAYOUT_COPY_SOURCE:                  return "COPY_SRC";
    case D3D12_BARRIER_LAYOUT_COPY_DEST:                    return "COPY_DST";
    case D3D12_BARRIER_LAYOUT_DIRECT_QUEUE_COMMON:          return "DQ_COMMON";
    case D3D12_BARRIER_LAYOUT_DIRECT_QUEUE_GENERIC_READ:    return "DQ_GEN_READ";
    case D3D12_BARRIER_LAYOUT_DIRECT_QUEUE_UNORDERED_ACCESS:return "DQ_UAV";
    case D3D12_BARRIER_LAYOUT_DIRECT_QUEUE_SHADER_RESOURCE: return "DQ_SRV";
    case D3D12_BARRIER_LAYOUT_DIRECT_QUEUE_COPY_SOURCE:     return "DQ_COPY_SRC";
    case D3D12_BARRIER_LAYOUT_DIRECT_QUEUE_COPY_DEST:       return "DQ_COPY_DST";
    default:                                                return "LAYOUT";
    }
}

struct SnapshotRow {
    uintptr_t ptr = 0;
    uint64_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
    uint32_t flags = 0;
    uint16_t mips = 0;
    uint16_t samples = 1;
    uint8_t heap_type = 0;
    uint64_t hits_closed = 0;
    uint64_t hits_open = 0;
    uint32_t kinds = 0;
    uint32_t leg_before = 0;
    uint32_t leg_after = 0;
    uint32_t enh_before = 0;
    uint32_t enh_after = 0;
    uint32_t enh_rt_out = 0;
    std::string name;
};

std::string format_row_line(const SnapshotRow& r)
{
    char buf[512]{};
    const char* kind_str = (r.kinds == 3u) ? "LEG+ENH" : ((r.kinds == 2u) ? "ENH" : "LEG");
    const std::string leg_b = format_legacy_states(r.leg_before);
    const std::string leg_a = format_legacy_states(r.leg_after);
    std::snprintf(
        buf, sizeof(buf),
        "  ptr=0x%016llX  %4llu x %-4u  fmt=%-18s(%2u)  flags=0x%X  mips=%u ms=%u heap=%u  "
        "kind=%-7s  closed=%-6llu open=%-6llu  rt_out=%-5u  leg=[%s -> %s]  enh=[%s(%u) -> %s(%u)]  name=\"%s\"",
        static_cast<unsigned long long>(r.ptr),
        static_cast<unsigned long long>(r.width),
        r.height,
        dxgi_format_name(r.format),
        r.format,
        r.flags,
        r.mips,
        r.samples,
        r.heap_type,
        kind_str,
        static_cast<unsigned long long>(r.hits_closed),
        static_cast<unsigned long long>(r.hits_open),
        r.enh_rt_out,
        leg_b.c_str(),
        leg_a.c_str(),
        format_enh_layout(r.enh_before), r.enh_before,
        format_enh_layout(r.enh_after), r.enh_after,
        r.name.c_str());
    return buf;
}

} // namespace

D3D12PhoneProbe::~D3D12PhoneProbe()
{
    shutdown();
}

bool D3D12PhoneProbe::install(const std::filesystem::path& report_path,
                              bool enable_probe_logging,
                              LogCallback logger)
{
    if (installed_) {
        set_probe_logging_enabled(enable_probe_logging);
        return true;
    }

    report_path_ = report_path;
    probe_logging_ = enable_probe_logging;
    logger_ = std::move(logger);

    auto log_info = [&](const std::string& m) {
        if (logger_)
            logger_(false, m);
    };
    auto log_err = [&](const std::string& m) {
        if (logger_)
            logger_(true, m);
    };

    HMODULE d3d12_mod = GetModuleHandleW(L"d3d12.dll");
    if (!d3d12_mod) {
        return false;
    }

    auto fn_create = reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(
        GetProcAddress(d3d12_mod, "D3D12CreateDevice"));
    if (!fn_create) {
        log_err("[Hoodwink 3DPhone] D3D12CreateDevice export not found.");
        return false;
    }

    ID3D12Device* dummy_dev = nullptr;
    HRESULT hr = fn_create(nullptr, D3D_FEATURE_LEVEL_12_1, __uuidof(ID3D12Device),
                           reinterpret_cast<void**>(&dummy_dev));
    if (FAILED(hr) || !dummy_dev) {
        hr = fn_create(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device),
                       reinterpret_cast<void**>(&dummy_dev));
    }
    if (FAILED(hr) || !dummy_dev) {
        log_err("[Hoodwink 3DPhone] Dummy D3D12CreateDevice failed.");
        return false;
    }

    ID3D12CommandAllocator* dummy_alloc = nullptr;
    hr = dummy_dev->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
        reinterpret_cast<void**>(&dummy_alloc));
    if (FAILED(hr) || !dummy_alloc) {
        dummy_dev->Release();
        log_err("[Hoodwink 3DPhone] Dummy CreateCommandAllocator failed.");
        return false;
    }

    ID3D12GraphicsCommandList* dummy_cl = nullptr;
    hr = dummy_dev->CreateCommandList(
        0u, D3D12_COMMAND_LIST_TYPE_DIRECT, dummy_alloc, nullptr,
        __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&dummy_cl));
    if (FAILED(hr) || !dummy_cl) {
        dummy_alloc->Release();
        dummy_dev->Release();
        log_err("[Hoodwink 3DPhone] Dummy CreateCommandList failed.");
        return false;
    }

    ID3D12GraphicsCommandList7* dummy_cl7 = nullptr;
    const bool has_cl7 = SUCCEEDED(
        dummy_cl->QueryInterface(__uuidof(ID3D12GraphicsCommandList7),
                                 reinterpret_cast<void**>(&dummy_cl7))) &&
        dummy_cl7 != nullptr;

    void** vtbl = *reinterpret_cast<void***>(dummy_cl);
    void** vtbl7 = has_cl7 ? *reinterpret_cast<void***>(dummy_cl7) : nullptr;
    void* fn_resbar = vtbl ? vtbl[kSlotResourceBarrier] : nullptr;
    void* fn_enhbar = (has_cl7 && vtbl7) ? vtbl7[kSlotEnhancedBarrier] : nullptr;

    if (dummy_cl7) dummy_cl7->Release();
    dummy_cl->Release();
    dummy_alloc->Release();
    dummy_dev->Release();

    for (auto& s : g_probe.slots) {
        s.ptr.store(0u, std::memory_order_relaxed);
        s.ready.store(false, std::memory_order_relaxed);
        s.hits_closed.store(0u, std::memory_order_relaxed);
        s.hits_open.store(0u, std::memory_order_relaxed);
        s.barrier_kinds.store(0u, std::memory_order_relaxed);
        s.legacy_before_mask.store(0u, std::memory_order_relaxed);
        s.legacy_after_mask.store(0u, std::memory_order_relaxed);
        s.enh_layout_before_last.store(0u, std::memory_order_relaxed);
        s.enh_layout_after_last.store(0u, std::memory_order_relaxed);
        s.enh_rt_transitions.store(0u, std::memory_order_relaxed);
    }
    for (auto& buf : g_probe.cpu_frames) {
        buf.assign(kCpuFrameBytes, 0u);
    }
    g_probe.cpu_published_slot.store(-1, std::memory_order_relaxed);
    g_probe.cpu_reading_slot.store(-1, std::memory_order_relaxed);
    g_probe.cpu_frame_seq.store(0u, std::memory_order_relaxed);
    g_probe.total_legacy_calls.store(0u, std::memory_order_relaxed);
    g_probe.total_enhanced_calls.store(0u, std::memory_order_relaxed);
    g_probe.table_overflows.store(0u, std::memory_order_relaxed);
    g_probe.last_phone_rt_seen_ms.store(0u, std::memory_order_relaxed);
    g_probe.injected_frames.store(0u, std::memory_order_relaxed);
    g_probe.probe_logging.store(enable_probe_logging, std::memory_order_release);
    g_probe.inject_active.store(false, std::memory_order_release);
    g_probe.orig_resource_barrier.store(nullptr, std::memory_order_release);
    g_probe.orig_enhanced_barrier.store(nullptr, std::memory_order_release);
    g_probe.legacy_detour = InlineDetour{};
    g_probe.enhanced_detour = InlineDetour{};

    g_probe.legacy_module_info = describe_code_address(fn_resbar);
    g_probe.enhanced_module_info = fn_enhbar ? describe_code_address(fn_enhbar) : "no_cl7";

    g_probe.active.store(true, std::memory_order_release);

    const bool enh_ok = (fn_enhbar != nullptr) && install_inline_detour(
        g_probe.enhanced_detour, fn_enhbar,
        reinterpret_cast<void*>(&hooked_enhanced_barrier),
        g_probe.orig_enhanced_barrier);

    bool leg_ok = false;
    if (enable_probe_logging && fn_resbar != nullptr) {
        leg_ok = install_inline_detour(
            g_probe.legacy_detour, fn_resbar,
            reinterpret_cast<void*>(&hooked_resource_barrier),
            g_probe.orig_resource_barrier);
    }

    if (!enh_ok && (!enable_probe_logging || !leg_ok)) {
        g_probe.active.store(false, std::memory_order_release);
        log_err("[Hoodwink 3DPhone] Inline D3D12 detour skipped (enhanced=" +
                g_probe.enhanced_module_info + "). Falling back to Focused Overlay.");
        return false;
    }
    if (!enh_ok && enable_probe_logging) {
        log_err("[Hoodwink 3DPhone] EnhancedBarrier detour unavailable; probe logging only (3D glass off).");
    }

    installed_ = true;
    logged_first_injection_ = false;
    log_info("[Hoodwink 3DPhone] In-hand 3D glass D3D12 compositor READY (enhanced=" +
             g_probe.enhanced_module_info +
             (enh_ok ? "[" + std::to_string(g_probe.enhanced_detour.steal_len) + "B]" : "[off]") +
             ", probe_log=" + (enable_probe_logging ? "on" : "off") + ")");
    return true;
}

void D3D12PhoneProbe::shutdown() noexcept
{
    if (!installed_)
        return;

    if (probe_logging_) {
        write_report_file("shutdown");
    }
    g_probe.inject_active.store(false, std::memory_order_seq_cst);
    g_probe.active.store(false, std::memory_order_seq_cst);

    remove_inline_detour(g_probe.legacy_detour);
    remove_inline_detour(g_probe.enhanced_detour);

    for (int i = 0; i < 150 && g_probe.in_flight.load(std::memory_order_seq_cst) > 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const bool all_drained = (g_probe.in_flight.load(std::memory_order_seq_cst) == 0);
    // Allow brief GPU frame-pipeline drain (~50ms) before releasing upload buffers on hot-unload
    // so in-flight CopyTextureRegion calls finish safely without DEVICE_HUNG.
    if (g_probe.injected_frames.load(std::memory_order_relaxed) > 0u) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    {
        std::lock_guard<std::mutex> lock(g_probe.upload.mutex);
        g_probe.upload.release_all_locked();
    }

    // Only free executable trampolines if all hooked threads have drained; leaking 64B on an
    // emergency timeout is strictly safer than crashing a returning D3D12 thread.
    if (all_drained) {
        if (g_probe.legacy_detour.trampoline) {
            VirtualFree(g_probe.legacy_detour.trampoline, 0, MEM_RELEASE);
            g_probe.legacy_detour.trampoline = nullptr;
        }
        if (g_probe.enhanced_detour.trampoline) {
            VirtualFree(g_probe.enhanced_detour.trampoline, 0, MEM_RELEASE);
            g_probe.enhanced_detour.trampoline = nullptr;
        }
    }
    g_probe.orig_resource_barrier.store(nullptr, std::memory_order_release);
    g_probe.orig_enhanced_barrier.store(nullptr, std::memory_order_release);
    installed_ = false;
}

void D3D12PhoneProbe::set_probe_logging_enabled(bool enabled) noexcept
{
    probe_logging_ = enabled;
    g_probe.probe_logging.store(enabled, std::memory_order_release);
}

void D3D12PhoneProbe::set_phone_open(bool open) noexcept
{
    g_probe.phone_open.store(open, std::memory_order_relaxed);
}

void D3D12PhoneProbe::set_inject_active(bool active) noexcept
{
    g_probe.inject_active.store(active, std::memory_order_release);
}

void D3D12PhoneProbe::submit_rgba_frame(const uint8_t* rgba, uint32_t width, uint32_t height) noexcept
{
    if (!installed_ || !rgba || width != kPhoneWidth || height != kPhoneHeight)
        return;

    const int32_t pub = g_probe.cpu_published_slot.load(std::memory_order_acquire);
    const int32_t rd = g_probe.cpu_reading_slot.load(std::memory_order_acquire);
    int32_t write_slot = 0;
    for (int32_t cand = 0; cand < 3; ++cand) {
        if (cand != pub && cand != rd) {
            write_slot = cand;
            break;
        }
    }

    auto& dst = g_probe.cpu_frames[static_cast<size_t>(write_slot)];
    if (dst.size() != kCpuFrameBytes)
        return;
    std::memcpy(dst.data(), rgba, kCpuFrameBytes);
    g_probe.cpu_published_slot.store(write_slot, std::memory_order_release);
    g_probe.cpu_frame_seq.fetch_add(1u, std::memory_order_release);
}

void D3D12PhoneProbe::tick_report(double real_seconds)
{
    if (!installed_)
        return;

    const uint64_t inj = g_probe.injected_frames.load(std::memory_order_relaxed);
    if (!logged_first_injection_ && inj > 0u) {
        logged_first_injection_ = true;
        if (logger_) {
            logger_(false, "[Hoodwink 3DPhone] Live 512x1024 in-hand 3D smartphone glass injection ACTIVE!");
        }
    }

    if (!probe_logging_)
        return;

    const bool phone_up = g_probe.phone_open.load(std::memory_order_relaxed);
    const bool transition = (phone_up != last_phone_open_);
    last_phone_open_ = phone_up;

    const double interval = phone_up ? 2.0 : 8.0;
    if (transition || (real_seconds - last_report_sec_) >= interval) {
        last_report_sec_ = real_seconds;
        const char* reason = transition ? (phone_up ? "phone_opened" : "phone_closed")
                                        : (phone_up ? "phone_open_poll" : "periodic");
        write_report_file(reason);
    }
}

bool D3D12PhoneProbe::installed() const noexcept
{
    return installed_;
}

bool D3D12PhoneProbe::is_phone_rt_live() const noexcept
{
    if (!installed_ || g_probe.orig_enhanced_barrier.load(std::memory_order_acquire) == nullptr)
        return false;
    const uint64_t last_ms = g_probe.last_phone_rt_seen_ms.load(std::memory_order_relaxed);
    if (last_ms == 0u)
        return false;
    const uint64_t now_ms = static_cast<uint64_t>(GetTickCount64());
    return now_ms >= last_ms && (now_ms - last_ms) <= 600u;
}

uint64_t D3D12PhoneProbe::injected_frame_count() const noexcept
{
    return g_probe.injected_frames.load(std::memory_order_relaxed);
}

uint64_t D3D12PhoneProbe::total_legacy_barrier_calls() const noexcept
{
    return g_probe.total_legacy_calls.load(std::memory_order_relaxed);
}

uint64_t D3D12PhoneProbe::total_enhanced_barrier_calls() const noexcept
{
    return g_probe.total_enhanced_calls.load(std::memory_order_relaxed);
}

void D3D12PhoneProbe::write_report_file(const char* trigger_reason)
{
    if (!installed_ || !probe_logging_)
        return;

    std::vector<SnapshotRow> rows;
    rows.reserve(128u);
    for (const auto& s : g_probe.slots) {
        const uintptr_t p = s.ptr.load(std::memory_order_acquire);
        if (p == 0u || !s.ready.load(std::memory_order_acquire) || !s.interesting)
            continue;
        SnapshotRow r;
        r.ptr = p;
        r.width = s.width;
        r.height = s.height;
        r.format = s.format;
        r.flags = s.flags;
        r.mips = s.mip_levels;
        r.samples = s.sample_count;
        r.heap_type = s.heap_type;
        r.hits_closed = s.hits_closed.load(std::memory_order_relaxed);
        r.hits_open = s.hits_open.load(std::memory_order_relaxed);
        r.kinds = s.barrier_kinds.load(std::memory_order_relaxed);
        r.leg_before = s.legacy_before_mask.load(std::memory_order_relaxed);
        r.leg_after = s.legacy_after_mask.load(std::memory_order_relaxed);
        r.enh_before = s.enh_layout_before_last.load(std::memory_order_relaxed);
        r.enh_after = s.enh_layout_after_last.load(std::memory_order_relaxed);
        r.enh_rt_out = s.enh_rt_transitions.load(std::memory_order_relaxed);
        r.name = s.debug_name;
        rows.push_back(std::move(r));
    }

    auto by_open_hits = [](const SnapshotRow& a, const SnapshotRow& b) {
        if (a.hits_open != b.hits_open)
            return a.hits_open > b.hits_open;
        if (a.hits_closed != b.hits_closed)
            return a.hits_closed > b.hits_closed;
        return (a.width * a.height) < (b.width * b.height);
    };

    std::vector<const SnapshotRow*> all_portrait;
    std::vector<const SnapshotRow*> other_rts;
    for (const auto& r : rows) {
        if (r.height > r.width)
            all_portrait.push_back(&r);
        else
            other_rts.push_back(&r);
    }
    auto sort_ptrs = [&](std::vector<const SnapshotRow*>& vec) {
        std::sort(vec.begin(), vec.end(), [&](const SnapshotRow* a, const SnapshotRow* b) {
            return by_open_hits(*a, *b);
        });
    };
    sort_ptrs(all_portrait);
    sort_ptrs(other_rts);

    ++report_seq_;
    if (!report_path_.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(report_path_.parent_path(), ec);
        std::ofstream f(report_path_, std::ios::binary | std::ios::trunc);
        if (f.is_open()) {
            f << "=== Hoodwink D3D12 Phone RT Report #" << report_seq_
              << " (" << (trigger_reason ? trigger_reason : "poll") << ") ===\n";
            f << "phone_open=" << (g_probe.phone_open.load() ? "TRUE" : "false")
              << "  inject_active=" << (g_probe.inject_active.load() ? "TRUE" : "false")
              << "  injected_frames=" << g_probe.injected_frames.load()
              << "  enhanced_calls=" << g_probe.total_enhanced_calls.load()
              << "  tracked_RTs=" << rows.size() << "\n\n";
            f << "[PORTRAIT RTs]: " << all_portrait.size() << "\n";
            for (const auto* r : all_portrait)
                f << format_row_line(*r) << "\n";
            f << "\n[OTHER RTs (top 30)]:\n";
            const size_t lim = std::min<size_t>(other_rts.size(), 30u);
            for (size_t i = 0; i < lim; ++i)
                f << format_row_line(*other_rts[i]) << "\n";
        }
    }
}

#else

D3D12PhoneProbe::~D3D12PhoneProbe() = default;
bool D3D12PhoneProbe::install(const std::filesystem::path&, bool, LogCallback) { return false; }
void D3D12PhoneProbe::shutdown() noexcept {}
void D3D12PhoneProbe::set_probe_logging_enabled(bool) noexcept {}
void D3D12PhoneProbe::set_phone_open(bool) noexcept {}
void D3D12PhoneProbe::set_inject_active(bool) noexcept {}
void D3D12PhoneProbe::submit_rgba_frame(const uint8_t*, uint32_t, uint32_t) noexcept {}
void D3D12PhoneProbe::tick_report(double) {}
bool D3D12PhoneProbe::installed() const noexcept { return false; }
bool D3D12PhoneProbe::is_phone_rt_live() const noexcept { return false; }
uint64_t D3D12PhoneProbe::injected_frame_count() const noexcept { return 0; }
uint64_t D3D12PhoneProbe::total_legacy_barrier_calls() const noexcept { return 0; }
uint64_t D3D12PhoneProbe::total_enhanced_barrier_calls() const noexcept { return 0; }
void D3D12PhoneProbe::write_report_file(const char*) {}

#endif

} // namespace hoodwink
