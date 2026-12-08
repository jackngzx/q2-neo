"""The FLAC fast paths for the pinned V1.39 player: all of them, or none (--stock-flac)."""

SOURCES = ('flac_sync.c', 'flac_lpc.c', 'flac_output.c')
EXPORTS = ('flac_sync_check', 'flac_lpc32', 'flac_lpc64',
           'flac_output_s16i', 'flac_output_s32i', 'flac_output_s16p', 'flac_output_s32p')
SYNC_CALLS = (0x5b77f4, 0x5b78a8, 0x5b7a90, 0x5b7af0, 0x5b7b60)
# (export, lui address/stock word, addiu address/stock word). Preserve the
# original function entries, which remain callable fallbacks.
POINTERS = (
    ('flac_lpc32', 0x40a1dc, 0x3c02005c, 0x40a1e4, 0x2442bd0c),
    ('flac_lpc64', 0x40a1ec, 0x3c02005c, 0x40a1f0, 0x2442be8c),
    ('flac_output_s16i', 0x40a2b4, 0x3c02005c, 0x40a2b8, 0x244291d0),
    ('flac_output_s32i', 0x40a24c, 0x3c02005c, 0x40a250, 0x2442a068),
    ('flac_output_s16p', 0x40a2e8, 0x3c02005c, 0x40a2ec, 0x24429ef0),
    ('flac_output_s32p', 0x40a280, 0x3c02005c, 0x40a284, 0x2442bb8c),
)


def patch_words(on, symbols):
    from build import jal
    if not on:
        return ()
    words = [(a, 0x0c10adc4, jal(symbols['flac_sync_check'])) for a in SYNC_CALLS]
    for symbol, hi, old_hi, lo, old_lo in POINTERS:
        target = symbols[symbol]
        words.extend(((hi, old_hi, 0x3c020000 | (target >> 16)),
                      (lo, old_lo, 0x34420000 | (target & 0xffff))))
    return tuple(words)
