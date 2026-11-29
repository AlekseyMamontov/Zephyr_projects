#!/usr/bin/env python3
"""Переносит main.c проекта CAN_TFT (регистры STM32F072) в src/panel.c для Zephyr.

Использование: python3 tools/port_main.py <путь к main.c проекта> src/panel.c

Что делает: убирает тактирование/инициализацию CAN на регистрах, обработчики CEC_CAN/SysTick и
запись в mailbox bxCAN; обработчики TIM7/TIM14 превращает в panel_relay_tick()/panel_keys_tick()
(их вызывают k_timer из src/main.c); приём кадров идёт из k_msgq, отправка - через can_send().
"""
import re, sys
src, out = sys.argv[1], sys.argv[2]
s = open(src, encoding='utf-8', errors='replace').read().replace('\r', '')

def cut_func(s, header_regex):
    m = re.search(header_regex, s, re.M)
    if not m:
        print("пропуск (не найдено):", header_regex); return s
    i = s.index('{', m.start()); depth = 0; j = i
    while True:
        c = s[j]
        if c == '{': depth += 1
        elif c == '}':
            depth -= 1
            if depth == 0: break
        j += 1
    end = j + 1
    if s[end:end+1] == ';': end += 1
    return s[:m.start()] + s[end:]

for h in [r'^void SysTick_Handler\(void\)', r'^void CEC_CAN_IRQHandler\(void\)',
          r'^void init_controller_STM32F072\(void\)',
          r'^uint8_t CAN_transmit \(CAN_TxMailBox_TypeDef \*tx\)',
          r'^void Error_Handler\(void\)', r'^void assert_failed\(uint8_t \*file, uint32_t line\)']:
    s = cut_func(s, h)

# таймерные обработчики -> функции, которые вызывают k_timer
s = s.replace('void TIM7_IRQHandler(void){', 'void panel_relay_tick(void){')
s = s.replace('void TIM14_IRQHandler(){', 'void panel_keys_tick(void){')
s = re.sub(r'\n[ \t]*TIM7->SR &= ~TIM_SR_UIF;', '', s)
s = re.sub(r'\n[ \t]*TIM14->SR &= ~TIM_SR_UIF;', '', s)
# аппаратная настройка таймеров в Rele_delay_init / Keyboard_init
s = re.sub(r'\t// TIM7.*?NVIC_EnableIRQ\(TIM7_IRQn\);\n', '', s, flags=re.S)
s = re.sub(r'\n\s*/\*+\s*TIM14 \*+/.*?NVIC_EnableIRQ\(TIM14_IRQn\);\n', '\n', s, flags=re.S)

# main -> panel_main, приём из очереди Zephyr
assert 'int main(void){' in s
s = s.replace('int main(void){', 'int panel_main(void){', 1)
old = '\tinit_controller_STM32F072();// Init RCC 48Mhz, GPIOx, bxCAN\n'
assert old in s, "вызов init_controller_STM32F072 не найден"
s = s.replace(old, '', 1)
old = 'if(!read_can_buffer(TFT_CAN_module.msg_can_buffer,&can_msg)){'
assert old in s, "чтение кольцевого буфера не найдено"
s = s.replace(old, 'if(!zephyr_read_can(&can_msg)){', 1)

