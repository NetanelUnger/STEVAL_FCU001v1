#pragma once
#include <stdint.h>

/* ADC1 IN9, 12 bits, 3.3 V VDDA and a 10k/20k divider on STEVAL-FCU001V1.
 * Take a fresh median for each caller, including RC and the OTA power gate.
 * Retry one missing conversion. Never reuse a previous good voltage. */
static inline uint16_t battery_ratio(int (*sample)(void)) {
    uint16_t sorted[5];
    unsigned missing=0;
    for(unsigned count=0;count<5;) {
        int raw=sample();
        if(raw<=0 || raw>4095) {
            if(++missing>1) return 0;
            continue;
        }
        unsigned i=count++;
        while(i && sorted[i-1]>raw) {
            sorted[i]=sorted[i-1];
            i--;
        }
        sorted[i]=(uint16_t)raw;
    }
    /* Preserve the original BlueST scale, including readings above 4.20 V. */
    uint32_t mv=sorted[2]*4950u/4095u;
    return (mv*1000u+2100u)/4200u;
}
