/* smc.h: Apple's system management controller (fans, temperatures, power). Reading needs no rights; writing needs root. */
#pragma once
#include <stdint.h>
typedef struct { char type[5]; int size; uint8_t b[32]; } SmcVal;
int    smc_open(void);                          /* 1 ok */
int    smc_get(const char *key, SmcVal *v);     /* 1 ok */
double smc_num(const char *key);                /* NAN when the key isn't there */
int    smc_put(const char *key, double x);      /* in the key's own type; 1 ok */
int    smc_count(void);
int    smc_key_at(int i, char key[5]);
