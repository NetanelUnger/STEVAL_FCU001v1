/* Application-side Bluetooth installer. No address supplied over the air
 * is ever used as a write or erase destination. */
#include "ota.h"
#include "bench_controls.h"
#include "remote.h"
#include <string.h>
#ifndef OTA_TEST
#include "stm32f4xx_hal.h"
#include "hci.h"
#endif

_Static_assert(APP_SLOT==SLOT_A || APP_SLOT==SLOT_B,"slot");
#define TARGET ((APP_SLOT==SLOT_A)?SLOT_B:SLOT_A)
enum { IDLE, CHALLENGE, RX, RESTART };
static uint8_t phase,nonce[8],trial,watchdog;
static uint32_t activity,expected,release;
static Image incoming;
static const char digits[]="0123456789abcdef";
static void send(const char *s){bench_send((const uint8_t *)s,strlen(s));}
static void hex32(char *dst,uint32_t x){
    for(int i=7;i>=0;--i){dst[i]=digits[x&15u];x>>=4;}
}
static void reset_rx(void){
    phase=IDLE;expected=0;release=0;
    memset(nonce,0,sizeof nonce);memset(&incoming,0,sizeof incoming);
}
static void abort_rx(const char *s){reset_rx();send(s);}
static int power_ok(void){
    uint16_t ratio=bench_voltage();
    return ratio>=905 && ratio<=1000;
}
static void status(void){
    char s[14]="U:SA00000000C";
    s[3]=(APP_SLOT==SLOT_A?'A':'B');
    hex32(s+4,FOOTER(APP_SLOT)->image.build);
    s[12]=trial?'T':'C';send(s);
}
#ifndef OTA_TEST
static int erase_other(void){
    FLASH_EraseInitTypeDef cfg={.TypeErase=FLASH_TYPEERASE_SECTORS,
        .Sector=(TARGET==SLOT_B?FLASH_SECTOR_5:FLASH_SECTOR_4),.NbSectors=1,
        .VoltageRange=FLASH_VOLTAGE_RANGE_3};
    uint32_t error=0;
    if(HAL_FLASH_Unlock()!=HAL_OK)return 0;
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_EOP|FLASH_FLAG_OPERR|FLASH_FLAG_WRPERR|
                            FLASH_FLAG_PGAERR|FLASH_FLAG_PGPERR|FLASH_FLAG_PGSERR);
    int ok=HAL_FLASHEx_Erase(&cfg,&error)==HAL_OK;
    HAL_FLASH_Lock();
    if(!ok)return 0;
    for(unsigned i=0;i<0x10000u;i+=4)
        if(*(const volatile uint32_t *)(uintptr_t)(TARGET+i)!=UINT32_MAX)return 0;
    return 1;
}
/* Read verification must bypass the F4 data cache filled by erase verification. */
static int program(uint32_t address,const uint8_t *bytes,unsigned count){
    int confirm=address==APP_SLOT+IMAGE_LIMIT+offsetof(Footer,confirmed) && count==4 && trial;
    if((address&3u) || !count || count%4 || count>48 ||
       (!confirm && (address<TARGET || address>TARGET+IMAGE_LIMIT+sizeof(Image)-count)))return 0;
    if(HAL_FLASH_Unlock()!=HAL_OK)return 0;
    int ok=1;
    for(unsigned i=0;i<count;i+=4){
        uint32_t v=0;
        memcpy(&v,bytes+i,4);
        if(v!=UINT32_MAX && HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD,address+i,v)!=HAL_OK){
            ok=0;break;
        }
    }
    HAL_FLASH_Lock();
    if(FLASH->ACR&FLASH_ACR_DCEN){
        __HAL_FLASH_DATA_CACHE_DISABLE();
        __HAL_FLASH_DATA_CACHE_RESET();
        __HAL_FLASH_DATA_CACHE_ENABLE();
    }
    __DSB();
    return ok && !memcmp((const void *)(uintptr_t)address,bytes,count);
}
static void feed(void){IWDG->KR=0xaaaa;}
#else
#define erase_other mock_erase
#define program mock_program
#define feed mock_feed
#endif
void ota_init(void){
    reset_rx();
    watchdog=trial=FOOTER(APP_SLOT)->confirmed!=GOOD;
}
int ota_trial(void){return trial;}
int ota_busy(void){return phase!=IDLE;}
void ota_disconnect(void){
    if(phase!=RESTART)reset_rx();
}
void ota_poll(uint32_t now){
    if(watchdog)feed();
    if((trial && now>=120000u) || (phase==RESTART && now-activity>=1800u)){
        NVIC_SystemReset();return;
    }
    if((phase==RX || phase==CHALLENGE) && now-activity>=12000u)
        abort_rx("U:TIME");
}
static void challenge(void){
    bench_stop();
    reset_rx();
    if(!power_ok()){send("U:BAT");return;}
    if(hci_le_rand(nonce)!=0){abort_rx("U:RNG");return;}
    char msg[20]="U:K";
    uint8_t any=0;
    for(int i=0;i<8;i++){
        any|=nonce[i];msg[3+i*2]=digits[nonce[i]>>4];msg[4+i*2]=digits[nonce[i]&15];
    }
    if(!any){abort_rx("U:RNG");return;}
    phase=CHALLENGE;activity=HAL_GetTick();send(msg);
}
static void unlock_update(const uint8_t *p){
    if(phase!=CHALLENGE || HAL_GetTick()-activity>=12000u || !valid_proof(nonce,APP_SLOT,p)){
        abort_rx("U:AUTH");return;
    }
    memcpy(&release,p+2,4);
    uint32_t current=FOOTER(APP_SLOT)->image.build;
    if(!power_ok()){abort_rx("U:BAT");return;}
    if(trial){
        if(p[1]!=2 || release!=current || HAL_GetTick()>=119000u){
            abort_rx("U:VERSION");return;
        }
        const uint32_t marker=GOOD;
        if(!valid_image(APP_SLOT,&FOOTER(APP_SLOT)->image) ||
           !program(APP_SLOT+IMAGE_LIMIT+offsetof(Footer,confirmed),(const uint8_t *)&marker,4)){
            abort_rx("U:FLASH");return;
        }
        trial=0;reset_rx();send("U:OK");return;
    }
    if(p[1]!=1 || !release || release<=current || release==UINT32_MAX){
        abort_rx("U:VERSION");return;
    }
    if(!erase_other()){abort_rx("U:FLASH");return;}
    phase=RX;activity=HAL_GetTick();send("U:GO");
}
static void chunk(const uint8_t *p){
    unsigned seq=p[1]|(p[2]<<8);
    if(phase!=RX || seq!=expected || seq>=3+IMAGE_LIMIT/16u || HAL_GetTick()-activity>=12000u){
        abort_rx("U:ORDER");return;
    }
    if(!(seq%32u) && !power_ok()){abort_rx("U:BAT");return;}
    if(seq<3){
        memcpy((uint8_t*)&incoming+seq*16,p+3,16);
        if(!seq && (incoming.magic!=OTA_MAGIC || incoming.base!=TARGET ||
           incoming.build!=release || incoming.length<1024 || incoming.length>IMAGE_LIMIT ||
           incoming.length%16)){abort_rx("U:HEADER");return;}
    }else{
        uint32_t offset=(seq-3)*16;
        if(offset>=incoming.length){abort_rx("U:SIZE");return;}
        if(!program(TARGET+offset,p+3,16)){abort_rx("U:FLASH");return;}
    }
    activity=HAL_GetTick();expected++;
    if(expected%32u==0 || expected==3+incoming.length/16u){
        char r[12]="U:P00000000";hex32(r+3,expected);send(r);
    }
}
static void seal(void){
    if(phase!=RX || expected!=3+incoming.length/16u ||
       !valid_image(TARGET,&incoming)){abort_rx("U:VERIFY");return;}
    if(!power_ok()){abort_rx("U:BAT");return;}
    const uint8_t *meta=(const uint8_t*)&incoming;
    if(!program(TARGET+IMAGE_LIMIT+4,meta+4,sizeof incoming-4) ||
       !program(TARGET+IMAGE_LIMIT,meta,4) ||
       !valid_image(TARGET,&FOOTER(TARGET)->image)){
        abort_rx("U:FLASH");return;
    }
    phase=RESTART;activity=HAL_GetTick();send("U:READY");
}
static int matches(const uint8_t *p,size_t n,const char *s){return n==strlen(s) && !memcmp(p,s,n);}
int ota_command(const uint8_t *p,size_t n){
    if(phase==RESTART)return 1;
    if((n>=3 && !memcmp(p,"ota",3)) || (n && (p[0]==0xf6 || p[0]==0xf7))){
        if(bench_active()){bench_stop();send("U:BUSY");return 1;}
        if(matches(p,n,"ota?"))status();
        else if(matches(p,n,"ota:cancel"))abort_rx("U:STOP");
        else if(matches(p,n,"ota:key") && phase==IDLE)challenge();
        else if(n==20 && p[0]==0xf6)unlock_update(p);
        else if(n==19 && p[0]==0xf7)chunk(p);
        else if(matches(p,n,"ota:seal"))seal();
        else abort_rx("U:ORDER");
        return 1;
    }
    if(phase!=IDLE){abort_rx("U:STOP");return 1;}
    if(trial && !matches(p,n,"versionFw") && !matches(p,n,"info") && !matches(p,n,"versionBle")){
        send("U:TRIAL");return 1;
    }
    return 0;
}
