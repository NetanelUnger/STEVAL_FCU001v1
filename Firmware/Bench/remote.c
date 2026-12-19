/* DRNTEST, brushed X frame, ST orientation 3. No navigation or altitude hold.
 * Axes after the BSP transform are right, forward, up. Motor positions and
 * spin directions follow UM2512 figure 12 viewed from above. */
#include "remote.h"
#include "bench_controls.h"
#include <math.h>
#include <string.h>
#ifdef FCU_NATIVE_TEST
#include "mock_board.h"
#else
#include "stm32f4xx_hal.h"
#endif

enum { OFF, LISTEN, PRACTICE, DRIVE };
enum { NORMAL_FRAME=0xf3, SPORT_FRAME=0xf5 };
/* microseconds per 1 ms tick, maximum rise in us/s, tilt in deg/stick unit */
typedef struct { unsigned limit, rise; float tilt, backward; } RcProfile;
static const RcProfile normal_profile={850,900,.15f,.15f};
static const RcProfile sport_profile={880,1500,.22f,.23f};
static const RcProfile *profile=&normal_profile;
enum { CMD_MS=250, LOOP_MS=5, IMU_MS=20, VOLT_MS=100, ZERO_MS=30000, STILL_SAMPLES=140, MIX_MS=150 };
enum { HEALTHY, LINK, SENSOR, POWER, TIPPED, IDLE };
/* An armed session starts at zero. Only a validated, positive throttle
 * packet can enable the mixer and the one-shot sequencer for this session. */
static volatile uint8_t mode, fault, started;
static volatile uint32_t frame_at, imu_at, voltage_at;
static volatile uint16_t demand[4];
static uint8_t prepared_rc;
static uint16_t expected;
static uint32_t prepared_rc_at,zero_at,mix_at;
static uint32_t trip_at;
static uint8_t trip[20];
static int16_t trim[6];
static int input[4];
static float bias[3],angle[2],integ[3],previous[3],filtered[3],thrust;
/* The filter and tilt cutoff stay in the fixed installation frame. Only
 * feedback and the practice display use the pilot's takeoff reference. */
static float horizon[2];
static float relative_angle(unsigned i) { return started ? angle[i]-horizon[i] : 0; }
static float last_setpoint[2],slow_setpoint[2];
static unsigned still,level;
static int16_t window[STILL_SAMPLES][5]; /* centidegrees, then gyro in 0.1 deg/s */
static int32_t sums[5];
static unsigned oldest;
static uint16_t voltage;
static float clip(float x,float lim) { return x>lim?lim:x< -lim?-lim:x; }
static void rc_reply(const char *s) { bench_send((const uint8_t*)s,strlen(s)); }
static void cut(void) {
    TIM4->CCER=0;TIM4->CR1=TIM_CR1_OPM;TIM4->CNT=0;
    TIM4->CCR1=TIM4->CCR2=TIM4->CCR3=TIM4->CCR4=900;
    for(int i=0;i<4;i++) demand[i]=0;
}
static void clear_control(void) {
    thrust=0;
    memset(integ,0,sizeof integ);
    memset(previous,0,sizeof previous);
    memset(filtered,0,sizeof filtered);
    memset(last_setpoint,0,sizeof last_setpoint);
    memset(slow_setpoint,0,sizeof slow_setpoint);
}
static void stop_rc(uint8_t next) {
    uint32_t saved=__get_PRIMASK();__disable_irq();
    mode=next;fault=HEALTHY;started=0;cut();
    __set_PRIMASK(saved);
    prepared_rc=0;expected=0;still=level=0;
    memset(horizon,0,sizeof horizon);
    profile=&normal_profile;
    memset(input,0,sizeof input);memset(bias,0,sizeof bias);
    clear_control();
}
static void reject(const char *reason) { stop_rc(LISTEN);rc_reply(reason); }
void rc_reset(void) { stop_rc(OFF);trip[0]=0; }
uint8_t rc_quiet(void) { return mode!=OFF; }

