#!/usr/bin/env python3
"""Checks tft_write_char: the byte stream on the bus per WR pulse must match the reference (for each pixel the
high and low byte of the glyph or background colour), including the fast path (MSB == LSB for both colours).
The function is taken from src/ui/tft_panel_8bit.h, GPIOB->BRR / BSRR accesses are replaced by stubs."""
import re, subprocess, sys, os, tempfile
here = os.path.dirname(os.path.abspath(__file__))
hdr = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, '..', '..', 'src', 'ui', 'tft_panel_8bit.h')
s = open(hdr, encoding='utf-8', errors='replace').read().replace('\r', '')
def grab(sig):
    i = s.index(sig); j = s.index("{", i); d = 0
    while True:
        if s[j] == '{': d += 1
        elif s[j] == '}':
            d -= 1
            if d == 0: break
        j += 1
    f = s[i:j+1]
    f = re.sub(r"GPIOB->BRR\s*=\s*tft_WR;", "WR_LOW();", f)
    f = re.sub(r"GPIOB->BSRR\s*=\s*tft_WR;", "WR_HIGH();", f)
    assert "GPIOB" not in f
    return f
func = "\n".join(grab(x) for x in ["void tft_write_char_fast (struct tft_window *window,uint8_t symvol)",
                                  "void tft_write_char (struct tft_window *window,uint8_t symvol)"])
# viewer label colours must have equal bytes (otherwise the labels are drawn on the slow path)
for n in ("ID","D"):
    hi = re.search(r"#define VIEW_CAN_COLOR_%s_HI\s+(0x[0-9A-Fa-f]+)" % n, s).group(1)
    lo = re.search(r"#define VIEW_CAN_COLOR_%s_LO\s+(0x[0-9A-Fa-f]+)" % n, s).group(1)
    if int(hi,16) != int(lo,16): print("  цвет метки %s: байты не равны (%s, %s) - быстрый путь не сработает" % (n,hi,lo)); sys.exit(1)
src = r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static uint8_t TFT_BUS_VAR; static int wr_low; static int bad_edges; static uint8_t out[8192]; static int nout;
#define TFT_BUS TFT_BUS_VAR
#define WR_LOW()  do{ if(wr_low) bad_edges++; wr_low = 1; }while(0)
#define WR_HIGH() do{ if(!wr_low) bad_edges++; wr_low = 0; if(nout < (int)sizeof(out)) out[nout++] = TFT_BUS_VAR; }while(0)
struct tft_window { uint16_t color_font, color_background; const uint8_t* font; };
''' + func + r'''
static inline void tft_put_char(struct tft_window *window,uint8_t symvol){
	if(((window->color_font ^ (window->color_font >> 8)) | (window->color_background ^ (window->color_background >> 8))) & 0xFF)
		tft_write_char(window, symvol);
	else
		tft_write_char_fast(window, symvol);
}
int main(void){
  /* 16x24 font (2 bytes per row) with a non-uniform pattern, 2 characters */
  static uint8_t font[2 + 2*24*2*2]; font[0]=16; font[1]=24;
  for(int k=2;k<(int)sizeof(font);k++) font[k] = (uint8_t)(k*37 ^ (k>>2)*11);
  uint16_t fc[] = {0xFFFF,0x0000,0x4A4A,0xF800,0x00FF,0x1234,0xB5B5};
  uint16_t bc[] = {0x0000,0xFFFF,0x0909,0x001F,0xFF00,0x4A4A,0x0128};
  int bad = 0;
  for(unsigned a=0;a<7;a++) for(unsigned b=0;b<7;b++) for(int sym=0;sym<2;sym++){
    struct tft_window w = { fc[a], bc[b], font };
    nout = 0; bad_edges = 0; wr_low = 0; TFT_BUS_VAR = 0x5A;
    tft_put_char(&w, sym);
    int fastcol = ((fc[a]>>8)==(fc[a]&0xFF) && (bc[b]>>8)==(bc[b]&0xFF));
    if(fastcol){ nout=0; bad_edges=0; wr_low=0; TFT_BUS_VAR=0x5A; tft_write_char_fast(&w, sym); }   /* directly, when the condition holds */
    else        { nout=0; bad_edges=0; wr_low=0; TFT_BUS_VAR=0x5A; tft_write_char(&w, sym); }       /* generic path always */
    int ok = (nout == 24*16*2) && bad_edges == 0 && wr_low == 0;
    const uint8_t* g = font + 2 + sym*24*2;
    int k = 0;
    for(int row=0; ok && row<24; row++) for(int l=0; ok && l<2; l++){ uint8_t data = *g++;
      for(int bit=0; ok && bit<8; bit++){
        uint16_t c = (data & (0x80>>bit)) ? fc[a] : bc[b];
        ok = out[k] == (c>>8) && out[k+1] == (c&0xFF); k += 2; } }
    if(!ok){ printf("  шрифт 0x%04X фон 0x%04X символ %d: неверный поток (импульсов %d)\n", fc[a], bc[b], sym, nout); bad++; }
  }
  printf("CHAR: %s\n", bad ? "ТЕСТ НЕ ПРОЙДЕН" : "ТЕСТ ПРОЙДЕН");
  return bad ? 1 : 0;
}
'''
with tempfile.TemporaryDirectory() as t:
    c = os.path.join(t, 't.c'); open(c, 'w').write(src)
    subprocess.check_call(['gcc', '-O1', '-Wall', '-o', os.path.join(t, 't'), c])
    sys.exit(subprocess.call([os.path.join(t, 't')]))
