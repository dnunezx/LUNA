.section .rodata
.balign 128
.global vmcShellData
vmcShellData:
.incbin "memory-cards.t8z"
vmcShellEnd:
.balign 4
.global vmcShellSize
vmcShellSize:
.word vmcShellEnd-vmcShellData
