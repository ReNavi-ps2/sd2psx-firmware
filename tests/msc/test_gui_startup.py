"""Run the built ARM GUI initialization and first splash/USB draws in Unicorn.

Usage: python test_gui_startup.py build/sd2psx.elf
Requires unicorn and pyelftools. Hardware, settings, and RP2040 ROM helpers are
stubbed; LVGL, its allocator, and rendering execute from the actual ELF.
This catches GUI heap exhaustion, not physical device startup failures.
"""
import sys,struct
from collections import deque
from elftools.elf.elffile import ELFFile
from unicorn import Uc,UC_ARCH_ARM,UC_MODE_THUMB,UC_MODE_MCLASS,UC_HOOK_CODE
from unicorn.arm_const import *
f=ELFFile(open(sys.argv[1],'rb')); syms={s.name:s['st_value']&~(s['st_info']['type']=='STT_FUNC') for s in f.get_section_by_name('.symtab').iter_symbols() if s['st_value']}
u=Uc(UC_ARCH_ARM,UC_MODE_THUMB|UC_MODE_MCLASS)
u.mem_map(0x10000000,0x1000000);u.mem_map(0x20000000,0x50000);u.mem_map(0x30000000,0x1000)
for s in f.iter_segments():
 if s['p_type']=='PT_LOAD' and s['p_filesz']:u.mem_write(s['p_vaddr'],s.data())
u.reg_write(UC_ARM_REG_SP,0x20042000-16);u.reg_write(UC_ARM_REG_LR,0x30000001)
R=[UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3]
def reg(i):return u.reg_read(R[i])
def ret(v=0):u.reg_write(UC_ARM_REG_R0,v&0xffffffff);u.reg_write(UC_ARM_REG_PC,u.reg_read(UC_ARM_REG_LR))
def cstr(a):
 b=bytearray()
 while a and len(b)<500:
  c=u.mem_read(a,1)[0];a+=1
  if not c:break
  b.append(c)
 return b.decode(errors='replace')
hooks={}
def put(names,fn):
 for n in names:
  if n in syms:hooks[syms[n]]=fn
put(['__wrap___clzl','__clzsi2'],lambda:ret(32-reg(0).bit_length()))
put(['__wrap___ctzsi2'],lambda:ret((reg(0)&-reg(0)).bit_length()-1 if reg(0) else 32))
def signed_div():
 a,b=reg(0),reg(1)
 a=a if a<2**31 else a-2**32;b=b if b<2**31 else b-2**32
 q=int(a/b);u.reg_write(UC_ARM_REG_R1,(a-q*b)&0xffffffff);ret(q)
put(['__wrap___aeabi_idiv'],signed_div)
put(['oled_init','oled_is_powered_on'],lambda:ret(1))
put(['oled_show','input_flip','splash_init','buffered_printf','oled_update_last_action_time'],lambda:ret())
frame = bytearray(128 * 64)
def write_pixels():
    x, y, width, height = (reg(i) for i in range(4))
    source = struct.unpack('<I', u.mem_read(u.reg_read(UC_ARM_REG_SP), 4))[0]
    assert width * height <= 128 * 16
    assert x + width <= 128 and y + height <= 64
    pixels = u.mem_read(source, width * height)
    for row in range(height):
        offset = (y + row) * 128 + x
        frame[offset:offset + width] = bytes(bool(p) for p in pixels[row * width:(row + 1) * width])
    ret()
put(['oled_write_pixels'], write_pixels)
now_us = 1
def time_return():
 u.reg_write(UC_ARM_REG_R1, 0)
 ret(now_us)
put(['time_us_64','get_absolute_time'],time_return)
for n in syms:
 if n.startswith('settings_get_'):put([n],lambda:ret(0))
for n in ('settings_get_usb_mode', 'settings_get_mca_enabled'):
    hooks.pop(syms[n], None)
