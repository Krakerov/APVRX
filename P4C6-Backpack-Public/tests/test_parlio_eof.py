"""Exercise the actual finite-EOF helper extracted from the local RX driver.

Mocks only SDK descriptor/cache access, not the accounting implementation.
This checks software bounds and partial tails, not physical DMA behaviour.
Run with the same Windows host Python/LLVM setup as test_recording.py.
"""
import ctypes as ct
from test_recording import ROOT, OUT, compile_c

driver = (ROOT / "components/esp_driver_parlio/parlio_rx.c").read_text()
start = driver.index("static bool parlio_rx_finish_finite(")
end = driver.index("static bool parlio_rx_default_eof_callback(", start)
helper = driver[start:end]
source = OUT / "parlio_eof_test.c"
source.write_text(r'''
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#define ALIGN_UP(n, a) (((n) + (a) - 1) & ~((a) - 1))
#define PARLIO_DMA_DESC_ALIGNMENT 8
#define CACHE_LL_LEVEL_EXT_MEM 1
#define CACHE_LL_LEVEL_INT_MEM 0
#define CACHE_TYPE_DATA 0
#define ESP_CACHE_MSYNC_FLAG_DIR_M2C 1
#define ESP_OK 0
typedef struct { uint32_t words[3]; } dma_descriptor_t;
typedef struct { void *aligned_buffer; size_t length; } aligned_buffer_t;
typedef struct {
    struct {
        struct { aligned_buffer_t aligned_buffer[3]; } aligned_payload;
        size_t tot_trans_size, recv_bytes;
    } curr_trans;
    size_t node_num;
    void *dma_link;
} rx_t, *parlio_rx_unit_handle_t;
static size_t lengths[66];
static int cache_fails, sync_calls;
static size_t sync_bytes;
static uintptr_t gdma_link_get_head_addr(void *p) { return 0x1000; }
static size_t gdma_link_get_length(void *p, size_t i) { return lengths[i]; }
static int esp_ptr_external_ram(void *p) { return 1; }
static size_t cache_hal_get_cache_line_size(int l, int t) { return 64; }
static int esp_cache_msync(void *p, size_t n, int flags) {
    sync_calls++; sync_bytes += n;
    if (((uintptr_t)p % 64) || n % 64) return -1;
    return cache_fails ? -1 : 0;
}
''' + helper + r'''
int run_case(int mode) {
    rx_t rx = {0};
    rx.node_num = 66; rx.curr_trans.tot_trans_size = 263296;
    rx.curr_trans.recv_bytes = 260672; /* Deliberately wrong IRQ-based total. */
    rx.curr_trans.aligned_payload.aligned_buffer[1].aligned_buffer = (void *)0x48001000;
    rx.curr_trans.aligned_payload.aligned_buffer[1].length = 263296;
    for (int i = 0; i < 64; i++) lengths[i] = 4032;
    lengths[64] = mode == 1 ? 2624 : mode == 2 ? 1415 : 1152;
    lengths[65] = 2624;
    uintptr_t eof = 0x1000 + 64 * 16;
    if (mode == 3) eof++;
    if (mode == 4) eof = 0x1000 + 66 * 16;
    if (mode == 5) lengths[64] = 10000; /* Exceeds owned capacity. */
    cache_fails = mode == 6; sync_calls = 0; sync_bytes = 0;
    if (!parlio_rx_finish_finite(&rx, eof)) return -1;
    if (sync_calls != 1 || sync_bytes != 263296) return -2;
    return (int)rx.curr_trans.recv_bytes;
}
''', encoding="utf-8")
engine = compile_c("parlio_eof_test", source)
run = ct.CFUNCTYPE(ct.c_int, ct.c_int)(engine.get_function_address("run_case"))
assert run(0) == 259200
assert run(1) == 260672  # Truly long field stays long, never truncated.
assert run(2) == 259463  # Unaligned actual length preserved; cache sync is aligned.
for mode in (3, 4, 5, 6):
    assert run(mode) == -1
print("PASS: finite EOF accounts actual 1152-byte tail, preserves malformed lengths, rejects invalid bounds/cache failures")
