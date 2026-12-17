#pragma once
extern uint8_t flash_mem[2][65536];
extern const uint8_t mock_key[32];
#undef UPDATE_KEY
#define UPDATE_KEY mock_key
#define DATA(s) (flash_mem[(s)==SLOT_B])
#define FOOTER(s) ((Footer *)(DATA(s)+IMAGE_LIMIT))
extern uint32_t ticks;
#define HAL_GetTick() ticks
void NVIC_SystemReset(void);
int hci_le_rand(uint8_t *);
int mock_program(uint32_t address,const uint8_t *bytes,unsigned count);
int mock_erase(void);
void mock_feed(void);
