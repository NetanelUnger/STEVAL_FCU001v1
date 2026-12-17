/* DRNTEST 2, single-output bench jig. The PID monitor has no connection to TIM4.
 * User adjustments live in RAM for one connection. Board alignment is
 * part of the signed application and never learned automatically at rest. */
#include "bench_controls.h"
#include <math.h>
#include <string.h>
#include "mbedtls/sha256.h"
#include "mbedtls/platform_util.h"
#include "bench_key.h"
#ifdef FCU_NATIVE_TEST
#include "mock_board.h"
#include "mount.example.h"
#else
#include "stm32f4xx_hal.h"
#include "hci.h"
#if __has_include("private/mount.h")
#include "private/mount.h"
#endif
#endif

enum { LEASE_MS=350, LIMIT_MS=2000, KEY_MS=1200, MAX_DUTY=35, PERIOD_US=900 };
static volatile uint8_t active, expired;
static volatile uint32_t since, pulse_at;
static uint8_t duty, next_seq, have_key, challenge[8];
static uint32_t key_at, stopped_at;
static int16_t trims[6];
static uint8_t mounted;
static float cr,sr,cp,sp;
static uint16_t gains[3][3];
static float sum[3], last[3], slope[3];
static uint32_t sample_at, feedback_at;
static uint8_t pid_enabled;

static void message(const char *s) { bench_send((const uint8_t*)s,strlen(s)); }
static int16_t i16(const uint8_t *p) { return (int16_t)(p[0] | ((uint16_t)p[1]<<8)); }
static void put(uint8_t *p,int n) {
    if(n>32767) n=32767;
    if(n< -32768) n=-32768;
    p[0]=(uint8_t)n; p[1]=(uint16_t)n>>8;
}
static float limit(float v,float max) { return v>max ? max : v< -max ? -max : v; }

/* Level acceleration in orientation 3, in mg. Preserve heading when
 * leveling the right/forward/up basis. A tilt is a rotation, not a
 * constant acceleration: rotate the gyro into the very same basis. */
#ifdef FCU_MOUNT_BOARD
static void mount_reference(float x,float y,float z) {
    const float xz=sqrtf(x*x+z*z), norm=sqrtf(x*x+y*y+z*z);
    cr=z/xz;sr=-x/xz;
    cp=xz/norm;sp=y/norm;
}
#endif
void bench_select_mount(uint32_t board,uint8_t suffix) {
#ifdef FCU_MOUNT_BOARD
    mounted=board==FCU_MOUNT_BOARD && suffix==FCU_MOUNT_SUFFIX;
    if(mounted)mount_reference(FCU_MOUNT_MG);
#else
    (void)board;
    (void)suffix;
    mounted=0;
#endif
}
static int16_t rounded_axis(float v) {
    return (int16_t)roundf(limit(v,32767));
}
void bench_align(int16_t axes[3]) {
    if(!mounted)return;
    float x=axes[0], y=axes[1], z=axes[2], vertical=cr*z-sr*x;
    axes[0]=rounded_axis(cr*x+sr*z);
    axes[1]=rounded_axis(cp*y-sp*vertical);
    axes[2]=rounded_axis(cp*vertical+sp*y);
}

