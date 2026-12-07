#pragma once
#include <windows.h>

/* The Radeon's LEDs on Gigabyte RX 9070 / 9060 cards. RGB Fusion 2 Blackwell at I2C 0x75 on the card's OEM line.
 * 64-byte writes go through ADL2_Display_WriteAndReadI2CLargePayload (address shifted to 0xEA). A colour is static
 * mode on register 0x12 to hardware zones 0..5. Off is mode 0x00 on that register. */
enum { GR_SEARCHING, GR_OK, GR_NOTFOUND, GR_ERROR };

typedef struct {
    int state;
    wchar_t name[64];          /* the card, when found */
    wchar_t why[120];          /* GR_NOTFOUND / GR_ERROR: why */
} GrView;

/* starts the worker: finds the controller; then applies what grSet asks for */
void grStart(void);
/* on: 0 = LEDs off, 1 = one static colour (0xRRGGBB). toCard is ignored; grSaveToCard stores it. */
void grSet(int on, unsigned rgb, int toCard);
/* stores the current lighting in the card (13 01) once the colour has been on the card for 3 s */
void grSaveToCard(void);
/* Leave: drop a save that has not been sent yet. Does not write to the card. */
void grCancelSave(void);
void grView(GrView *v);
void grDiag(wchar_t *out, int cap);
