/* tools/ppu_rewrite.py, step "cheap": the loads and stores of lifted code. It takes the place of ppu_mm and its
 * accessors in the generated ppu_recomp.h. From another contributor's speed package (cheap_hotfix.py).
 *
 * The program backs the whole 4 GB guest space (pages appear on first touch, game/main.cpp), so a load needs no range
 * check: only the gcm reference word, whose reads drive the fence, still takes the long way. A store asks one bitmap:
 * g_spu_coh_bits, a bit per 128-byte line, set for lines an SPU holds a reservation on and, by game_start
 * (game/dll/game_dll.c), for the null page and the raw SPU windows. Never NULL here: game_start refuses a program
 * that hands over none. x86 loads and stores of up to 8 bytes need no alignment check, and aligned ones are
 * single-copy atomic, as on Cell.
 *
 * What this gives up: the read and write diagnostics of the out-of-line accessors (PPU_RWATCH, PPU_WWATCH and their
 * relatives, vm_inline_ok and vm_inline_st_ok) do not see these accesses, and a 32-bit load from a raw SPU register
 * (0xE0000000 and up) reads memory. This game starts no raw SPU. Use a library made with NCAA_REWRITE_SKIP=cheap for
 * those diagnostics. */
typedef struct ppu_mm { uint8_t* vb; const unsigned char* bits; uint32_t poll; } ppu_mm;
#define PPU_MM_FN static inline __attribute__((always_inline))
typedef uint16_t ppu_u16u __attribute__((aligned(1), may_alias));
typedef uint32_t ppu_u32u __attribute__((aligned(1), may_alias));
typedef uint64_t ppu_u64u __attribute__((aligned(1), may_alias));
PPU_MM_FN ppu_mm ppu_mm_take(void)
{
    ppu_mm m; m.vb = vm_base; m.bits = g_spu_coh_bits; m.poll = ppu_hle_inject_base + 0x2008u; return m;
}
PPU_MM_FN int vm_mm_slow(const ppu_mm* m, uint32_t ea) { return (m->bits[ea >> 10] >> ((ea >> 7) & 7)) & 1; }
PPU_MM_FN uint8_t  vm_read8_mm (const ppu_mm* m, uint64_t a) { return *(const volatile uint8_t*)(m->vb + (uint32_t)a); }
PPU_MM_FN uint16_t vm_read16_mm(const ppu_mm* m, uint64_t a) { return __builtin_bswap16(*(const volatile ppu_u16u*)(m->vb + (uint32_t)a)); }
PPU_MM_FN uint32_t vm_read32_mm(const ppu_mm* m, uint64_t a)
{
    if (__builtin_expect((uint32_t)a == m->poll, 0)) return vm_read32(a);
    return __builtin_bswap32(*(const volatile ppu_u32u*)(m->vb + (uint32_t)a));
}
PPU_MM_FN uint64_t vm_read64_mm(const ppu_mm* m, uint64_t a) { return __builtin_bswap64(*(const volatile ppu_u64u*)(m->vb + (uint32_t)a)); }
PPU_MM_FN void vm_write8_mm(const ppu_mm* m, uint64_t a, uint8_t v)
{
    if (__builtin_expect(vm_mm_slow(m, (uint32_t)a), 0)) { vm_write8(a, v); return; }
    *(volatile uint8_t*)(m->vb + (uint32_t)a) = v;
}
PPU_MM_FN void vm_write16_mm(const ppu_mm* m, uint64_t a, uint16_t v)
{
    if (__builtin_expect(vm_mm_slow(m, (uint32_t)a), 0)) { vm_write16(a, v); return; }
    *(volatile ppu_u16u*)(m->vb + (uint32_t)a) = __builtin_bswap16(v);
}
PPU_MM_FN void vm_write32_mm(const ppu_mm* m, uint64_t a, uint32_t v)
{
    if (__builtin_expect(vm_mm_slow(m, (uint32_t)a), 0)) { vm_write32(a, v); return; }
    *(volatile ppu_u32u*)(m->vb + (uint32_t)a) = __builtin_bswap32(v);
}
PPU_MM_FN void vm_write64_mm(const ppu_mm* m, uint64_t a, uint64_t v)
{
    if (__builtin_expect(vm_mm_slow(m, (uint32_t)a), 0)) { vm_write64(a, v); return; }
    *(volatile ppu_u64u*)(m->vb + (uint32_t)a) = __builtin_bswap64(v);
}
/* A register saved on the guest stack: taken to be a line no SPU works on (CHEAP_NO_PUSH in cheap_ops.h asks anyway). */
PPU_MM_FN void vm_push64_mm(const ppu_mm* m, uint64_t a, uint64_t v) { *(volatile ppu_u64u*)(m->vb + (uint32_t)a) = __builtin_bswap64(v); }