/* Called every millisecond, independently of BLE handling. Each pulse ends
 * in hardware. Late host, stale input or stalled main loop cannot keep it on. */
void rc_tick(uint32_t now) {
    if(mode<PRACTICE || fault) return;
    if(now-frame_at>=CMD_MS) fault=LINK;
    else if(started && now-imu_at>=IMU_MS) fault=SENSOR;
    else if(started && now-voltage_at>=VOLT_MS) fault=POWER;
    if(fault){cut();return;}
    if(!started || mode!=DRIVE || (TIM4->CR1 & TIM_CR1_CEN)) return;
    if(!(demand[0]|demand[1]|demand[2]|demand[3])) { cut(); return; }
    TIM4->CCR1=900-demand[0];TIM4->CCR2=900-demand[1];
    TIM4->CCR3=900-demand[2];TIM4->CCR4=900-demand[3];
    TIM4->CCER=0x1111;
    TIM4->CR1=TIM_CR1_OPM|TIM_CR1_CEN;
}

static void prepare_rc(void) {
    if(mode!=LISTEN) {reject("R:SAFE");return;}
    prepared_rc_at=HAL_GetTick();
    prepared_rc=1;
    expected=0;
    rc_reply("R:READY");
}

/* Retain the last 140 consecutive stationary samples. A moving average
 * with an infinite tail would carry the position at tab entry into takeoff. */
static void observe_rest(const float measured[2],const int16_t g[3]) {
    if(!still){oldest=0;memset(sums,0,sizeof sums);}
    int16_t row[5]={(int16_t)roundf(measured[0]*100),(int16_t)roundf(measured[1]*100),
                    g[0],g[1],g[2]};
    for(int i=0;i<5;i++){
        if(still==STILL_SAMPLES)sums[i]-=window[oldest][i];
        sums[i]+=row[i];window[oldest][i]=row[i];
    }
    if(++oldest==STILL_SAMPLES)oldest=0;
    if(still<STILL_SAMPLES)still++;
    for(int i=0;i<2;i++)angle[i]=.01f*sums[i]/still;
    for(int i=0;i<3;i++)bias[i]=.1f*sums[i+2]/still;
}

/* Reject gradual movement too. This scan runs only at first throttle,
 * with the outputs still disabled. */
static int steady_window(void) {
    if(still!=STILL_SAMPLES)return 0;
    for(int axis=0;axis<2;axis++){
        int low=window[0][axis], high=low;
        for(unsigned k=1;k<STILL_SAMPLES;k++){
            int v=window[k][axis];
            if(v<low)low=v;
            if(v>high)high=v;
        }
        if(high-low>150)return 0;
    }
    return 1;
}

