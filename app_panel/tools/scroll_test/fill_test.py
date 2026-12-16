#!/usr/bin/env python3
"""Checks tft_fast_fill_window: the bytes put on the bus per WR pulse must be
MSB, LSB, MSB, LSB... for any colour (including MSB == LSB, where the bus is set once).
The function is taken from src/ui/tft_panel_8bit.h; GPIOB->BRR / BSRR accesses are replaced by stub calls."""
import re, subprocess, sys, os, tempfile
here = os.path.dirname(os.path.abspath(__file__))
hdr = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, '..', '..', 'src', 'ui', 'tft_panel_8bit.h')
s = open(hdr, encoding='utf-8', errors='replace').read().replace('\r', '')
i = s.index("void tft_fast_fill_window(uint16_t color, uint32_t size)")
j = s.index("{", i); d = 0
while True:
    if s[j] == '{': d += 1
    elif s[j] == '}':
        d -= 1
        if d == 0: break
    j += 1
func = s[i:j+1]
func = re.sub(r"GPIOB->BRR\s*=\s*tft_WR;", "WR_LOW();", func)
func = re.sub(r"GPIOB->BSRR\s*=\s*tft_WR;", "WR_HIGH();", func)
assert "GPIOB" not in func, "в функции остались обращения к GPIOB, заглушки не покрывают"
src = r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static uint8_t TFT_BUS_VAR; static int wr_low; static int bad_edges; static uint8_t out[4096]; static int nout;
#define TFT_BUS TFT_BUS_VAR
#define WR_LOW()  do{ if(wr_low) bad_edges++; wr_low = 1; }while(0)
#define WR_HIGH() do{ if(!wr_low) bad_edges++; wr_low = 0; if(nout < (int)sizeof(out)) out[nout++] = TFT_BUS_VAR; }while(0)
''' + func + r'''
int main(void){
  uint16_t colors[] = {0x0000,0xFFFF,0x4A4A,0xB5B5,0x0909,0xE0E0,0x0128,0xF800,0xFFE0,0x00FF,0xFF00,0x1234,0x0100,0x0302,0x0001,0x8000};
  int bad = 0;
  for(unsigned c = 0; c < sizeof(colors)/2; c++){
    for(uint32_t size = 0; size <= 40; size += (size < 5 ? 1 : 17)){
      nout = 0; bad_edges = 0; wr_low = 0; TFT_BUS_VAR = 0x5A;
      tft_fast_fill_window(colors[c], size);
      int ok = (nout == (int)(2*size)) && bad_edges == 0 && wr_low == 0;
      for(int k = 0; ok && k < nout; k++) ok = (out[k] == ((k & 1) ? (colors[c] & 0xFF) : (colors[c] >> 8)));
      if(!ok){ printf("  цвет 0x%04X, пикселей %u: неверный поток (импульсов %d, ожидалось %u, ошибок фронтов %d)\n", colors[c], size, nout, 2*size, bad_edges); bad++; }
    }
  }
  puts(bad ? "FILL: ТЕСТ НЕ ПРОЙДЕН" : "FILL: ТЕСТ ПРОЙДЕН"); return bad ? 1 : 0;
}
'''
with tempfile.TemporaryDirectory() as td:
    c = os.path.join(td, 't.c'); open(c, 'w').write(src)
    subprocess.check_call(['gcc', '-O1', '-Wall', '-o', os.path.join(td, 't'), c])
    r = subprocess.run([os.path.join(td, 't')], capture_output=True, text=True)
    print(r.stdout.strip()); sys.exit(r.returncode)
