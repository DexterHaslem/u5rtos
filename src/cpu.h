#ifndef CPU_H
#define CPU_H

#include <stdint.h>

#include "asm.h"
#include "kprintf.h"

static inline uint64_t cpu_pstate(void)
{
    uint64_t v;
    __asm__ volatile("rdpr %%pstate, %0" : "=r"(v));
    return v;
}

static inline void cpu_set_pstate(uint64_t v)
{
    __asm__ volatile("wrpr %0, 0, %%pstate" : : "r"(v) : "memory");
}

static inline uint64_t irq_save(void)
{
    uint64_t flags = cpu_pstate();

    cpu_set_pstate(flags & ~(uint64_t)PSTATE_IE);
    return flags;
}

static inline void irq_restore(uint64_t flags)
{
    cpu_set_pstate(flags);
}

static inline int irqs_enabled(void)
{
    return (cpu_pstate() & PSTATE_IE) != 0;
}

#define assert_irqs_off() \
    do { if (irqs_enabled()) panic("%s: called with interrupts on", __func__); } while (0)

static inline void irq_enable(void)
{
    cpu_set_pstate(cpu_pstate() | PSTATE_IE);
}

static inline void irq_disable(void)
{
    cpu_set_pstate(cpu_pstate() & ~(uint64_t)PSTATE_IE);
}

static inline void cpu_relax(void)
{
    __asm__ volatile("membar #Sync" : : : "memory");
}

static inline void cpu_sync(void)
{
    __asm__ volatile("membar #Sync" : : : "memory");
}

static inline uint64_t cpu_tick(void)
{
    uint64_t v;
    __asm__ volatile("rd %%tick, %0" : "=r"(v));
    return v << 1 >> 1;
}

static inline uint64_t phys_read64(uint64_t pa)
{
    uint64_t v;
    __asm__ volatile("ldxa [%1] %2, %0"
                     : "=r"(v) : "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E) : "memory");
    return v;
}

static inline void phys_write64(uint64_t pa, uint64_t v)
{
    __asm__ volatile("stxa %0, [%1] %2\n\tmembar #Sync"
                     : : "r"(v), "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E) : "memory");
}

static inline uint32_t phys_read32(uint64_t pa)
{
    uint32_t v;
    __asm__ volatile("lduwa [%1] %2, %0"
                     : "=r"(v) : "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E) : "memory");
    return v;
}

static inline void phys_write32(uint64_t pa, uint32_t v)
{
    __asm__ volatile("stwa %0, [%1] %2\n\tmembar #Sync"
                     : : "r"(v), "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E) : "memory");
}

static inline uint16_t phys_read16(uint64_t pa)
{
    uint16_t v;
    __asm__ volatile("lduha [%1] %2, %0"
                     : "=r"(v) : "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E) : "memory");
    return v;
}

static inline void phys_write16(uint64_t pa, uint16_t v)
{
    __asm__ volatile("stha %0, [%1] %2\n\tmembar #Sync"
                     : : "r"(v), "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E) : "memory");
}

static inline uint8_t phys_read8(uint64_t pa)
{
    uint8_t v;
    __asm__ volatile("lduba [%1] %2, %0"
                     : "=r"(v) : "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E) : "memory");
    return v;
}

static inline void phys_write8(uint64_t pa, uint8_t v)
{
    __asm__ volatile("stba %0, [%1] %2\n\tmembar #Sync"
                     : : "r"(v), "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E) : "memory");
}

static inline uint64_t phys_read64_le(uint64_t pa)
{
    uint64_t v;
    __asm__ volatile("ldxa [%1] %2, %0"
                     : "=r"(v) : "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E_L) : "memory");
    return v;
}

static inline void phys_write64_le(uint64_t pa, uint64_t v)
{
    __asm__ volatile("stxa %0, [%1] %2\n\tmembar #Sync"
                     : : "r"(v), "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E_L) : "memory");
}

static inline uint32_t phys_read32_le(uint64_t pa)
{
    uint32_t v;
    __asm__ volatile("lduwa [%1] %2, %0"
                     : "=r"(v) : "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E_L) : "memory");
    return v;
}

static inline void phys_write32_le(uint64_t pa, uint32_t v)
{
    __asm__ volatile("stwa %0, [%1] %2\n\tmembar #Sync"
                     : : "r"(v), "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E_L) : "memory");
}

static inline uint16_t phys_read16_le(uint64_t pa)
{
    uint16_t v;
    __asm__ volatile("lduha [%1] %2, %0"
                     : "=r"(v) : "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E_L) : "memory");
    return v;
}

static inline void phys_write16_le(uint64_t pa, uint16_t v)
{
    __asm__ volatile("stha %0, [%1] %2\n\tmembar #Sync"
                     : : "r"(v), "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E_L) : "memory");
}

static inline uint8_t phys_read8_le(uint64_t pa)
{
    uint8_t v;
    __asm__ volatile("lduba [%1] %2, %0"
                     : "=r"(v) : "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E_L) : "memory");
    return v;
}

static inline void phys_write8_le(uint64_t pa, uint8_t v)
{
    __asm__ volatile("stba %0, [%1] %2\n\tmembar #Sync"
                     : : "r"(v), "r"(pa), "i"(ASI_PHYS_BYPASS_EC_E_L) : "memory");
}

#define ASI_READ(va, asi) ({                                              \
    uint64_t v_;                                                          \
    __asm__ volatile("ldxa [%1] %2, %0" : "=r"(v_) : "r"((uint64_t)(va)), \
                     "i"(asi) : "memory");                                \
    v_; })

#define ASI_WRITE(va, asi, val)                                           \
    __asm__ volatile("stxa %0, [%1] %2\n\tmembar #Sync"                   \
                     : : "r"((uint64_t)(val)), "r"((uint64_t)(va)),       \
                     "i"(asi) : "memory")

#endif
