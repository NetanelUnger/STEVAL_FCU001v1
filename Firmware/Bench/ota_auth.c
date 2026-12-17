/* Keyed SHA-256 with disjoint image, command and motor domains.
 * Only the initial wired installation carries the keys. */
#include "ota.h"
#include <string.h>
#include "mbedtls/sha256.h"
#include "mbedtls/platform_util.h"

static int authenticate(const uint8_t *a,size_t na,const uint8_t *b,size_t nb,
                        const uint8_t *given,size_t n) {
    mbedtls_sha256_context ctx;
    uint8_t pad[64],hash[32];
    mbedtls_sha256_init(&ctx);
    memset(pad,0x36,sizeof pad);
    for(unsigned i=0;i<32;i++)pad[i]^=UPDATE_KEY[i];
    int err=mbedtls_sha256_starts_ret(&ctx,0) ||
            mbedtls_sha256_update_ret(&ctx,pad,64) ||
            mbedtls_sha256_update_ret(&ctx,a,na) ||
            mbedtls_sha256_update_ret(&ctx,b,nb) ||
            mbedtls_sha256_finish_ret(&ctx,hash);
    for(unsigned i=0;i<64;i++)pad[i]^=0x36^0x5c;
    err=err || mbedtls_sha256_starts_ret(&ctx,0) ||
        mbedtls_sha256_update_ret(&ctx,pad,64) ||
        mbedtls_sha256_update_ret(&ctx,hash,32) ||
        mbedtls_sha256_finish_ret(&ctx,hash);
    volatile uint8_t diff=err;
    if(!err)for(size_t i=0;i<n;i++)diff|=hash[i]^given[i];
    mbedtls_sha256_free(&ctx);
    mbedtls_platform_zeroize(pad,sizeof pad);
    mbedtls_platform_zeroize(hash,sizeof hash);
    return !diff;
}
int valid_proof(const uint8_t nonce[8],uint32_t slot,const uint8_t cmd[20]){
    uint8_t gate[20]="FCUGATE1";
    memcpy(gate+8,nonce,8);
    memcpy(gate+16,&slot,4);
    return authenticate(gate,20,cmd,6,cmd+6,14);
}
int valid_image(uint32_t slot,const Image *img){
    if((slot!=SLOT_A && slot!=SLOT_B) || img->magic!=OTA_MAGIC || img->base!=slot ||
       !img->build || img->build==UINT32_MAX || img->length<1024 ||
       img->length>IMAGE_LIMIT || img->length%16)return 0;
    const uint8_t *data=DATA(slot);
    uint32_t v[2];
    memcpy(v,data,sizeof v);
    if(v[0]!=0x20010000u || !(v[1]&1u) || v[1]<slot+0x100u || v[1]>=slot+img->length)return 0;
    return authenticate((const uint8_t*)img,16,data,img->length,img->tag,32);
}
/* A trial needs a valid, confirmed fallback. A partial attempt or confirmation
 * cannot promote an image, even after loss of power and a cold restart. */
uint32_t select_slot(int *pending){
    uint32_t current=0,next=0,best=0,trial=0;
    for(unsigned i=0;i<2;i++){
        uint32_t slot=i?SLOT_B:SLOT_A;
        const Footer *f=FOOTER(slot);
        if(!valid_image(slot,&f->image))continue;
        uint32_t version=f->image.build;
        if(f->confirmed==GOOD && f->attempted==ATTEMPT && version>best){
            current=slot;best=version;
        }else if(f->confirmed==UINT32_MAX && f->attempted==UINT32_MAX && version>trial){
            next=slot;trial=version;
        }
    }
    *pending=current && next && trial>best;
    return *pending?next:current;
}
