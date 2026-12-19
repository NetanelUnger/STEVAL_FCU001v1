/* Off-target power-failure simulation with a different key. */
#include <stdio.h>
#include <assert.h>
#include <string.h>
#include <fcntl.h>
#include <io.h>
#include "../ota.h"
#include "../bench_controls.h"
#define TARGET ((APP_SLOT==SLOT_A)?SLOT_B:SLOT_A)
uint8_t flash_mem[2][65536];
const uint8_t mock_key[32]={0};
uint32_t ticks=1000;
static int active=0,reset=0,erase_count=0,fail_write=0,feed_count=0;
static uint16_t supply=958;
static char reply[21];
void mock_feed(void){feed_count++;}
int mock_erase(void){erase_count++;memset(DATA(TARGET),255,65536);return 1;}
int mock_program(uint32_t address,const uint8_t *bytes,unsigned count){
    assert((address>=TARGET && address+count<=TARGET+IMAGE_LIMIT+48) ||
           (address==APP_SLOT+IMAGE_LIMIT+52 && count==4));
    if(fail_write && !--fail_write)return 0;
    uint8_t *where=DATA(address&0xffff0000)+(address&65535);
    for(unsigned i=0;i<count;i++){
        assert(where[i]==255);
        where[i]&=bytes[i];
    }
    return 1;
}
void NVIC_SystemReset(void){reset++;}
void bench_send(const uint8_t *s,unsigned n){assert(n<21);memcpy(reply,s,n);reply[n]=0;}
uint16_t bench_voltage(void){return supply;}
uint8_t bench_active(void){return active;}
void bench_stop(void){active=0;}
int hci_le_rand(uint8_t *p){for(int i=0;i<8;++i)p[i]=i+1;return 0;}
static void say(const char *s){assert(ota_command((const uint8_t*)s,strlen(s)));}
static void check(const char *s){assert(!strcmp(reply,s));}
static uint8_t proof[20],commit[20],frames[65536],saved[65536];
static unsigned size;
static void start(void){
    say("ota:key");check("U:K0102030405060708");
    assert(ota_command(proof,20));check("U:GO");
}
static void send_frame(unsigned i){
    uint8_t v[19]={0xf7,i,i>>8};
    memcpy(v+3,frames+i*16,16);assert(ota_command(v,sizeof v));
}
static void upload(void){
    start();
    for(unsigned i=0;i<size/16;++i){send_frame(i);ticks+=1;}
    say("ota:seal");
}
static void load(void *p,unsigned n){assert(fread(p,1,n,stdin)==n);}
int main(void){
    _setmode(_fileno(stdin),_O_BINARY);
    load(DATA(APP_SLOT),65536);load(proof,20);load(commit,20);load(&size,4);
    assert(size>1024 && size<65536 && !(size%16));load(frames,size);
    memcpy(saved,DATA(APP_SLOT),65536);
    int pending;
    assert(select_slot(&pending)==APP_SLOT && !pending);
    ota_init();assert(!ota_busy() && !ota_trial());
    active=1;say("ota:key");check("U:BUSY");assert(!active);
    supply=780;say("ota:key");check("U:BAT");
    supply=1001;say("ota:key");check("U:BAT");
    supply=0;say("ota:key");check("U:BAT");supply=958;
    say("ota:key");proof[12]^=1;ota_command(proof,20);check("U:AUTH");proof[12]^=1;
    ota_command(proof,20);check("U:AUTH");assert(!erase_count);
    start();say("rc:on");check("U:STOP");assert(!ota_busy());
    start();send_frame(1);check("U:ORDER");assert(!ota_busy());
    start();send_frame(0);ota_disconnect();assert(!ota_busy());
    start();supply=0;send_frame(0);check("U:BAT");assert(!ota_busy());supply=958;
    assert(select_slot(&pending)==APP_SLOT && !pending);
    start();ticks+=12000;ota_poll(ticks);check("U:TIME");assert(!ota_busy());
    start();send_frame(0);send_frame(1);send_frame(2);send_frame(3);ota_disconnect();
    assert(select_slot(&pending)==APP_SLOT && !pending);
    frames[77]^=1;upload();check("U:VERIFY");frames[77]^=1;
    assert(select_slot(&pending)==APP_SLOT && !pending);
    fail_write=size/16-3+2;upload();check("U:FLASH");
    assert(select_slot(&pending)==APP_SLOT && !pending);
    upload();check("U:READY");
    assert(!memcmp(saved,DATA(APP_SLOT),65536));
    assert(select_slot(&pending)==TARGET && pending);
    ticks+=2000;ota_poll(ticks);assert(reset==1);
    FOOTER(TARGET)->attempted=ATTEMPT;
    assert(select_slot(&pending)==APP_SLOT && !pending);
    FOOTER(TARGET)->confirmed=GOOD;
    assert(select_slot(&pending)==TARGET && !pending);
    DATA(TARGET)[200]^=1;
    assert(select_slot(&pending)==APP_SLOT && !pending);
    FOOTER(APP_SLOT)->confirmed=UINT32_MAX;ota_init();
    assert(ota_trial());say("rc:on");check("U:TRIAL");say("m:prep");check("U:TRIAL");
    ota_poll(120000);assert(reset==2 && feed_count);
    ticks=200;say("ota:key");ota_command(commit,20);check("U:OK");
    assert(FOOTER(APP_SLOT)->confirmed==GOOD && !ota_trial());
    puts("PASS verified image and trial, stream interruption, error/timeout, tamper, fallback and commit");
    return 0;
}
