; boot/boot.inc - Shared constants, macros, and boot_info layout

BOOT_DRIVE_ADDR  equ 0x0500     ; Saved BIOS boot drive byte
BOOT_INFO_ADDR   equ 0x5000     ; Safe low-RAM address for struct boot_info
STAGE2_LOAD_SEG  equ 0x0000
STAGE2_LOAD_OFF  equ 0x7E00
STAGE2_LOAD_ADDR equ 0x7E00     ; Stage 2 load address (right after 0x7C00)
STAGE2_SECTORS   equ 8          ; 8 sectors (4 KiB) for Stage 2
KERNEL_LOAD_ADDR equ 0x10000    ; Temporary low-RAM load buffer (64 KiB mark)
KERNEL_ENTRY     equ 0x100000   ; Final physical/identity kernel entry (1 MiB)
KERNEL_HEAD_SECTORS equ 64       ; Fixed kernel slot at LBA 9..72
KERNEL_TAIL_LBA    equ 393      ; Immediately after the fixed ExoFS partition
KERNEL_MAX_SECTORS equ 1024     ; 0x10000..0x8FFFF, below the boot stack
EXOFS_BASE_LBA     equ 137
BOOT_SECTOR_BUFFER equ 0x6000

PML4_ADDR        equ 0x9000     ; 4-level page tables at 0x9000..0xBFFF
PDPT_ADDR        equ 0xA000
PD_ADDR          equ 0xB000
PD_THIRD_ADDR    equ 0xC000     ; A 32-bit kernel's: for the third and the fourth gigabyte
PD_FOURTH_ADDR   equ 0xD000

; What CPUID says a CPU has: leaf 1 and leaf 0x80000001, both in EDX
CPU_MSR          equ 1 << 5
CPU_PAE          equ 1 << 6
CPU_FXSR         equ 1 << 24
CPU_SSE          equ 1 << 25
CPU_NX           equ 1 << 20
CPU_LONG_MODE    equ 1 << 29

BOOT_MAGIC       equ 0x324F5845 ; "EXO2": boot_info includes boot volume identity

; Matches C struct e820_entry (24 bytes)
struc e820_entry
    .base:  resq 1              ; uint64_t base_addr
    .len:   resq 1              ; uint64_t length
    .type:  resd 1              ; uint32_t type (1 = usable RAM)
    .acpi:  resd 1              ; uint32_t acpi_ext
endstruc

; Matches C struct boot_info (header + up to 64 E820 entries)
struc boot_info
    .magic:       resd 1        ; uint32_t magic (BOOT_MAGIC)
    .mmap_count:  resd 1        ; uint32_t number of E820 entries
    .kernel_phys: resq 1        ; uint64_t kernel physical base
    .kernel_size: resq 1        ; uint64_t kernel byte size
    .mmap:        resb (e820_entry_size * 64)
    .boot_volume_id: resb 16
    .boot_fs_header: resb 16
endstruc

%macro PRINT16 1
    mov si, %1
    call bios_print16
%endmacro
