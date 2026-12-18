#ifndef FCU_OTA_H
#define FCU_OTA_H
#include <stddef.h>
#include <stdint.h>
#define SLOT_A 0x08010000u
#define SLOT_B 0x08020000u
#define IMAGE_LIMIT 0xff00u
#define OTA_MAGIC 0x31554346u /* FCU1 */
#define ATTEMPT 0x1357a13bu
#define GOOD 0x3c52b4c2u
/* Keep the original FCU1 address for compatibility with installed loaders. */
#define UPDATE_KEY ((const uint8_t *)0x08003f20u)
typedef struct {
    uint32_t magic,base,build,length;
    uint8_t tag[32];
} Image;
typedef struct {
    Image image;
    uint32_t attempted,confirmed;
} Footer;
_Static_assert(sizeof(Image)==48 && sizeof(Footer)==56,"layout");
#ifdef OTA_TEST
#include "test/ota_mock.h"
#else
#define FOOTER(slot) ((const Footer *)(uintptr_t)((slot)+IMAGE_LIMIT))
#define DATA(slot) ((const uint8_t *)(uintptr_t)(slot))
#endif
int valid_image(uint32_t slot,const Image *img);
int valid_proof(const uint8_t nonce[8],uint32_t slot,const uint8_t cmd[20]);
uint32_t select_slot(int *pending);

void ota_init(void);
int ota_trial(void);
int ota_busy(void);
void ota_disconnect(void);
void ota_poll(uint32_t now);
int ota_command(const uint8_t *p,size_t n);
#endif
