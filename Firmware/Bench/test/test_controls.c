/* Native test. No probe, USB or BLE. */
#include <assert.h>
#include <stdio.h>
#include <io.h>
#include <fcntl.h>
#include "../bench_controls.c"
static uint16_t voltage=955;
static uint8_t reply[21];
uint16_t bench_voltage(void) { return voltage; }
void bench_send(const uint8_t *s,unsigned n) { assert(n<=20);memcpy(reply,s,n);reply[n]=0; }
static void prepare(void) {
    ms+=700;
    bench_command((const uint8_t *)"m:prep",6);
    assert(!strcmp((char*)reply,"M:READY"));
}
static void off(void) { assert(!active && !timer.CCER && !(timer.CR1 & 1)); }
static void send(uint8_t *p) { bench_command(p,4); }
int main(void) {
    _setmode(_fileno(stdin),_O_BINARY);
    uint8_t frames[5][33][4];
    assert(fread(frames,1,sizeof frames,stdin)==sizeof frames);
    bench_init(); bench_link_reset(); off();
    assert(timer.PSC==83 && timer.ARR==899 && timer.CCMR1==0x7070 && timer.CCMR2==0x7070);
    send(frames[1][0]); off();
    prepare(); send(frames[0][0]); off(); assert(!strcmp((char*)reply,"M:PROOF"));
    for(int i=1;i<=4;i++) {
        prepare(); send(frames[i][0]); bench_tick(ms+1);
        assert(active==i && timer.CR1==9 && timer.CCER==(1u<<(4*(i-1))));
        uint32_t ccr[]={timer.CCR1,timer.CCR2,timer.CCR3,timer.CCR4};
        for(int k=1;k<=4;k++) assert(ccr[k-1]==(k==i ? 550:900));
        bench_tick(ms+349);assert(active==i);
        bench_tick(ms+350);off();
        send(frames[i][1]);off();
        prepare();send(frames[i][0]);bench_link_reset();off();
    }
    prepare();send(frames[1][0]);send(frames[1][0]);off();
    prepare();send(frames[1][0]);send(frames[2][1]);off();
    prepare();ms+=1200;send(frames[1][0]);off();
    prepare();send(frames[1][0]);voltage=840;bench_poll();off();
    prepare();send(frames[1][0]);off();voltage=1001;
    prepare();send(frames[1][0]);off();voltage=960;
    prepare();send(frames[1][0]);bench_command((const uint8_t*)"!",1);off();
    prepare();send(frames[1][0]);bench_command((const uint8_t*)"bad",3);off();
    uint8_t legacy[20]={0xd2,1,35,0};
    prepare();bench_command(legacy,sizeof legacy);off();
    prepare();bench_link_reset();send(frames[1][0]);off();
    prepare();send(frames[1][0]);bench_tick(ms+1);bench_link_reset();off();
    send(frames[1][1]);bench_tick(ms+2);off();
    prepare();send(frames[1][32]);off();
    ms=UINT32_MAX-1600;prepare();
    for(int i=0;i<20;i++) {
        send(frames[2][i]);assert(active==2);
        ms+=100;bench_tick(ms);
    }
    off();
    bench_link_reset();
    uint8_t cal[13]={0xc1,5,0,0,0,0,0,10};
    uint8_t pid[19]={0xc2,0xe8,3};
    uint8_t imu[20]={0,0,12,0,0,0,0xe8,3,40};
    bench_command(cal,13);bench_command(pid,19);
    bench_sample(imu,ms);
    assert(imu[2]==7 && imu[8]==30 && reply[0]==0xc3 && i16(reply+1)==-30);
    off();
    cal[1]=255;bench_command(cal,13);assert(!strcmp((char*)reply,"C:ERR"));
    pid[2]=255;bench_command(pid,19);assert(!strcmp((char*)reply,"P:ERR"));
    puts("PASS all four channels, single pulses, sequence checks, expiry, link loss, stop, voltage, wrap, calibration, PID");
    return 0;
}
