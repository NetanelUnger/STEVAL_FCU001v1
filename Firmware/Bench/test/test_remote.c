/* Offline only. TIM4 and IMU are in-memory fakes. The test never opens a probe. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <io.h>
#include <fcntl.h>
#include "../bench_controls.c"
#include "../remote.c"
static uint16_t supply=950;
static char response[21];
static int good_sample=1;
static int16_t accel[3]={0,0,1000},rates[3];
static unsigned trips;
uint16_t bench_voltage(void){return supply;}
void bench_send(const uint8_t *p,unsigned n){
    assert(n<=20);memcpy(response,p,n);response[n]=0;
    if(p[0]==0xf4){
        assert(mode==PRACTICE && !timer.CCER && n==17);
        for(int i=0;i<4;i++)assert(i16(p+5+2*i)==demand[i]);
        for(int i=0;i<2;i++)assert(fabsf(i16(p+13+2*i)*.01f-relative_angle(i))<.006f);
    }else if(p[0]==0xf8){
        assert(n==20 && mode==LISTEN && !timer.CCER && !(timer.CR1&TIM_CR1_CEN));
        trips++;
    }
}
int rc_sensor(int16_t *a,int16_t *g){
    memcpy(a,accel,sizeof accel);memcpy(g,rates,sizeof rates);
    bench_align(a);bench_align(g);return good_sample;
}
static uint8_t cases[25][8];
static void advance(int n){
    for(int i=0;i<n;i++){
        timer.CR1&=~TIM_CR1_CEN;
        rc_tick(++ms);
        if(mode!=DRIVE || !started)assert(!timer.CCER);
        rc_poll(ms);
    }
}
static void stopped(void){
    assert(mode<2 && !started && !timer.CCER && !(timer.CR1&TIM_CR1_CEN));
}
static void command(const char *s){assert(rc_command((const uint8_t*)s,strlen(s)));}
static void packet(int which){assert(rc_command(cases[which],sizeof cases[which]));}
static void practice_throttle(void){
    uint8_t frame[8]={profile==&sport_profile?SPORT_FRAME:NORMAL_FRAME,0,1,0,50};
    assert(rc_command(frame,sizeof frame) && started && mode==PRACTICE);
}
static void prepare(void){
    command("rc:on");assert(!strcmp(response,"R:QUIET"));
    advance(750);command("rc:prep");assert(!strcmp(response,"R:READY"));
}
static void spinning(void){
    prepare();packet(0);assert(!strcmp(response,"R:ARMED"));assert(!timer.CCER);
    packet(1);advance(110);assert(timer.CCER==0x1111);assert(timer.CCR1==timer.CCR2 && timer.CCR2==timer.CCR3 && timer.CCR3==timer.CCR4);
}
static void test_neutral_arm(void){
    for(int sport=0;sport<=1;sport++)for(int live=0;live<=1;live++){
        const int arm=live?(sport?20:0):(sport?18:3);
        const char *ack=live?(sport?"R:SPORTARM":"R:ARMED"):(sport?"R:SPORTTEST":"R:TEST");
        supply=0;good_sample=-1;accel[2]=-1000;
        command("rc:on");command("rc:prep");packet(arm);
        assert(!strcmp(response,ack) && !started && !timer.CCER);
        advance(110);good_sample=1;advance(80);
        assert(mode==(live?DRIVE:PRACTICE) && !started && !timer.CCER);
        packet(arm+1);stopped();assert(!strcmp(response,"R:LEVEL"));
        supply=950;accel[2]=1000;advance(750);stopped();
        packet(arm+1);stopped(); /* No deferred start or replay after recovery. */
        command("rc:on");command("rc:prep");packet(arm);
        assert(!strcmp(response,ack) && !started);
        uint8_t frame[8];memcpy(frame,cases[arm],sizeof frame);
        for(int i=1;i<=5;i++){
            advance(150);frame[2]=i;assert(rc_command(frame,sizeof frame));
            assert(mode==(live?DRIVE:PRACTICE) && !started && !timer.CCER);
        }
        frame[2]=6;frame[4]=50;assert(rc_command(frame,sizeof frame));
        advance(70);assert(started && demand[0] && !!timer.CCER==live);
        rc_reset();stopped();
    }
    command("rc:on");command("rc:prep");packet(0);packet(1);
    stopped();assert(!strcmp(response,"R:IMU"));
    supply=0;good_sample=-1;prepare();packet(0);
    for(int i=0;i<150;i++){frame_at=ms;advance(199);assert(mode==DRIVE && !started);}
    frame_at=ms;advance(150);stopped();assert(!strcmp(response,"R:IDLE"));
    good_sample=1;supply=950;rc_reset();
    puts("PASS immediate neutral arm, locked outputs, first throttle validation, recovery, idle and replay");
}
static void test_mixer(void){
    float m[4];
    for(int sport=0;sport<=1;sport++){
    profile=sport?&sport_profile:&normal_profile;
    for(int t=0;t<=840;t+=8)for(int x=-135;x<=135;x+=27)
    for(int y=-135;y<=135;y+=27)for(int z=-135;z<=135;z+=27){
        mix_rc(t,x,y,z,m);
        for(int i=0;i<4;i++)assert(m[i]>=-.001f && m[i]<=profile->limit+.001f);
        assert(m[0]+m[1]+m[2]+m[3]<=4*t+.001f);
        assert((m[0]-m[1]+m[2]-m[3])*z>=-.05f);
    }
    }
    profile=&normal_profile;
    mix_rc(800,0,0,-135,m);
    assert(m[0]==580 && m[2]==580 && m[1]==850 && m[3]==850);
    mix_rc(90,0,70,-135,m);
    assert(m[1]>m[0] && m[2]>m[0] && m[3]-m[1]==140);
    for(int axis=0;axis<2;axis++)for(int sign=-1;sign<=1;sign+=2){
        prepare();packet(3);practice_throttle();
        accel[axis]=sign*180;
        input[0]=50;advance(170);
        int pitch=(int)demand[1]+demand[2]-demand[0]-demand[3];
        int roll=(int)demand[0]+demand[1]-demand[2]-demand[3];
        if(axis)assert(sign*pitch<0 && !roll);
        else assert(sign*roll<0 && !pitch);
        accel[axis]=0;rc_reset();
    }
}
/* A level, restrained frame. Refresh synthetic packets at 20 Hz without
 * simulating a flight plant. Positive differences mean right / forward. */