static void accept(const uint8_t *p) {
    unsigned seq=p[2]|(p[3]<<8);
    if(seq!=expected || seq>=65535 || p[1]>1){
        reject("R:SEQ");return;
    }
    int next[4]={p[4],(int8_t)p[5],(int8_t)p[6],(int8_t)p[7]};
    for(int i=0;i<4;i++) if(next[i]<-100 || next[i]>100){reject("R:RANGE");return;}
    uint32_t now=HAL_GetTick();
    uint8_t target=p[1]?DRIVE:PRACTICE;
    const RcProfile *requested=p[0]==SPORT_FRAME?&sport_profile:&normal_profile;
    if(!seq){
        if(mode!=LISTEN || !prepared_rc || now-prepared_rc_at>=1200 || (p[4]|p[5]|p[6]|p[7])) {reject("R:ZERO");return;}
        prepared_rc=0;profile=requested;trip[0]=0;
        zero_at=mix_at=now;
    } else if(mode!=target || profile!=requested || now-frame_at>=CMD_MS || fault){reject("R:LINK");return;}
    if(!started && now-zero_at>=ZERO_MS){reject("R:IDLE");return;}
    if(!started && next[0]){
        /* Never queue a takeoff request. On refusal clear the session and
         * require a new neutral handshake, even if the readings recover. */
        if(now-imu_at>=IMU_MS){reject("R:IMU");return;}
        if(!steady_window() || (target==DRIVE && level<STILL_SAMPLES)){reject("R:LEVEL");return;}
        if(voltage<870 || voltage>1000 || now-voltage_at>=VOLT_MS){reject("R:BAT");return;}
        memcpy(horizon,angle,sizeof horizon);
    }
    uint32_t mask=__get_PRIMASK();__disable_irq();
    if(fault){__set_PRIMASK(mask);reject("R:LINK");return;}
    if(input[0] && !next[0]) zero_at=now;
    memcpy(input,next,sizeof input);frame_at=now;
    if(!next[0]) cut();
    else started=1;
    mode=target;expected++;
    __set_PRIMASK(mask);
    if(!next[0]) clear_control();
    if(!seq) {
        if(profile==&sport_profile)rc_reply(target==DRIVE?"R:SPORTARM":"R:SPORTTEST");
        else rc_reply(target==DRIVE?"R:ARMED":"R:TEST");
    }
}

uint8_t rc_command(const uint8_t *p,size_t n) {
    if(n==5 && !memcmp(p,"rc:on",5)) {
        bench_stop();stop_rc(LISTEN);trip[0]=0;
        bench_copy_trim(trim);
        imu_at=HAL_GetTick()-IMU_MS;voltage_at=HAL_GetTick()-VOLT_MS;
        voltage=0;rc_reply("R:QUIET");return 1;
    }
    if(n==6 && !memcmp(p,"rc:off",6)) {
        bench_stop();rc_reset();rc_reply("R:BACK");return 1;
    }
    if(!rc_quiet())return 0;
    if(n==1 && p[0]=='!') reject("R:SAFE");
    else if(n==7 && !memcmp(p,"rc:prep",7)) prepare_rc();
    else if(n==8 && (p[0]==NORMAL_FRAME || p[0]==SPORT_FRAME)) accept(p);
    else reject("R:REJECT");
    return 1;
}

/* Preserve pitch and roll before allocating yaw. Never raise collective
 * above the pilot's request. Each correction is bounded by 135, so the
 * span is at most 810 and lowering the collective cannot clip the bottom. */
static void mix_rc(float base,float x,float y,float z,float out[4]) {
    float rp[4]={-x-y,x-y,x+y,-x+y};
    float peak=fabsf(x)+fabsf(y);
    float scale=peak>base ? base/peak : 1;
    float yaw=fabsf(z);
    for(unsigned i=0;i<4;i++){
        out[i]=rp[i]*scale;
        if(((i&1)?-z:z)<0 && base+out[i]<yaw)yaw=base+out[i];
    }
    if(yaw<0)yaw=0;
    if(z<0)yaw=-yaw;
    float collective=base;
    for(unsigned i=0;i<4;i++){
        out[i]+=(i&1)?-yaw:yaw;
        if(out[i]+collective>profile->limit)collective=profile->limit-out[i];
    }
    for(unsigned i=0;i<4;i++)out[i]+=collective;
}

/* Tilt targets are in degrees. On release/reversal discard only the integral
 * driving the old stick direction. Preserve the other axis and yaw.
 * Lead a new tilt request for a short time, without increasing the steady
 * angle or rate gains. No boost on centering, braking or past the target. */
static float tilt_lead(unsigned i,float target,float rate_error,float dt) {
    float prior=last_setpoint[i];
    last_setpoint[i]=target;
    if(prior!=0 && target*prior<=0) {
        if(integ[i]*prior>0)integ[i]=0;
        slow_setpoint[i]=0;
    }
    float delta=target-slow_setpoint[i];
    slow_setpoint[i]+=dt/(.18f+dt)*delta;
    if(target*delta<=0 || target*rate_error<=0 || target*(target-relative_angle(i))<=0)return 0;
    return clip(clip(3.0f*delta,35),.5f*fabsf(rate_error));
}