static void silence(void) {
    TIM4->CCER=0;
    TIM4->CR1=TIM_CR1_OPM;
    TIM4->CNT=0;
    TIM4->CCR1=TIM4->CCR2=TIM4->CCR3=TIM4->CCR4=PERIOD_US;
}
void bench_init(void) {
    __HAL_RCC_TIM4_CLK_ENABLE();
    __HAL_RCC_TIM4_FORCE_RESET();
    __HAL_RCC_TIM4_RELEASE_RESET();
    silence();
    /* 84 MHz / 84 = 1 MHz. PWM2 in one-pulse mode goes low on update.
     * Only SysTick can start a new pulse. A stalled CPU cannot sustain PWM. */
    TIM4->PSC=83;
    TIM4->ARR=PERIOD_US-1;
    TIM4->CCMR1=TIM4->CCMR2=(7u<<4)|(7u<<12);
    TIM4->EGR=TIM_EGR_UG;
    TIM4->SR=0;
}
void bench_stop(void) {
    uint32_t mask=__get_PRIMASK();
    __disable_irq();
    if(active || expired) stopped_at=HAL_GetTick();
    active=expired=have_key=next_seq=duty=0;
    silence();
    __set_PRIMASK(mask);
}
uint8_t bench_active(void) { return active; }
void bench_tick(uint32_t now) {
    if(!active) return;
    if(now-pulse_at>=LEASE_MS || now-since>=LIMIT_MS) {
        active=0;
        silence();
        expired=1;
    } else if(!(TIM4->CR1 & TIM_CR1_CEN)) {
        TIM4->CR1=TIM_CR1_OPM|TIM_CR1_CEN;
    }
}
static uint8_t voltage_ok(void) {
    uint16_t v=bench_voltage(); /* parts per thousand of 4.2 V */
    return v>=850 && v<=1000;
}
static void refuse(const char *reason) { bench_stop(); message(reason); }
void bench_poll(void) {
    static uint32_t checked;
    uint32_t now=HAL_GetTick();
    if(expired) { refuse("M:TIME"); return; }
    if(active && now-checked>=50) {
        checked=now;
        if(!voltage_ok()) refuse("M:BAT");
    }
}
static void reset_pid(void) {
    memset(sum,0,sizeof sum); memset(slope,0,sizeof slope);
    sample_at=feedback_at=0;
}
void bench_link_reset(void) {
    bench_stop();
    memset(trims,0,sizeof trims);
    memset(gains,0,sizeof gains);
    pid_enabled=0;
    reset_pid();
}
static void issue_key(void) {
    static const char hex[]="0123456789abcdef";
    char text[18]="K";
    bench_stop();
    if(HAL_GetTick()-stopped_at<600u) { message("M:WAIT"); return; }
    if(hci_le_rand(challenge)!=0) { message("M:RNG"); return; }
    uint8_t any=0;
    for(unsigned i=0;i<8;i++) {
        any|=challenge[i];
        text[1+i*2]=hex[challenge[i]>>4]; text[2+i*2]=hex[challenge[i]&15];
    }
    if(!any) { message("M:RNG"); return; }
    key_at=HAL_GetTick();
    have_key=1;
    message(text);
}
void bench_copy_trim(int16_t out[6]) { memcpy(out,trims,sizeof trims); }
/* HMAC-SHA256 over a fresh nonce and a domain-specific command header.
 * The remainder of each 20-byte packet carries the truncated tag. */
uint8_t verify_packet(const uint8_t nonce[8],const uint8_t data[20],unsigned header) {
    if(header!=4 && header!=8) return 0;
    uint8_t block[96], digest[32];
    volatile uint8_t diff=0;
    memset(block,0x36,64);
    for(unsigned i=0;i<32;i++) block[i]^=bench_key[i];
    memcpy(block+64,nonce,8);
    memcpy(block+72,data,header);
    int rc=mbedtls_sha256_ret(block,72+header,digest,0);
    if(!rc) {
        for(unsigned i=0;i<64;i++) block[i]^=0x36^0x5c;
        memcpy(block+64,digest,32);
        rc=mbedtls_sha256_ret(block,96,digest,0);
        for(unsigned i=0;i<20-header;i++) diff|=digest[i]^data[header+i];
    }
    mbedtls_platform_zeroize(block,sizeof block);
    mbedtls_platform_zeroize(digest,sizeof digest);
    return rc==0 && !diff;
}
static void drive(const uint8_t *p) {
    uint8_t channel=p[1], power=p[2], seq=p[3];
    if(!have_key || expired || seq!=next_seq || seq>=32 || !verify_packet(challenge,p,4)) {
        refuse("M:AUTH"); return;
    }
    if(!seq && HAL_GetTick()-key_at>=KEY_MS) { refuse("M:TIME"); return; }
    if(!seq && !channel && !power) { refuse("M:PROOF"); return; }
    if(channel<1 || channel>4 || power<5 || power>MAX_DUTY) { refuse("M:RANGE"); return; }
    if(!voltage_ok()) { refuse("M:BAT"); return; }
    uint32_t mask=__get_PRIMASK();
    __disable_irq();
    uint32_t now=HAL_GetTick();
    if(!seq && !active && !expired && now-key_at<KEY_MS) {
        silence();
        uint32_t compare=PERIOD_US-10u*power;
        switch(channel) {
            case 1: TIM4->CCR1=compare; break;
            case 2: TIM4->CCR2=compare; break;
            case 3: TIM4->CCR3=compare; break;
            case 4: TIM4->CCR4=compare; break;
        }
        since=now; duty=power;
        TIM4->CCER=1u<<(4u*(channel-1u));
        active=channel;
    } else if(!seq || expired || active!=channel || power!=duty ||
              now-pulse_at>=LEASE_MS || now-since>=LIMIT_MS) {
        __set_PRIMASK(mask);
        refuse("M:TIME"); return;
    }
    pulse_at=now;
    next_seq++;
    __set_PRIMASK(mask);
    if(!seq) {
        char reply[]="M:1:00";
        reply[2]='0'+channel; reply[4]='0'+power/10; reply[5]='0'+power%10;
        message(reply);
    }
}

