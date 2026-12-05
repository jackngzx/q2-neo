"""Neo Now Playing & Controls subsystems:
- patch/np_modes.c: mode availability, cycling (NORMAL -> SCRUB -> SPEED -> BIGCOVER -> NORMAL),
  sync_leave, Speed wheel clamping for spoken vs music tracks, double-press Centre screen_off, and
  Return exit.
- patch/np_meta.c: format/bitrate string builder and binary FLAC STREAMINFO / WAV RIFF header
  probing, codec normalization, and per-path caching.
- patch/hold_custom.c: hold_is_np, repeat-suppressed hold_center_np + hold_center_released latch,
  modal/dialog guards in hold_play_custom, and hold_sanitize_keys."""
import ctypes as C
import struct

import pytest

from conftest import O
from test_nav_painters import CLASSIC, MODERN, Ui, g, theme

NP_MODE_NORMAL, NP_MODE_SCRUB, NP_MODE_SPEED, NP_MODE_BIGCOVER, NP_MODE_LYRICS = 0, 1, 2, 3, 4
STOP = 11  # RET_STOP

KEY_CENTER = O['KEY_CENTER']
KEY_NEXT = O['KEY_NEXT']
KEY_PREV = O['KEY_PREV']
KEY_RETURN = O['KEY_RETURN']
INPUT_KEYS = O['INPUT_KEYS']
INPUT_KEY_SIZE = O['INPUT_KEY_SIZE']
INPUT_KEY_COUNT = O['INPUT_KEY_COUNT']
INPUT_KEY_TIME = O['INPUT_KEY_TIME']


# --------------------------------------------------------------------------------------------------
# np_modes.c
# --------------------------------------------------------------------------------------------------

def test_np_mode_cycle_and_sync_leave(fw, st):
    theme(fw, MODERN)
    ui = Ui(fw)
    g(fw, 'g_backlight_status', 1)
    nav_to: list = []
    closed: list = []
    fw.mock('timer_add', lambda *_: 1)
    fw.mock('navigator_to', lambda p, *_: nav_to.append(C.string_at(p).decode()) or 0)
    fw.mock('window_close', lambda w, *_: closed.append(w) or 0)

    avail = fw.fn('np_mode_available', C.c_int, C.c_int)
    cur = fw.fn('np_mode_current', C.c_int)
    nxt = fw.fn('np_mode_next', None)
    sync_leave = fw.fn('np_mode_sync_leave', None, C.c_int)

    assert avail(NP_MODE_NORMAL) == 1 and avail(NP_MODE_SCRUB) == 1
    assert avail(NP_MODE_SPEED) == 1 and avail(NP_MODE_BIGCOVER) == 1
    assert avail(NP_MODE_LYRICS) == 0  # no lyrics loaded
    assert avail(99) == 0

    np_win = ui.window('playing_page')
    st('np_win', C.c_void_p).value = np_win.addr

    assert cur() == NP_MODE_NORMAL
    nxt()
    assert cur() == NP_MODE_SCRUB
    nxt()
    assert cur() == NP_MODE_SPEED
    nxt()
    assert cur() == NP_MODE_BIGCOVER
    assert nav_to == ['bigcover_page']

    # Simulate bigcover_page becoming top window, then cycling back to NORMAL closes it
    bc_win = ui.window('bigcover_page')
    nxt()
    assert cur() == NP_MODE_NORMAL
    assert closed == [bc_win.addr]

    # sync_leave only clears matching mode
    fw.fn('np_mode_set', None, C.c_int)(NP_MODE_SCRUB)
    sync_leave(NP_MODE_SPEED)
    assert cur() == NP_MODE_SCRUB
    sync_leave(NP_MODE_SCRUB)
    assert cur() == NP_MODE_NORMAL


def test_np_mode_speed_wheel_for_spoken_vs_music_and_return(fw, st):
    theme(fw, MODERN)
    ui = Ui(fw)
    g(fw, 'g_backlight_status', 1)
    fw.mock('timer_add', lambda *_: 1)
    speeds: list = []
    fw.mock('stock_speed_trampoline', lambda m, *_: speeds.append(m) or 0)

    np_win = ui.window('playing_page')
    st('np_win', C.c_void_p).value = np_win.addr
    mode_key = fw.fn('np_mode_key', C.c_int, C.c_void_p, C.c_uint)

    # Music track (not spoken): entering SPEED and spinning wheel consumes key without changing speed
    st('rs_spoken').value = 0
    fw.fn('np_mode_set', None, C.c_int)(NP_MODE_SPEED)
    assert mode_key(np_win.addr, KEY_NEXT) == STOP
    assert speeds == []

    # Spoken track (podcast/audiobook): wheel steps speed 0 -> 1 -> 2 -> 3 (clamped) -> 2
    st('rs_spoken').value = 1
    assert mode_key(np_win.addr, KEY_NEXT) == STOP
    assert mode_key(np_win.addr, KEY_NEXT) == STOP
    assert mode_key(np_win.addr, KEY_NEXT) == STOP
    assert mode_key(np_win.addr, KEY_NEXT) == STOP  # clamped at 3 (no extra call)
    assert mode_key(np_win.addr, KEY_PREV) == STOP
    assert speeds == [1, 2, 3, 2]
    assert g(fw, 'g_playspeed_mode') == 2

    # Return exits SPEED back to NORMAL
    assert mode_key(np_win.addr, KEY_RETURN) == STOP
    assert fw.fn('np_mode_current', C.c_int)() == NP_MODE_NORMAL
    # Return again in NORMAL passes through (returns 0)
    assert mode_key(np_win.addr, KEY_RETURN) == 0