put(['multicore_lockout_victim_is_initialized', 'wear_leveling_write', 'settings_serialize'], lambda:ret())
put(['settings_get_ps2_cardsize'],lambda:ret(8))
put(['sd_get_CID'],lambda:(u.mem_write(reg(0),bytes(16)),ret(reg(0))))
put(['__wrap_memset','memset'],lambda:(u.mem_write(reg(0),bytes([reg(1)&255])*reg(2)),ret(reg(0))))
put(['__wrap_memcpy','memcpy','__wrap___aeabi_memcpy'],lambda:(u.mem_write(reg(0),bytes(u.mem_read(reg(1),reg(2)))),ret(reg(0))))
put(['__wrap___aeabi_uidiv','__aeabi_uidiv'],lambda:ret(reg(0)//reg(1)))
def divmod_hook():
 a,b=reg(0),reg(1)
 u.reg_write(UC_ARM_REG_R1,a%b);ret(a//b)
put(['__wrap___aeabi_uidivmod','__aeabi_uidivmod'],divmod_hook)
def long_divmod_hook():
 a,b=reg(0)|reg(1)<<32,reg(2)|reg(3)<<32
 q,rest=divmod(a,b)
 u.reg_write(UC_ARM_REG_R2,rest&0xffffffff);u.reg_write(UC_ARM_REG_R3,rest>>32)
 u.reg_write(UC_ARM_REG_R1,q>>32);ret(q)
put(['__wrap___aeabi_uldivmod','__aeabi_uldivmod'],long_divmod_hook)
def log():
    fmt = struct.unpack('<I', u.mem_read(u.reg_read(UC_ARM_REG_SP), 4))[0]
    print('LVGL:', cstr(reg(3)), cstr(fmt), flush=True)
    ret()
put(['_lv_log_add'], log)
trace = deque(maxlen=20)
last = None
repeat = 0
returned = False
rev = {v:k for k,v in syms.items()}
def step(uc, address, size, data):
    global last, repeat, returned
    if address == 0x30000000:
        returned = True
        u.emu_stop()
        return
    if address in hooks:
        hooks[address]()
        return
    if address in rev:
        trace.append(rev[address])
    repeat = repeat + 1 if address == last else 0
    last = address
    if repeat > 100:
        raise AssertionError(f'Firmware halted at {address:#x}: {list(trace)}')
u.hook_add(UC_HOOK_CODE, step)
def call(name, *args):
    global returned
    returned = False
    for i, value in enumerate(args):
        u.reg_write(R[i], value)
    u.reg_write(UC_ARM_REG_LR, 0x30000001)
    u.emu_start(syms[name] | 1, 0, count=90000000)
    assert returned, f'{name} did not return: {list(trace)}'
    return reg(0)
def heap(label):
    call('lv_mem_monitor', 0x20044000)
    values = struct.unpack('<6I2B', u.mem_read(0x20044000, 26))
    print(f'{label}: free={values[2]} largest={values[3]} bytes', flush=True)

call('gui_init')
heap('GUI initialized')
widget = struct.unpack('<I', u.mem_read(syms['splash_image'], 4))[0]
source = call('lv_img_get_src', widget)
screen = call('lv_obj_get_screen', widget)
pixels = bytes(u.mem_read(syms['splash_img'], 1032))
call('lv_tick_inc', 1000)
call('lv_timer_handler')
heap('Splash rendered')
# Select through real LVGL event handlers, including reselecting PS3 MCA.
menu_screen = struct.unpack('<I', u.mem_read(syms['scr_menu'], 4))[0]
def object_ptr(name):
    return struct.unpack('<I', u.mem_read(syms[name], 4))[0]
def label_rows(obj):
    if call('lv_obj_check_type', obj, syms['lv_label_class']):
        yield cstr(call('lv_label_get_text', obj)).lstrip('> '), call('lv_obj_get_parent', obj)
    for index in range(call('lv_obj_get_child_cnt', obj)):
        yield from label_rows(call('lv_obj_get_child', obj, index))
usb_row = call('lv_obj_get_parent', object_ptr('lbl_usb_mode'))
def choose_usb(name):
    call('lv_event_send', usb_row, 7, 0)  # LV_EVENT_CLICKED
    call('lv_event_send', dict(label_rows(object_ptr('option_page')))[name], 7, 0)
call('lv_disp_load_scr', menu_screen)
for name, enabled in [('Normal', False), ('PS3', True), ('PS3', True), ('Normal', False), ('PS3', True)]:
    choose_usb(name)
    assert bool(call('settings_get_mca_enabled')) == enabled
    assert call('settings_get_usb_mode', 1) == enabled
    call('gui_menu_collect')
choose_usb('Mass')
assert call('settings_get_usb_mode', 1) == 2
assert call('settings_get_usb_mode', 0) == 1
assert call('settings_get_mca_enabled')
heap('USB icon rendered')
assert call('lv_disp_get_scr_act', 0) == screen
assert call('lv_img_get_src', widget) == source
usb_pixels = bytes(u.mem_read(syms['splash_img'], 1032))
assert usb_pixels != pixels
assert frame == bytes((p >> bit) & 1 for p in usb_pixels[8:] for bit in range(7, -1, -1))
call('settings_set_usb_mode', call('settings_get_usb_mode', 0))
call('gui_usb_storage', 0)
# Normal GUI refresh reloads the card image into the same buffer after remount.
def read_card_image():
    u.mem_write(reg(0), pixels)
    ret(1)
put(['card_config_read_image'], read_card_image)
call('splash_update_current', 0, 0, 1)
assert bytes(u.mem_read(syms['splash_img'], 1032)) == pixels
assert call('lv_img_get_src', widget) == source
call('lv_refr_now', 0)
heap('Normal screen restored')
call('settings_set_usb_mode', 2)
call('gui_usb_storage', 1)
assert call('lv_disp_get_scr_act', 0) == screen
call('settings_set_usb_mode', call('settings_get_usb_mode', 0))
call('gui_usb_storage', 0)
call('splash_update_current', 0, 0, 1)
assert call('lv_img_get_src', widget) == source
assert bytes(u.mem_read(syms['splash_img'], 1032)) == pixels
print('GUI startup, USB menu selection, shared screen and image restoration passed')

# The main and OpenGate boot screens, drawn by the real gui_task().
TEXT, NAME = 0x20044100, b'A Long Game Title That Scrolls\0'
boot = (0, 0, 0, b'', b'')
def boot_status():
    view, percent, tenths, detail, hint = boot
    u.mem_write(TEXT, detail.ljust(32, b'\0') + hint.ljust(32, b'\0'))
    u.mem_write(reg(0), struct.pack('<B3xiIII', view, percent, tenths, TEXT, TEXT + 32))
    ret()
put(['opengate_builtin_status'], boot_status)
put(['settings_get_mode'], lambda: ret(1))  # MODE_PS2
put(['card_config_get_max_channels'], lambda: ret(8))
put(['card_config_read_channel_name'],
    lambda: (u.mem_write(reg(3), NAME), ret()))
put(['splash_update_current', 'ssd1306_contrast', 'oled_task'], lambda: ret())
def show(label, *state):
    global now_us, boot
    boot = state or (0, 0, 0, b'', b'')
    for _ in range(4):
        now_us += 50_000
        call('gui_task')
    heap(label)
    return bytes(frame)
now_us = 4_000_000
u.mem_write(syms['splash_game_image_available'], b'\0')
call('gui_request_refresh')
frames = [show('Main screen'), show('Boot: waiting', 1, 0, 0, b'', b''), show('Boot: loading', 2, 40, 0, b'', b''),
          show('Boot: started', 3, 0, 19, b'', b''), show('Boot: failed', 4, 0, 0, b'Copy BB_MMCE.ELF', b'to PSBBN/ on SD')]
assert all(any(f) for f in frames) and len(set(frames)) == 5
assert call('lv_disp_get_scr_act', 0) == object_ptr('scr_boot')
show('Main screen again')
assert call('lv_disp_get_scr_act', 0) == object_ptr('scr_main')
print('Main and OpenGate boot screens passed')

# The card list with the most folders it can hold, and the saves of a generated PS1 card.
import subprocess, tempfile, pathlib
MODE = 1
put(['settings_get_mode'], lambda: ret(MODE))
NAME_AT = 0x20044200
def folders():
    visit, arg = reg(1), reg(2)
    names = [b'BOOT', b'Card2', b'Card1'] + [b'SLUS-%05d' % n for n in range(300)]
    back, sp, keep = u.reg_read(UC_ARM_REG_LR), u.reg_read(UC_ARM_REG_SP), [u.reg_read(r) for r in SAVED]
    state['folders'] = [names, visit, arg, back, sp, keep]
    next_folder()
SAVED = [UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7, UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11]
state = {}
def next_folder():
    names, visit, arg, back, sp, keep = state['folders']
    if names:
        u.mem_write(NAME_AT, names.pop(0) + b'\0')
        u.reg_write(R[0], NAME_AT); u.reg_write(R[1], arg)
        u.reg_write(UC_ARM_REG_LR, 0x30000101)   # the hook below continues the loop
        u.reg_write(UC_ARM_REG_PC, visit)
    else:
        u.reg_write(UC_ARM_REG_LR, back); ret()
def folder_done():
    if not reg(0):
        state['folders'][0].clear()
    next_folder()
hooks[0x30000100] = folder_done
put(['for_each_card_folder'], folders)
heap_top = [0x20046000]
def allocate():
    at = heap_top[0]; heap_top[0] += reg(0) + 7 & ~7; ret(at)
put(['__wrap_malloc', 'malloc'], allocate)
put(['__wrap_free', 'free'], lambda: ret())
put(['settings_get_ps1_maxcardidx', 'settings_get_ps2_maxcardidx'], lambda: ret(0))
put(['card_config_read_channel_name'], lambda: (u.mem_write(reg(3), b'\0'), ret()))
def key(code):
    call('lv_group_send_data', call('lv_group_get_default'), code)
call('gui_menu_open_cards')
first = show('Cards')
assert call('lv_disp_get_scr_act', 0) == object_ptr('scr_cards')
count = object_ptr('card_count')
assert count == 251, count
with tempfile.TemporaryDirectory() as where:
    subprocess.run([sys.executable, '-I', str(pathlib.Path(__file__).parents[1] / 'saves/make_cards.py'), where], check=True)
    image = (pathlib.Path(where) / 'ps1.mcd').read_bytes()
put(['ps1_cardman_read_sector'], lambda: (u.mem_write(reg(1), image[reg(0) * 128:reg(0) * 128 + 128]), ret(0)))
MODE = 0
call('gui_menu_open_saves')
saves = show('Saves')
assert call('lv_disp_get_scr_act', 0) == object_ptr('scr_saves')
assert object_ptr('save_count') == 3 and len({first, saves, frames[0]}) == 3
u.mem_write(syms['active'], bytes(4))  # as after Back
call('gui_request_refresh')
show('PS1 main screen')
assert call('lv_disp_get_scr_act', 0) == object_ptr('scr_main')
assert not object_ptr('scr_cards') and not object_ptr('scr_saves')
print('Card list and saves passed')
