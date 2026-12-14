// SPDX-License-Identifier: GPL-2.0-only
#ifdef _WIN32
#define SECTION ".section .rdata,\"dr\"\n"
#else
#define SECTION ".section .rodata\n"
#endif

__asm__(SECTION
        ".globl seedswap_standin_nso\n"
        "seedswap_standin_nso:\n"
        ".globl seedswap_standin_nso_end\n"
        "seedswap_standin_nso_end:\n"
        ".byte 0\n");