def test_np_mode_key_guards_non_neo_and_double_center_screen_off(fw, st):
    theme(fw, CLASSIC)
    ui = Ui(fw)
    g(fw, 'g_backlight_status', 1)
    np_win = ui.window('playing_page')
    mode_key = fw.fn('np_mode_key', C.c_int, C.c_void_p, C.c_uint)
    assert mode_key(np_win.addr, KEY_CENTER) == 0  # Classic does not use Neo NP mode cycling

    # Switch to Neo: double-press Centre within DOUBLE_CLICK_MS turns screen off
    st('settings_read').value = 0
    theme(fw, MODERN)
    fw.mock('timer_add', lambda *_: 1)
    now = [1000]
    fw.mock('time_now_ms', lambda *_: now[0])
    assert mode_key(np_win.addr, KEY_CENTER) == STOP
    now[0] = 1100
    assert mode_key(np_win.addr, KEY_CENTER) == STOP
    assert fw.fn('np_mode_current', C.c_int)() == NP_MODE_NORMAL
    assert len(fw.calls('on_wm_keyup_fun')) == 1  # screen_off replays Centre release


# --------------------------------------------------------------------------------------------------
# np_meta.c
# --------------------------------------------------------------------------------------------------

@pytest.mark.parametrize('bits,rate,kbps,want', [
    (24, 96000, 1600, b'24/96  1.6 Mbps'),
    (16, 44100, 850, b'16/44.1  850 kbps'),
    (24, 192000, 0, b'24/192'),
    (0, 48000, 320, b'48 kHz  320 kbps'),
    (0, 44100, 0, b'44.1 kHz'),
    (0, 0, 320, b'320 kbps'),
    (0, 0, 1000, b'1.0 Mbps'),
    (0, 0, 1950, b'2.0 Mbps'),
])
def test_np_format_build_variants(fw, bits, rate, kbps, want):
    buf = C.create_string_buffer(64)
    ok = fw.fn('np_format_build', C.c_int, C.c_char_p, C.c_uint, C.c_int, C.c_int, C.c_int)(
        buf, 64, bits, rate, kbps
    )
    assert ok == 1 and buf.value == want


def test_np_format_build_rejects_empty_and_tiny_buffer(fw):
    buf = C.create_string_buffer(16)
    fn = fw.fn('np_format_build', C.c_int, C.c_char_p, C.c_uint, C.c_int, C.c_int, C.c_int)
    assert fn(buf, 16, 0, 0, 0) == 0
    assert fn(buf, 4, 24, 96000, 1600) == 0
    assert fn(None, 16, 24, 96000, 1600) == 0


def test_np_format_probe_parses_flac_wav_normalizes_exts_and_caches(fw):
    # Minimal 42-byte FLAC STREAMINFO header: 96000 Hz, 2ch, 24-bit
    flac = bytearray(42)
    flac[0:4] = b'fLaC'
    flac[4] = 0x00  # STREAMINFO block type 0
    v = (96000 << 12) | (1 << 9) | (23 << 4)
    struct.pack_into('>I', flac, 18, v)

    # Minimal 36-byte WAV header: 44100 Hz, 16-bit
    wav = bytearray(36)
    wav[0:4], wav[8:12], wav[12:16] = b'RIFF', b'WAVE', b'fmt '
    struct.pack_into('<I', wav, 24, 44100)
    struct.pack_into('<H', wav, 34, 16)

    blobs = {b'/mnt/mmc/hi.flac': bytes(flac), b'/mnt/mmc/cd.wav': bytes(wav)}
    opens: list = []
    open_fds: dict = {}

    def fake_open(path, flags, *_):
        p = C.string_at(path)
        opens.append(p)
        if p not in blobs:
            return -1
        fd = 10 + len(opens)
        open_fds[fd] = blobs[p]
        return fd

    def fake_read(fd, dst, n, *_):
        data = open_fds.get(fd, b'')[:n]
        C.memmove(dst, data, len(data))
        return len(data)

    fw.mock('fw_open', fake_open)
    fw.mock('fw_read', fake_read)
    fw.mock('fw_close', lambda fd, *_: open_fds.pop(fd, None) and 0)

    probe = fw.fn('np_format_probe', C.c_int, C.c_char_p, C.POINTER(C.c_char_p), C.POINTER(C.c_char_p))
    codec, detail = C.c_char_p(), C.c_char_p()

    assert probe(b'/mnt/mmc/hi.flac', C.byref(codec), C.byref(detail)) == 1
    assert codec.value == b'FLAC' and detail.value == b'24/96'
    assert len(opens) == 1

    # Second call with same path hits cache without reopening file
    assert probe(b'/mnt/mmc/hi.flac', C.byref(codec), C.byref(detail)) == 1
    assert len(opens) == 1

    # WAV header
    assert probe(b'/mnt/mmc/cd.wav', C.byref(codec), C.byref(detail)) == 1
    assert codec.value == b'WAV' and detail.value == b'16/44.1'

    # Extension normalization: .m4b -> AAC, .dsf -> DSD
    assert probe(b'/mnt/mmc/book.m4b', C.byref(codec), C.byref(detail)) == 1
    assert codec.value == b'AAC'
    assert probe(b'/mnt/mmc/sacd.dsf', C.byref(codec), C.byref(detail)) == 1
    assert codec.value == b'DSD'


