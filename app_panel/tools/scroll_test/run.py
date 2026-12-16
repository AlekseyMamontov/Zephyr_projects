#!/usr/bin/env python3
"""Checks hardware scrolling on a display model (from the R61581 / ILI9488 datasheets, commands 33h and 37h).
Takes the real code from src/ui/tft_panel_8bit.h, substitutes stubs for the hardware, compiles with gcc and runs.
Usage: python3 tools/scroll_test/run.py [path to tft_panel_8bit.h]"""
import re, subprocess, sys, os
here = os.path.dirname(os.path.abspath(__file__))
hdr = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, '..', '..', 'src', 'ui', 'tft_panel_8bit.h')
s = open(hdr, encoding='utf-8', errors='replace').read().replace('\r', '')
def block(header):
    i = s.index(header); j = s.index('{', i); d = 0
    while True:
        if s[j] == '{': d += 1
        elif s[j] == '}':
            d -= 1
            if d == 0:
                k = j + 1
                if s[k:k+1] == ';': k += 1
                return s[i:k]
        j += 1
parts = [block("struct tft_window {"), "#define TFT_LINES 480"]
for h in ["void tft_set_window(struct tft_window* win)", "void tft_fast_clear(struct tft_window* win)",
          "static inline uint16_t tft_scroll_rows(", "static inline uint16_t tft_scroll_y(",
          "void tft_scroll_enable(", "void tft_scroll_disable(", "static inline void tft_scroll_shift(", "void tft_scroll_line(", "void tft_scroll_next(",
          "void tft_terminal_print(struct tft_window *window,uint8_t symvol)",
          "void tft_print_utf8 (struct tft_window *window,uint8_t* buf)",
          "void tft_terminal_aprint(struct tft_window *window,uint8_t symvol,uint8_t asymvol)",
          ]:
    parts.append(block(h))
# widgets: structures, byte-code command codes, the tft_print_widget interpreter and the frame viewer widget - all from the project
wsrc = open(os.path.join(os.path.dirname(hdr), 'tft_widgets.h'), encoding='utf-8', errors='replace').read()
m = re.search(r"screen_view_can_line\[VIEW_CAN_LINE_SIZE\]\s*=\s*\{([^}]*)\}", wsrc)
init_line = "#define VIEW_CAN_LINE_INIT " + m.group(1).replace('\n', ' ')   # same content as in the project
parts.insert(1, block("struct tft_widget {"))
parts.insert(2, block("struct tft_screen{"))
parts.insert(3, block("struct TFT_panel {"))
parts.insert(4, s[s.index("#define FUNC 0x1b"):s.index("void tft_print_widget(")])
parts.insert(5, init_line)
i0 = s.index("struct\nw_view_can_frame{"); parts.insert(5, s[i0:s.index("};", i0)+2])
for h2 in ["void tft_print_widget(struct TFT_panel* panel, uint8_t num)", "static inline uint8_t tft_hex(", "void widget_print_view_can(void* str)"]:
    parts.append(block(h2))
src = open(os.path.join(here, 'head.c.in'), encoding='utf-8').read() + "\n\n".join(parts) + "\n\n" + \
      open(os.path.join(here, 'tail.c.in'), encoding='utf-8').read()
out_c = '/tmp/scroll_test.c'; out_bin = '/tmp/scroll_test'
open(out_c, 'w', encoding='utf-8').write(src)
subprocess.run(['gcc', '-O0', '-w', '-o', out_bin, out_c], check=True)
r = subprocess.run([out_bin]); sys.exit(r.returncode)
