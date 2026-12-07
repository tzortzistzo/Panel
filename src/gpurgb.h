#pragma once
#include <windows.h>

/* The Radeon's LEDs on Gigabyte RX 9070 / 9060 cards: the RGB Fusion 2 "Blackwell" controller at I2C 0x75 on the card's
 * OEM line, reached through ADL2_Display_WriteAndReadI2C (the way OpenRGB does it on Windows). */
enum { GR_SEARCHING, GR_OK, GR_NOTFOUND, GR_ERROR };

typedef struct {
    int state;
    wchar_t name[64];          /* the card, when found */
    wchar_t why[120];          /* GR_NOTFOUND / GR_ERROR: why */
} GrView;

/* starts the worker: finds the controller; then applies what grSet asks for */
void grStart(void);
/* on: 0 = LEDs off, 1 = one static colour (0xRRGGBB). toCard: also store it on the card (after 3 s without changes),
 * so it stays like this before Panel runs */
void grSet(int on, unsigned rgb, int toCard);
/* how the card takes a colour: order 0 RGB, 1 RBG, 2 GRB, 3 GBR, 4 BRG, 5 BGR (bytes 5-7 get R/G/B from these
 * positions); inv: each byte is 255 - value. Re-sends the current choice. */
void grSetFormat(int order, int inv);
/* 0: RGB Fusion 2 Blackwell, 64-byte packets (OpenRGB's current driver for this card); 1: the older RGB Fusion 2 GPU
 * protocol, 8-byte packets (how OpenRGB first drove this card), which fit ADL's 12-byte write limit */
void grSetProto(int p);
/* stores the current lighting in the card (13 01), so it starts that way before Panel runs; only on request */
void grSaveToCard(void);
/* calibration: step i (0..GR_NCAL-1) writes one raw colour (red, green, blue, black, white) and stores it */
#define GR_NCAL 5
void grCalibrate(int i);
/* zone test: one direct pure-red packet to zone 0..5, nothing stored */
void grZoneTest(int zone);
unsigned grCalColor(int i);
void grView(GrView *v);
void grDiag(wchar_t *out, int cap);