# --------------------------------------------------------------------------------------------------
# hold_custom.c
# --------------------------------------------------------------------------------------------------

def test_hold_center_np_suppresses_repeat_and_swallows_release_once(fw):
    theme(fw, MODERN)
    ui = Ui(fw)
    g(fw, 'g_backlight_status', 1)
    ui.window('playing_page')

    # Simulate AWTK input_device_status holding KEY_CENTER at timestamp 0x12345678
    ids = C.create_string_buffer(INPUT_KEYS + INPUT_KEY_COUNT * INPUT_KEY_SIZE)
    struct.pack_into('<i', ids, INPUT_KEYS, KEY_CENTER)
    struct.pack_into('<Q', ids, INPUT_KEYS + INPUT_KEY_TIME, 0x12345678)
    fw.mock('window_manager_get_input_device_status', lambda *_: C.addressof(ids))

    opened: list = []
    fw.mock('window_create', lambda p, x, y, w, h, *_: opened.append(ui.window('')) or opened[-1].addr)
    fw.mock('list_view_create', lambda p, x, y, w, h, *_: ui.add('list_view', ui.nodes[p], (x, y, w, h)).addr)

    hold_np = fw.fn('hold_center_np', C.c_int)
    released = fw.fn('hold_center_released', C.c_int)

    assert hold_np() == 1 and len(opened) == 1
    # Repeat long-press event with same timestamp is swallowed without re-opening Options
    ui.window('playing_page')
    assert hold_np() == 1 and len(opened) == 1

    # Release matching the handled hold is swallowed once, then cleared
    assert released() == 1
    assert released() == 0


@pytest.mark.parametrize('name,kind', [
    ('confirminfo_dialog', 'window'),
    ('autoshutdown_dialog', 'window'),
    ('tidal_confirminfo_dialog', 'window'),
    ('statusbar_dialog', 'window'),
    ('volume_dialog', 'dialog'),
])
def test_hold_play_custom_ignores_modals_dialogs_and_quick_settings(fw, name, kind):
    theme(fw, MODERN)
    ui = Ui(fw)
    g(fw, 'g_backlight_status', 1)
    win = ui.window(name, kind=kind)
    assert fw.fn('hold_play_custom', C.c_int, C.c_void_p)(win.addr) == 0


def test_hold_sanitize_keys_clears_only_stale_empty_slots(fw):
    ids = C.create_string_buffer(INPUT_KEYS + INPUT_KEY_COUNT * INPUT_KEY_SIZE)
    # Slot 0: key=0, emitted=1 (stale) -> must be wiped
    struct.pack_into('<ii', ids, INPUT_KEYS, 0, 1)
    # Slot 1: key=0, abort=1 at +0x10 (stale) -> must be wiped
    struct.pack_into('<b', ids, INPUT_KEYS + INPUT_KEY_SIZE + 0x10, 1)
    # Slot 2: active key=KEY_CENTER, emitted=1 -> must be preserved
    slot2 = INPUT_KEYS + 2 * INPUT_KEY_SIZE
    struct.pack_into('<ii', ids, slot2, KEY_CENTER, 1)

    fw.mock('window_manager_get_input_device_status', lambda *_: C.addressof(ids))
    fw.fn('hold_sanitize_keys', None)()

    assert struct.unpack_from('<ii', ids, INPUT_KEYS) == (0, 0)
    assert ids[INPUT_KEYS + INPUT_KEY_SIZE + 0x10] == b'\x00'
    assert struct.unpack_from('<ii', ids, slot2) == (KEY_CENTER, 1)