/* Preserve low-stick precision. Sport adds midrange authority while
 * keeping a monotonic throttle curve and reserving 40 us for mixing. */
static float throttle_target(int percent) {
    if(profile==&normal_profile)return 8.0f*percent;
    float x=percent*.01f;
    return 840.0f*x+720.0f*x*x*(1.0f-x);
}

/* F4 is practice feedback. F8 is one report AFTER a tilt cut. The first
 * 13 bytes keep the old F4 layout. Angles are signed centidegrees, positive
 * nose up and right side down. Practice is relative to first throttle. A trip
 * reports the fixed-frame angles used by the cutoff. */
static void pack_pair(uint8_t *dst,int n) {
    dst[0]=(uint8_t)n;dst[1]=(uint8_t)((uint16_t)n>>8);
}
static void pack_mix(uint8_t *frame,const volatile uint16_t widths[4]) {
    for(int i=0;i<4;i++){
        frame[1+i]=(uint8_t)input[i];
        pack_pair(frame+5+2*i,widths[i]);
    }
    for(int i=0;i<2;i++){
        float a=mode==PRACTICE?relative_angle(i):angle[i];
        pack_pair(frame+13+2*i,(int)roundf(100*a));
    }
}
static void tilt_cut(uint8_t reason,float rate,uint32_t now) {
    /* Capture the preceding mix atomically. Keep arithmetic and BLE outside
     * the cut path. No report is scheduled for practice or zero throttle. */
    uint32_t saved=__get_PRIMASK();__disable_irq();
    int report=mode==DRIVE && !fault && input[0];
    uint16_t before[4];
    for(int i=0;i<4;i++)before[i]=demand[i];
    mode=LISTEN;cut();
    __set_PRIMASK(saved);
    if(report){
        pack_mix(trip,before);
        trip[17]=reason;
        pack_pair(trip+18,(int)roundf(clip(rate*10,32767)));
        trip_at=now;trip[0]=0xf8;
    }
    reject("R:TILT");
}

/* Cascaded level / rate controller. Rates in degrees per second. The bench
 * PID preview uses different units and never changes these coefficients. */
