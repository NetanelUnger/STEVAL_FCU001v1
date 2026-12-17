#pragma once
#include <stdint.h>
static struct {
    uint32_t CR1, PSC, ARR, CCMR1, CCMR2, CCER, CCR1, CCR2, CCR3, CCR4, EGR, SR, CNT;
} timer;
#define TIM4 (&timer)
#define TIM_CR1_OPM 8u
#define TIM_CR1_CEN 1u
#define TIM_EGR_UG 1u
#define __HAL_RCC_TIM4_CLK_ENABLE()
#define __HAL_RCC_TIM4_FORCE_RESET()
#define __HAL_RCC_TIM4_RELEASE_RESET()
#define __get_PRIMASK() 0
#define __disable_irq()
#define __set_PRIMASK(v) ((void)(v))
static uint32_t ms=2000;
#define HAL_GetTick() ms
static int hci_le_rand(uint8_t *b) { for(int i=0;i<8;i++) b[i]=(uint8_t)(i+1); return 0; }