void bench_command(const uint8_t *p, size_t n) {
    if(n==1 && p[0]=='!') { refuse("M:OFF"); return; }
    if(n==20 && p[0]==0xd2) { drive(p); return; }
    if(active || expired) { refuse("M:OFF"); return; }
    if(n==4 && !memcmp(p,"key?",4)) { issue_key(); return; }
    have_key=0;
    if(n==13 && p[0]==0xc1) {
        int16_t next[6];
        for(unsigned i=0;i<6;i++) {
            next[i]=i16(p+1+i*2);
            /* Old absolute level corrections must not be applied twice. */
            int bound=i<3 && !mounted?220:80;
            if(next[i]>bound || next[i]<-bound) {message("C:ERR");return;}
        }
        memcpy(trims,next,sizeof trims);reset_pid();message("C:OK");return;
    }
    if(n==19 && p[0]==0xc2) {
        uint16_t next[3][3];
        for(unsigned i=0;i<9;i++) {
            uint16_t v=(uint16_t)i16(p+1+i*2);
            if(v>(i%3==2?1000u:8000u)) {message("P:ERR");return;}
            next[i/3][i%3]=v;
        }
        memcpy(gains,next,sizeof gains);reset_pid();pid_enabled=1;
        message("P:OK");return;
    }
    if(n==4 && !memcmp(p,"pid0",4)) { pid_enabled=0;reset_pid();message("P:OFF");return; }
    refuse("M:ERR");
}

void bench_sample(uint8_t frame[20],uint32_t now) {
    if(mounted)for(unsigned i=2;i<20;i+=6) {
        int16_t v[3]={i16(frame+i),i16(frame+i+2),i16(frame+i+4)};
        bench_align(v);
        for(int j=0;j<3;j++)put(frame+i+2*j,v[j]);
    }
    for(unsigned i=0;i<6;i++) {
        uint8_t *axis=frame+2+i*2;
        put(axis,(int)i16(axis)-trims[i]);
    }
    if(!pid_enabled) return;
    /* Zero-rate target in degrees/s. Anti-windup, filtered derivative.
     * The result is diagnostic telemetry only, never mixed into any output. */
    uint32_t elapsed=now-sample_at;
    if(!sample_at || elapsed>180u || !elapsed) { reset_pid(); elapsed=0; }
    float dt=elapsed*.001f;
    uint8_t reply[7]={0xc3};
    for(unsigned i=0;i<3;i++) {
        float error=-.1f*i16(frame+8+i*2);
        float kp=gains[i][0]*.001f, ki=gains[i][1]*.001f, kd=gains[i][2]*.001f;
        if(elapsed) slope[i]+=dt/(.08f+dt)*((error-last[i])/dt-slope[i]);
        float integrate=limit(sum[i]+ki*error*dt,30.0f);
        float pd=kp*error+kd*slope[i];
        if(!((pd+integrate>100 && error>0)||(pd+integrate< -100 && error<0))) sum[i]=integrate;
        float out=limit(pd+sum[i],100.0f);
        put(reply+1+i*2,(int)(out*10.0f));
        last[i]=error;
    }
    sample_at=now;
    if(!active && !have_key && now-feedback_at>=100u) {
        feedback_at=now;
        bench_send(reply,sizeof reply);
    }
}