static void held_controls(int roll,int pitch,int duration) {
    if(!started)practice_throttle();
    assert(started);
    input[0]=55;input[2]=roll;input[3]=pitch;
    while(duration>0) {
        int n=duration>50?50:duration;
        frame_at=ms;advance(n);duration-=n;
        assert(mode==PRACTICE && !timer.CCER);
    }
}
static int roll_diff(void){return (int)demand[2]+demand[3]-demand[0]-demand[1];}
static int pitch_diff(void){return (int)demand[0]+demand[3]-demand[1]-demand[2];}
static void test_arm_level(void){
    /* Arm from a different resting position each time. The gyro bias and
     * the level are frozen together on first throttle. */
    for(int sport=0;sport<=1;sport++)for(int sign=-1;sign<=1;sign+=2){
        accel[0]=sign*55;accel[1]=sign*75;rates[0]=19;rates[1]=-3;
        prepare();packet(sport?18:3);assert(mode==PRACTICE && !started);
        practice_throttle();
        assert(horizon[0]*sign>4 && horizon[1]*sign<-3);
        held_controls(0,0,900);
        assert(abs(pitch_diff())<=4 && abs(roll_diff())<=4);
        assert(fabsf(relative_angle(0))<.01f && fabsf(relative_angle(1))<.01f);
        assert(abs(i16((uint8_t*)response+13))<=1 && abs(i16((uint8_t*)response+15))<=1);
        float saved=horizon[0];
        /* Moving after takeoff must produce a correction, not relearn level. */
        accel[1]=0;held_controls(0,0,1200);
        assert(pitch_diff()*sign<-50 && horizon[0]==saved);
        command("!");stopped();assert(!horizon[0] && !horizon[1]);
        advance(730);command("rc:prep");packet(sport?18:3);practice_throttle();
        assert(mode==PRACTICE && !horizon[0] && horizon[1]*sign<-3);
        held_controls(0,0,400);assert(abs(pitch_diff())<=4 && abs(roll_diff())<=4);
        rc_reset();
        /* Actual drive path in the fake timer. Releasing the throttle and
         * raising it again without a new arm must keep the same reference. */
        accel[1]=sign*75;prepare();packet(sport?20:0);assert(mode==DRIVE);
        packet(sport?21:1);advance(100);assert(abs(pitch_diff())<=4 && abs(roll_diff())<=4);
        packet(sport?22:9);assert(!timer.CCER && horizon[0]==saved);
        accel[1]=0;advance(140);packet(sport?23:10);advance(110);
        assert(horizon[0]==saved && pitch_diff()*sign<-15 && timer.CCER);
        rc_reset();assert(!horizon[0] && !horizon[1]);
        accel[0]=accel[1]=rates[0]=rates[1]=0;
    }
    /* A small change during a long wait does not leave an exponential tail. */
    command("rc:on");advance(3000);accel[1]=20;rates[0]=10;advance(705);
    command("rc:prep");packet(3);assert(mode==PRACTICE);packet(4);
    assert(fabsf(horizon[0]-1.15f)<.01f && fabsf(bias[0]-1)<.001f);
    rc_reset();accel[1]=rates[0]=0;
    /* Slow drift passes the per-sample gate, but not the full-window check. */
    command("rc:on");advance(800);
    for(int i=0;i<140;i++){accel[1]=i/4;advance(5);}
    assert(still==STILL_SAMPLES);command("rc:prep");packet(0);
    assert(mode==DRIVE && !started);packet(1);
    stopped();assert(!strcmp(response,"R:LEVEL") && !horizon[0]);accel[1]=0;
    /* Motion or stale data invalidates takeoff readiness. */
    prepare();rates[0]=100;advance(5);rates[0]=0;advance(400);packet(3);
    assert(mode==PRACTICE && !started);packet(4);
    stopped();assert(!strcmp(response,"R:LEVEL"));
    prepare();good_sample=-1;advance(5);good_sample=1;advance(350);packet(0);
    assert(mode==DRIVE && !started);packet(1);
    stopped();assert(!strcmp(response,"R:LEVEL"));
    /* The takeoff reference cannot raise the physical tilt limit. */
    accel[1]=90;spinning();rates[0]=4450;advance(120);rates[0]=0;
    stopped();assert(!strcmp(response,"R:TILT"));
    advance(150);assert((uint8_t)response[0]==0xf8);
    assert(i16((const uint8_t*)response+13)>4800 && i16((const uint8_t*)response+13)<5300);
    rc_reset();accel[1]=0;
    puts("PASS per-arm horizon, practice and drive, release, rearm, sliding average, stability and absolute cutoff");
}
static void test_mount(void){
    /* Captured gravity, orientation 3. The same transform must be applied
     * once in telemetry and once in the independent sensor path. */
    const int16_t recorded[][3]={
        {-45,180,1008}, {-5,-271,991}, {-93,575,830}, {-460,197,896}
    };
    int16_t a[3],g[3];
    /* Current frame: gravity recovered from the previous rotation. */
    const int16_t current[3]={34,67,1024};
    memcpy(accel,current,sizeof accel);
    bench_select_mount(FCU_MOUNT_BOARD,FCU_MOUNT_SUFFIX^1);rc_sensor(a,g);
    assert(!memcmp(a,accel,sizeof a));
    bench_select_mount(FCU_MOUNT_BOARD^1,FCU_MOUNT_SUFFIX);rc_sensor(a,g);
    assert(!memcmp(a,accel,sizeof a));
    bench_select_mount(FCU_MOUNT_BOARD,FCU_MOUNT_SUFFIX);
    uint8_t old[13]={0xc1,0,0,180};
    bench_command(old,sizeof old);assert(!strcmp(response,"C:ERR"));
    old[3]=8;bench_command(old,sizeof old);assert(!strcmp(response,"C:OK"));
    int16_t offsets[6];bench_copy_trim(offsets);assert(offsets[1]==8);
    bench_link_reset();bench_copy_trim(offsets);assert(!offsets[1]);
    for(int i=0;i<3;i++)rates[i]=accel[i];
    rc_sensor(a,g);assert(abs(a[0])<20 && abs(a[1])<20 && a[2]>1000 && a[2]<1050);
    assert(!memcmp(a,g,sizeof a));
    uint8_t data[20]={0};
    for(int i=0;i<9;i++)put(data+2+2*i,accel[i%3]);
    bench_sample(data,ms);
    for(int i=0;i<9;i++)assert(i16(data+2+2*i)==a[i%3]);
    memset(rates,0,sizeof rates);
    /* Exercise both profiles with a simulated timer and the measured pose. */
    for(int sport=0;sport<=1;sport++){
        prepare();assert(level==STILL_SAMPLES);
        packet(sport?20:0);assert(mode==DRIVE && !timer.CCER);
        packet(sport?21:1);assert(fabsf(horizon[0])<.15f && fabsf(horizon[1])<.15f);
        advance(100);assert(abs(pitch_diff())<=4 && abs(roll_diff())<=4);
        accel[1]-=155;advance(120);assert(pitch_diff()<-15);
        rc_reset();memcpy(accel,current,sizeof accel);
    }
    /* Regression: this pose missed the prior fixed 6 degree gate. Replay
     * the earlier tilt recording with its own original installation. */
    mount_reference(-42,185,1007);
    prepare();packet(0);assert(mode==DRIVE && !started);packet(1);stopped();assert(!strcmp(response,"R:LEVEL"));
    assert(angle[0]<-6.4f && angle[0]>-6.9f);
    for(int sample=0;sample<4;sample++)for(int sport=0;sport<=1;sport++){
        memcpy(accel,recorded[0],sizeof accel);
        prepare();assert(level==STILL_SAMPLES);packet(sport?18:3);
        held_controls(0,0,700);assert(abs(pitch_diff())<40);
        memcpy(accel,recorded[sample],sizeof accel);
        held_controls(0,0,1600);
        assert(!timer.CCER);
        if(!sample)assert(abs(pitch_diff())<40 && abs(roll_diff())<100);
        if(sample==1)assert(angle[0]<-20 && pitch_diff()<-360);
        if(sample==2)assert(angle[0]>20 && pitch_diff()>360);
        if(sample==3)assert(angle[1]>20 && roll_diff()<-360);
        rc_reset();
    }
    bench_select_mount(0,0);
    accel[0]=accel[1]=0;accel[2]=1000;
    puts("PASS board-specific level reference, reconnect, old trim rejection and three recorded tilts");
}
static void test_trip(void){
    trips=0;
    spinning();rates[0]=-6500;advance(6);rates[0]=0;
    stopped();assert(!trips && !strcmp(response,"R:TILT"));
    command("!");advance(130);
    const uint8_t *event=(const uint8_t*)response;
    assert(trips==1 && event[0]==0xf8 && event[1]==50 && event[17]==3 && i16(event+18)==-6500);
    for(int i=0;i<4;i++)assert(i16(event+5+2*i)>0);
    advance(250);assert(trips==1);
    spinning();rates[0]=-4500;advance(135);rates[0]=0;
    stopped();assert(!strcmp(response,"R:TILT"));
    advance(150);assert(trips==2 && event[17]==1 && i16(event+13)<-4800);
    assert(i16(event+7)>i16(event+5) && i16(event+9)>i16(event+11));
    spinning();rates[1]=7000;advance(6);rates[1]=0;rc_reset();
    command("rc:on");advance(350);assert(trips==2);
    prepare();packet(3);packet(4);rates[2]=6500;advance(6);rates[2]=0;
    stopped();advance(250);assert(trips==2);rc_reset();
    puts("PASS one diagnostic after cut only, retained through stop, no leak to another link or practice");
}
static void test_right_stick(void){
    for(int axis=0;axis<2;axis++)for(int sign=-1;sign<=1;sign+=2)
    for(int a=25;a<=100;a*=2){
        int r=axis?0:a*sign,p=axis?a*sign:0;
        prepare();packet(3);held_controls(0,0,600);
        held_controls(r,p,100);
        int first=axis?pitch_diff():roll_diff();
        assert(first*sign>2*a && !(axis?roll_diff():pitch_diff()));
        held_controls(r,p,1500);
        held_controls(-r,-p,100);
        int reversed=axis?pitch_diff():roll_diff();
        assert(reversed*sign< -2*a && abs(first+reversed)<=4);
        held_controls(0,0,100);
        assert(!roll_diff() && !pitch_diff());
        rc_reset();
    }
    prepare();packet(3);held_controls(0,0,600);
    held_controls(50,-50,1200);
    assert(roll_diff()>0 && pitch_diff()<0);
    held_controls(-50,-50,100);
    assert(roll_diff()<0 && pitch_diff()<0);
    held_controls(-50,0,100);
    assert(roll_diff()<0 && !pitch_diff());
    rc_reset();
    assert(last_setpoint[0]==0 && last_setpoint[1]==0 && slow_setpoint[0]==0 && slow_setpoint[1]==0);
    prepare();packet(3);packet(4);
    for(int i=0;i<2;i++){
        angle[i]=0;
        assert(tilt_lead(i,15,-20,.005f)==0);
        angle[i]=16;
        assert(tilt_lead(i,15,10,.005f)==0);
        angle[i]=0;clear_control();
        assert(tilt_lead(i,15,90,.005f)==35);
        assert(tilt_lead(i,0,-20,.005f)==0);
    }
    rc_reset();
}
static void test_direction_targets(void){
    for(int sport=0;sport<=1;sport++){
        prepare();packet(sport?18:3);held_controls(0,0,600);
        for(int a=25;a<=100;a*=2){
            float forward=a*(sport?.22f:.15f),back=a*(sport?.23f:.15f);
            held_controls(a,a,100);
            assert(fabsf(last_setpoint[0]+forward)<.001f && fabsf(last_setpoint[1]-forward)<.001f);
            assert(roll_diff()>0 && pitch_diff()>0);
            held_controls(-a,-a,100);
            assert(fabsf(last_setpoint[0]-back)<.001f && fabsf(last_setpoint[1]+forward)<.001f);
            assert(roll_diff()<0 && pitch_diff()<0);
            held_controls(0,0,100);
            assert(!pitch_diff() && !roll_diff());
        }
        rc_reset();
    }
    puts("PASS normal 15 degrees, sport 22 degrees with 23 backward, reversal and center");
}
static void test_sport(void){
    float m[4];
    prepare();packet(24);stopped();assert(!strcmp(response,"R:ZERO"));
    prepare();packet(18);assert(mode==PRACTICE && !strcmp(response,"R:SPORTTEST"));
    assert(throttle_target(0)==0 && throttle_target(50)==510 && throttle_target(100)==840);
    for(int p=1;p<=100;p++)assert(throttle_target(p)>throttle_target(p-1));
    packet(19);advance(100);assert(demand[0]==150 && !timer.CCER);
    for(int i=0;i<5;i++){frame_at=ms;advance(100);}
    assert(!timer.CCER && demand[0]==840 && demand[3]==840);
    mix_rc(840,0,135,0,m);
    assert(m[0]==610 && m[1]==610 && m[2]==880 && m[3]==880);
    command("!");stopped();assert(profile==&normal_profile && throttle_target(50)==400);
    prepare();packet(0);packet(21);stopped();assert(!strcmp(response,"R:LINK"));
    prepare();packet(20);packet(1);stopped();assert(!strcmp(response,"R:LINK"));
    prepare();packet(18);packet(21);stopped();assert(!strcmp(response,"R:LINK"));
    prepare();packet(20);assert(!strcmp(response,"R:SPORTARM") && !timer.CCER);
    packet(21);advance(100);assert(mode==DRIVE && timer.CCER && demand[0]==150);
    packet(22);assert(!timer.CCER && !thrust && profile==&sport_profile);
    packet(23);advance(10);assert(timer.CCER && demand[0]<=15);
    advance(240);stopped();assert(!strcmp(response,"R:LINK"));
    prepare();packet(20);packet(21);supply=790;advance(41);stopped();supply=950;
    assert(!strcmp(response,"R:BAT"));
    prepare();cases[20][0]=0xf1;packet(20);stopped();assert(!strcmp(response,"R:REJECT"));
    cases[20][0]=0xf5;
    puts("PASS normal/sport curves, isolated practice, profile lock, power cut and invalid profile");
}
int main(void){
    _setmode(_fileno(stdin),_O_BINARY);
    assert(fread(cases,1,sizeof cases,stdin)==sizeof cases);
    bench_init();rc_reset();stopped();
    test_neutral_arm();
    test_mixer();
    test_arm_level();
    test_mount();
    test_trip();
    test_right_stick();
    test_direction_targets();
    test_sport();
    prepare();packet(2);stopped();assert(!strcmp(response,"R:ZERO"));
    prepare();advance(1201);packet(0);stopped();assert(!strcmp(response,"R:ZERO"));
    accel[0]=180;prepare();packet(0);assert(mode==DRIVE && !started);packet(1);
    stopped();assert(!strcmp(response,"R:LEVEL"));accel[0]=0;
    const uint16_t bad_voltage[]={0,840,869,1001,1011};
    for(int i=0;i<5;i++)for(int sport=0;sport<=1;sport++){
        supply=bad_voltage[i];prepare();packet(sport?20:0);advance(110);
        assert(mode==DRIVE && !started && !timer.CCER);
        packet(sport?21:1);stopped();assert(!strcmp(response,"R:BAT"));
    }
    supply=1000;prepare();packet(0);assert(mode==DRIVE && !timer.CCER);
    packet(1);assert(started);
    supply=0;advance(41);stopped();assert(!strcmp(response,"R:BAT"));supply=950;
    prepare();packet(0);advance(250);stopped();assert(!strcmp(response,"R:LINK"));
    prepare();packet(3);assert(mode==PRACTICE);packet(4);advance(130);
    assert(!timer.CCER && mode==PRACTICE);packet(5);stopped();
    prepare();packet(3);packet(4);advance(120);packet(11);advance(180);
    assert((uint8_t)response[0]==0xf4 && (int8_t)response[2]==-50 && demand[0]>demand[1]);
    packet(12);advance(160);assert(!demand[0] && !demand[1] && !demand[2] && !demand[3]);
    packet(13);advance(160);assert(response[2]==50 && demand[0]<demand[1] && !timer.CCER);
    spinning();packet(9);assert(!timer.CCER && !thrust && mode==DRIVE);
    packet(10);advance(10);assert(timer.CCER && demand[0]<=10 && !strcmp(response,"R:ARMED"));
    spinning();packet(9);
    for(int i=0;i<150;i++){frame_at=ms;advance(199);assert(mode==DRIVE && !timer.CCER);}
    frame_at=ms;advance(150+LOOP_MS);stopped();assert(!strcmp(response,"R:IDLE"));
    spinning();advance(139);assert(mode==DRIVE);advance(1);stopped();assert(!strcmp(response,"R:LINK"));
    spinning();packet(1);stopped();assert(!strcmp(response,"R:SEQ"));
    spinning();good_sample=0;advance(21);stopped();assert(!strcmp(response,"R:IMU"));good_sample=1;
    spinning();supply=790;advance(41);stopped();assert(!strcmp(response,"R:BAT"));supply=950;
    spinning();rates[0]=6500;advance(6);stopped();assert(!strcmp(response,"R:TILT"));rates[0]=0;
    spinning();command("!");stopped();assert(mode==LISTEN);
    spinning();rc_reset();stopped();assert(!rc_quiet());
    spinning();command("rc:off");stopped();assert(!rc_quiet());
    spinning();command("rc:on");stopped();assert(!strcmp(response,"R:QUIET"));
    spinning();command("versionFw");stopped();assert(!strcmp(response,"R:REJECT"));
    /* Signed 2's complement axes through the simulated TIM4 compares.
     * Shorter compare means a longer high pulse in PWM mode 2. */
    spinning();packet(6);advance(100);assert(timer.CCR3<timer.CCR1 && timer.CCR4<timer.CCR2);
    packet(14);advance(100);assert(timer.CCR1<timer.CCR3 && timer.CCR2<timer.CCR4);
    packet(15);advance(100);assert(timer.CCR1<timer.CCR2 && timer.CCR4<timer.CCR3);
    packet(16);advance(100);assert(timer.CCR2<timer.CCR1 && timer.CCR3<timer.CCR4);
    packet(17);advance(100);assert(mode==DRIVE && timer.CCR1==timer.CCR2 && timer.CCR2==timer.CCR3 && timer.CCR3==timer.CCR4);
    rc_reset();
    spinning();packet(6);advance(80);assert(timer.CCR3<timer.CCR1 && timer.CCR4<timer.CCR2);
    packet(7);advance(80);assert(timer.CCR1<timer.CCR2 && timer.CCR4<timer.CCR3);
    packet(8);advance(80);assert(timer.CCR2<timer.CCR1 && timer.CCR4<timer.CCR3);
    advance(5);rc_tick(ms+IMU_MS);assert(!timer.CCER);rc_reset();
    ms=UINT32_MAX-820;spinning();advance(150);stopped();
    uint8_t legacy[20]={0xf3,1};
    prepare();assert(rc_command(legacy,sizeof legacy));stopped();
    command("rc:on");advance(800);packet(0);stopped();assert(!strcmp(response,"R:ZERO"));
    for(int sport=0;sport<=1;sport++){
        prepare();packet(sport?20:0);packet(sport?21:1);advance(110);assert(timer.CCER==0x1111);
        rc_reset();bench_link_reset();stopped();
        assert(!rc_quiet() && !expected && !prepared_rc);
        for(int i=0;i<4;i++)assert(!demand[i]);
        assert(!rc_command(cases[1],sizeof cases[1]));
        command("rc:on");advance(750);packet(sport?21:1);stopped();
    }
    puts("PASS RC keyless modes, four-channel disconnect, dry-run isolation, zero throttle, axis mixing, failsafes and timer wrap");
    return 0;
}
