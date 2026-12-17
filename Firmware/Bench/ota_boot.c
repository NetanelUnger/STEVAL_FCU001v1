/* Wired installation only, sector 0. Runs from reset at the HSI defaults. */
#include "stm32f4xx.h"
#include "ota.h"
#include "ota_keys.h"

/* No C runtime or RAM data section in the loader. */
void mbedtls_platform_zeroize(void *p,size_t n){
    volatile uint8_t *q=p;
    while(n--)*q++=0;
}

static void fail(void){for(;;)__WFI();}
static void __attribute__((noreturn)) boot(void);
__attribute__((used,section(".isr_vector")))
const uintptr_t boot_vectors[16]={
    0x20010000u,(uintptr_t)boot,[2 ... 15]=(uintptr_t)fail
};

/* Program just the single trial marker before handing over. All erases
 * happen in the disarmed application, never in this boot path. */
static int mark(uint32_t slot){
    if(slot!=SLOT_A && slot!=SLOT_B)return 0;
    volatile uint32_t *word=(volatile uint32_t *)(uintptr_t)(slot+IMAGE_LIMIT+offsetof(Footer,attempted));
    if(*word!=UINT32_MAX)return 0;
    FLASH->KEYR=0x45670123u;
    FLASH->KEYR=0xcdef89abu;
    if(FLASH->CR&FLASH_CR_LOCK)return 0;
    uint32_t errors=FLASH_SR_PGSERR|FLASH_SR_PGPERR|FLASH_SR_PGAERR|FLASH_SR_WRPERR;
    FLASH->SR=errors|FLASH_SR_EOP;
    FLASH->CR=FLASH_CR_PSIZE_1|FLASH_CR_PG;
    *word=ATTEMPT;
    __DSB();
    while(FLASH->SR&FLASH_SR_BSY){}
    FLASH->CR=FLASH_CR_LOCK;
    return !(FLASH->SR&errors) && *word==ATTEMPT;
}
static void boot(void){
    __disable_irq();
    RCC->AHB1ENR|=RCC_AHB1ENR_GPIOBEN;
    (void)RCC->AHB1ENR;
    GPIOB->BSRR=0x03c00000u;
    GPIOB->MODER=(GPIOB->MODER&~0xff000u)|0x55000u;
    int trial=0;
    uint32_t slot=select_slot(&trial);
    if(!slot){for(;;)__WFI();}
    if(trial){
        if(!mark(slot)) {
            slot=(slot==SLOT_A)?SLOT_B:SLOT_A;
        }else{
            /* The candidate must reach its main loop and then get an
             * authenticated BLE confirmation. The old image stays intact. */
            IWDG->KR=0xcccc;
            IWDG->KR=0x5555;
            IWDG->PR=6;
            IWDG->RLR=2047;
            while(IWDG->SR){}
            IWDG->KR=0xaaaa;
        }
    }
    const uint32_t *v=(const uint32_t *)(uintptr_t)slot;
    SCB->VTOR=slot;
    __DSB();__ISB();
    __asm volatile("msr msp,%0\n cpsie i\n bx %1"::"r"(v[0]),"r"(v[1]):"memory");
    __builtin_unreachable();
}
