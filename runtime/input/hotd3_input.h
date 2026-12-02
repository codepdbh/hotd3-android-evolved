/*
 * hotd3_input.h - the input the game's DirectInput devices read, filled by the platform (touch, gamepads, keys).
 * Keys are DirectInput scan codes (DIK_*); the mouse is relative motion plus buttons, as DirectInput reports it.
 */
#ifndef HOTD3_INPUT_H
#define HOTD3_INPUT_H
#include <stdint.h>

typedef struct {
    volatile uint8_t keys[256];
    volatile uint32_t mouse_buttons;   /* bit 0 left (shoot), bit 1 right (reload) */
    volatile uint32_t mouse_pressed;   /* buttons pressed since the game last read them: a tap shorter than its polling
                                        * interval still reaches it (hotd3_input_press) */
    volatile int32_t mouse_dx, mouse_dy;
} hotd3_input_t;
extern hotd3_input_t hotd3_input;

static inline void hotd3_input_take_mouse_delta(int32_t* dx, int32_t* dy)
{
    *dx = __atomic_exchange_n(&hotd3_input.mouse_dx, 0, __ATOMIC_ACQ_REL);
    *dy = __atomic_exchange_n(&hotd3_input.mouse_dy, 0, __ATOMIC_ACQ_REL);
}

/* a button goes down: held as long as it is, and seen at least once even if let go before the next read */
static inline void hotd3_input_press(uint32_t bits) { __atomic_or_fetch(&hotd3_input.mouse_buttons, bits, __ATOMIC_ACQ_REL); __atomic_or_fetch(&hotd3_input.mouse_pressed, bits, __ATOMIC_ACQ_REL); }
static inline void hotd3_input_release(uint32_t bits) { __atomic_and_fetch(&hotd3_input.mouse_buttons, ~bits, __ATOMIC_ACQ_REL); }
#endif