shim = '''#include <zephyr/kernel.h>
#include <zephyr/drivers/can.h>
#include <string.h>
#undef IDENTITY   /* макрос Zephyr; CANOpen.h переопределяет его своим значением */
#include "main.h"

extern struct k_msgq rx_msgq;
extern const struct device *const can_dev;
extern void panel_wdt_feed(void);
extern uint32_t can_id;
extern uint8_t NMT_command, NMT_status;

/* Приём кадра из очереди Zephyr. Кадры NMT (id 0) обрабатываются здесь (раньше - в обработчике CEC_CAN). */
static uint8_t zephyr_read_can(struct CAN_frame *fr){
	struct can_frame f;
	panel_wdt_feed();
	while(k_msgq_get(&rx_msgq,&f,K_MSEC(2)) == 0){
		if((f.flags & CAN_FRAME_RTR) || f.dlc == 0) continue;
		if(f.id == 0){
			if(f.dlc >= 2 && (f.data[0] == 0 || f.data[0] == can_id)){
				NMT_command = f.data[1];
				switch(NMT_command){
				case NMT_start: NMT_status = NMT_status_Operational; break;
				case NMT_pre_operational: NMT_status = NMT_status_Pre_Operational; break;
				case NMT_stop: NMT_status = NMT_status_Stopped; break;
				default: break;
				}
			}
			continue;
		}
		fr->id = f.id; fr->dlc = f.dlc; memcpy(fr->msg,f.data,8);
		return 0;
	}
	return 1;
}

/* Отправка через драйвер CAN вместо записи в регистры bxCAN (0 - принято в очередь, 1 - занято).
 * Колбэк нужен обязательно: с NULL can_send блокируется до подтверждения кадра, а без CAN-шины
 * подтверждения не будет никогда (главный цикл зависнет, IWDG перезагрузит модуль). */
static void tx_done(const struct device *d, int err, void *arg){ }

uint8_t CAN_transmit (CAN_TxMailBox_TypeDef *tx){
	struct can_frame f = { .id = tx->TIR >> 21, .dlc = tx->TDTR & 0x0F };
	uint32_t lo = tx->TDLR, hi = tx->TDHR;
	memcpy(&f.data[0],&lo,4); memcpy(&f.data[4],&hi,4);
	return can_send(can_dev,&f,K_NO_WAIT,tx_done,NULL) ? 1 : 0;
}
'''
assert '#include "main.h"' in s
s = s.replace('#include "main.h"', shim, 1)

tail = '''
/* ---------------- Zephyr: ранняя инициализация панели ----------------
 * Вызывается из src/main.c до запуска CAN: порты GPIO для TFT, адрес узла и скорость из 74HC165,
 * настройки по умолчанию. Возвращает скорость CAN в бит/с. */
uint32_t panel_early_init(void){

	RCC->AHBENR |= RCC_AHBENR_GPIOAEN | RCC_AHBENR_GPIOBEN;

	GPIOA->MODER |= 0x145555;  GPIOA->OSPEEDR |= 0x3FFFF;
	GPIOA->BSRR = pl_165 | sck_165;
	GPIOB->MODER |= 0x5540;    GPIOB->OSPEEDR |= 0xFFD5;
	GPIOB->BSRR = tft_RD|tft_WR|tft_RS|tft_CS|tft_RST;

	default_load_ram((void*)&Stanok,(void*)&defStanok,sizeof(Stanok));

	can_id = Read_addr_CAN();
	can_speed = can_id&0x80?1:0;
	can_id &= 0x7F;

	idRxPDO1 = rxPDO1 + can_id;  idRxPDO2 = rxPDO2 + can_id;
	idRxPDO3 = rxPDO3 + can_id;  idRxPDO4 = rxPDO4 + can_id;
	idTxPDO1 = txPDO1 + can_id;  idTxPDO2 = txPDO2 + can_id;
	idTxPDO3 = txPDO3 + can_id;  idTxPDO4 = txPDO4 + can_id;
	idRxSDO = rxSDO + can_id;    idTxSDO = txSDO + can_id;
	heartbroken = 0x700 + can_id;

	return can_speed ? 1000000 : 500000;
}

/* Идентификаторы для фильтров приёма (NMT и объекты из настроек), без повторов */
uint32_t panel_rx_ids(uint32_t *ids, uint32_t max){
	const uint32_t cand[] = { 0, Stanok.id_matrix, Stanok.id_punch, Stanok.id_counter,
				  Stanok.id_cylindr, Stanok.id_button };
	uint32_t n = 0;
	for(uint32_t i = 0; i < sizeof(cand)/sizeof(cand[0]); i++){
		uint32_t dup = 0;
		for(uint32_t k = 0; k < n; k++) if(ids[k] == cand[i]) dup = 1;
		if(!dup && n < max) ids[n++] = cand[i];
	}
	return n;
}

void Error_Handler(void){ while(1){} }
'''
s += tail
open(out, 'w', encoding='utf-8').write(s)
print("записан", out, "строк:", s.count('\n'))
