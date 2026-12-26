/*
 * Minimal static ELF64 loader for ring-3 ZerOS programs.
 *
 * Programs are linked at ZEROS_USER_BASE with separate page-aligned PT_LOAD
 * segments. Each page is backed by a fresh PMM page in the target address
 * space; file bytes are copied into physical memory (identity mapped while
 * the kernel remains in the lower half) and the rest is zeroed.
 */

#include "proc_internal.h"
#include <zerox/vmm.h>
#include <zerox/pmm.h>
#include <zerox/string.h>
#include <zeros/abi.h>

#define EI_NIDENT 16
#define ELFCLASS64 2
#define ELFDATA2LSB 1
#define EM_X86_64 62
#define ET_EXEC 2
#define PT_LOAD 1
#define PF_X 1
#define PF_W 2

struct elf64_ehdr {
    uint8_t  e_ident[EI_NIDENT];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} __attribute__((packed));

struct elf64_phdr {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} __attribute__((packed));

static uint64_t align_up(uint64_t v, uint64_t a)
{
    return (v + a - 1) & ~(a - 1);
}

static int map_user_zero_page(uint64_t as, uint64_t va, uint64_t flags)
{
    uint64_t pa = pmm_alloc_page();
    if (pa == 0) {
        return -1;
    }
    memset((void *)(uintptr_t)pa, 0, VMM_PAGE_SIZE);
    int rc = vmm_map_as(as, va, pa, flags);
    if (rc != VMM_OK) {
        pmm_free_page(pa);
        return -1;
    }
    return 0;
}

int elf_load(uint64_t pml4_phys, const uint8_t *data, size_t len,
             uint64_t *entry_out, uint64_t *brk_out)
{
    if (data == NULL || len < sizeof(struct elf64_ehdr)) {
        return -1;
    }
    const struct elf64_ehdr *eh = (const struct elf64_ehdr *)data;
    if (eh->e_ident[0] != 0x7F || eh->e_ident[1] != 'E' ||
        eh->e_ident[2] != 'L' || eh->e_ident[3] != 'F' ||
        eh->e_ident[4] != ELFCLASS64 || eh->e_ident[5] != ELFDATA2LSB ||
        eh->e_type != ET_EXEC || eh->e_machine != EM_X86_64 ||
        eh->e_phentsize < sizeof(struct elf64_phdr) || eh->e_phnum == 0) {
        return -1;
    }
    if (eh->e_phoff > len ||
        (uint64_t)eh->e_phnum * eh->e_phentsize > len - eh->e_phoff) {
        return -1;
    }
    if (eh->e_entry < ZEROS_USER_BASE || eh->e_entry >= ZEROS_USER_STACK_TOP) {
        return -1;
    }

    uint64_t max_end = 0;
    int loaded = 0;
    uint64_t stack_reserve =
        (uint64_t)ZEROS_USER_STACK_PAGES * VMM_PAGE_SIZE;
    uint64_t image_limit = ZEROS_USER_STACK_TOP - stack_reserve;

    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        const struct elf64_phdr *ph =
            (const struct elf64_phdr *)(data + eh->e_phoff +
                                        (uint64_t)i * eh->e_phentsize);
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0) {
            continue;
        }
        if (ph->p_filesz > ph->p_memsz ||
            ph->p_offset > len || ph->p_filesz > len - ph->p_offset) {
            return -1;
        }
        if (ph->p_vaddr < ZEROS_USER_BASE ||
            ph->p_vaddr + ph->p_memsz < ph->p_vaddr ||
            ph->p_vaddr + ph->p_memsz > image_limit) {
            return -1;
        }
        uint64_t seg_start = ph->p_vaddr & ~(VMM_PAGE_SIZE - 1);
        uint64_t seg_end = align_up(ph->p_vaddr + ph->p_memsz, VMM_PAGE_SIZE);
        uint64_t perm = VMM_PAGE_USER;
        if (ph->p_flags & PF_W) {
            perm |= VMM_PAGE_WRITE;
        }
        if (!(ph->p_flags & PF_X)) {
            perm |= VMM_PAGE_NX;
        }

        for (uint64_t va = seg_start; va < seg_end; va += VMM_PAGE_SIZE) {
            uint64_t pa = 0;
            uint64_t old_flags = 0;
            int mapped = (vmm_lookup_as(pml4_phys, va, &pa, &old_flags) ==
                          VMM_OK);
            if (mapped) {
                if (!(old_flags & VMM_PAGE_USER)) {
                    return -1;
                }
                uint64_t merged = (old_flags | perm) & VMM_FLAGS_MASK;
                merged &= ~VMM_PAGE_HUGE;
                if (!(old_flags & VMM_PAGE_NX) || !(perm & VMM_PAGE_NX)) {
                    merged &= ~VMM_PAGE_NX;
                }
                if (vmm_protect_as(pml4_phys, va, merged) != VMM_OK) {
                    return -1;
                }
            } else {
                if (map_user_zero_page(pml4_phys, va, perm) != 0) {
                    return -1;
                }
                if (vmm_lookup_as(pml4_phys, va, &pa, NULL) != VMM_OK) {
                    return -1;
                }
            }

            uint64_t file_start = ph->p_vaddr;
            uint64_t file_end = ph->p_vaddr + ph->p_filesz;
            uint64_t copy_start = va > file_start ? va : file_start;
            uint64_t copy_end = va + VMM_PAGE_SIZE < file_end
                                    ? va + VMM_PAGE_SIZE : file_end;
            if (copy_start < copy_end) {
                size_t dst_off = (size_t)(copy_start - va);
                size_t src_off = (size_t)(ph->p_offset +
                                          (copy_start - ph->p_vaddr));
                memcpy((void *)(uintptr_t)(pa + dst_off),
                       data + src_off, (size_t)(copy_end - copy_start));
            }
        }
        if (seg_end > max_end) {
            max_end = seg_end;
        }
        loaded = 1;
    }

    if (!loaded) {
        return -1;
    }

    uint64_t stack_bottom =
        ZEROS_USER_STACK_TOP - (uint64_t)ZEROS_USER_STACK_PAGES * VMM_PAGE_SIZE;
    for (uint64_t va = stack_bottom; va < ZEROS_USER_STACK_TOP;
         va += VMM_PAGE_SIZE) {
        if (map_user_zero_page(pml4_phys, va,
                               VMM_USER_RW | VMM_PAGE_NX) != 0) {
            return -1;
        }
    }

    *entry_out = eh->e_entry;
    *brk_out = align_up(max_end, VMM_PAGE_SIZE);
    return 0;
}