static void update_rc(const int16_t a[3],const int16_t g[3],uint32_t now,unsigned elapsed) {
    float ax=a[0]-trim[0], ay=a[1]-trim[1], az=a[2]-trim[2];
    float norm2=ax*ax+ay*ay+az*az;
    float measured[2]={57.29578f*atan2f(ay,az),57.29578f*atan2f(-ax,sqrtf(ay*ay+az*az))};
    if(mode==LISTEN || (mode>=PRACTICE && !started)) {
        if(elapsed>=IMU_MS || norm2<846400 || norm2>1166400 || az<900 ||
           fabsf(measured[0])>20 || fabsf(measured[1])>20 ||
           fabsf(g[0]*.1f)>7 || fabsf(g[1]*.1f)>7 || fabsf(g[2]*.1f)>7) {
            still=level=0;return;
        }
        if(still && (fabsf(measured[0]-angle[0])>1.5f || fabsf(measured[1]-angle[1])>1.5f)){
            still=level=0;return;
        }
        /* Keep the installation-relative DRIVE takeoff window. */
        if(fabsf(measured[0])>6 || fabsf(measured[1])>6)level=0;
        else if(level<STILL_SAMPLES)level++;
        observe_rest(measured,g);
        return;
    }
    if(mode<PRACTICE || fault)return;
    if(!elapsed || elapsed>=IMU_MS){reject("R:IMU");return;}
    float dt=elapsed*.001f, rate[3];
    for(int i=0;i<3;i++){
        rate[i]=.1f*g[i]-bias[i];
        if(fabsf(rate[i])>600){tilt_cut(3+i,rate[i],now);return;}
    }
    for(int i=0;i<2;i++){
        angle[i]+=rate[i]*dt;
        if(norm2>722500 && norm2<1322500)
            angle[i]+=dt/(.42f+dt)*(measured[i]-angle[i]);
        if(!isfinite(angle[i])){reject("R:IMU");return;}
    }
    for(int i=0;i<2;i++)if(fabsf(angle[i])>48){tilt_cut(1+i,rate[i],now);return;}
    if(!input[0]){
        clear_control();
        if(now-zero_at>=ZERO_MS)reject("R:IDLE");
        return;
    }
    zero_at=now;
    float target=throttle_target(input[0]);
    float next_thrust=thrust+profile->rise*dt;
    thrust=target>next_thrust ? next_thrust : target;
    /* Pulling the stick back sends negative pitch and requests nose up. */
    float pitch_gain=input[3]<0 ? profile->backward : profile->tilt;
    float setpoint[2]={-pitch_gain*input[3],profile->tilt*input[2]};
    float cmd[3]={4.5f*(setpoint[0]-relative_angle(0)),4.5f*(setpoint[1]-relative_angle(1)),-.75f*input[1]};
    float c[3];
    for(int i=0;i<3;i++){
        float e=cmd[i]-rate[i];
        float lead=i<2?tilt_lead(i,setpoint[i],e,dt):0;
        if(thrust>150)integ[i]=clip(integ[i]+e*dt*(i==2?.20f:.70f),35);
        else integ[i]=0;
        float derivative=(rate[i]-previous[i])/dt;
        previous[i]=rate[i];
        filtered[i]+=dt/(.025f+dt)*(derivative-filtered[i]);
        c[i]=clip((i==2?2.5f:.70f)*e + integ[i] - .0025f*filtered[i] + lead,135);
    }
    float mix[4];
    mix_rc(thrust,c[0],c[1],c[2],mix);
    uint16_t next[4];
    for(unsigned i=0;i<4;i++){
        float v=mix[i];
        if(!isfinite(v)){reject("R:IMU");return;}
        next[i]=(uint16_t)(v<=0?0:v>=profile->limit?profile->limit:v+.5f);
    }
    uint32_t mask=__get_PRIMASK();__disable_irq();
    if(!fault && mode>=PRACTICE)for(unsigned i=0;i<4;i++)demand[i]=next[i];
    __set_PRIMASK(mask);
}

void rc_poll(uint32_t now) {
    if(fault){reject(fault==SENSOR?"R:IMU":fault==POWER?"R:BAT":"R:LINK");return;}
    if(mode>=PRACTICE && !started && now-zero_at>=ZERO_MS){reject("R:IDLE");return;}
    if(mode==LISTEN && trip[0] && !prepared_rc && now-trip_at>=120){
        bench_send(trip,sizeof trip);trip[0]=0;
    }
    if(now-voltage_at>=40){
        voltage=bench_voltage();voltage_at=now;
        if(started && (voltage<825 || voltage>1010)){reject("R:BAT");return;}
    }
    unsigned elapsed=now-imu_at;
    if(elapsed<LOOP_MS)return;
    int16_t a[3],g[3];
    int status=rc_sensor(a,g);
    if(status<=0) {
        if(status<0 || elapsed>=IMU_MS) {
            still=level=0;
            if(started)reject("R:IMU");
        }
        return;
    }
    imu_at=now;
    update_rc(a,g,now,elapsed);
    /* Practice only. Echo signed axes and computed pulse widths in us.
     * rc_tick leaves TIM4 disabled and DRIVE never sends these frames. */
    if(mode==PRACTICE && !fault && now-mix_at>=MIX_MS){
        mix_at=now;
        uint8_t frame[17]={0xf4};
        pack_mix(frame,demand);
        bench_send(frame,sizeof frame);
    }
}
