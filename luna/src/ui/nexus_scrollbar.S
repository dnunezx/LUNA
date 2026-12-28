/* Nexus /bn/data/tex/scrbar{1,2,3}.tm2. Keep the original PSMT8 indices
 * and CSM1 palettes. Pad the row pitch and DMA blocks at assembly time. */
    .section .rodata
    .macro scrollbar name, file, width, height, stride, rows
    .balign 128
    .global \name
\name:
    .set offset, 64
    .rept \height
    .incbin "\file", offset, \width
    .zero \stride - \width
    .set offset, offset + \width
    .endr
    .zero (\rows - \height) * \stride
    .incbin "\file", (offset + 15) & -16, 1024
    .endm

    scrollbar nexusBarGlow, scrbar1.tm2, 68, 242, 80, 248
    scrollbar nexusBarRail, scrbar2.tm2, 15, 261, 16, 264
    scrollbar nexusBarThumb, scrbar3.tm2, 7, 20, 16, 24
