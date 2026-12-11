// SPDX-License-Identifier: GPL-2.0-only
    .section .rodata.seedswap_standin_nso, "a"
    .balign 16
    .global seedswap_standin_nso
seedswap_standin_nso:
    .incbin "standin/standin.nso"
    .global seedswap_standin_nso_end
seedswap_standin_nso_end:
